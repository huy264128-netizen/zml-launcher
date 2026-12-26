#include "GameInstance/dotMinecraft.hpp"
#include "InstanceWriteLocks_p.hpp"
#include <QCoreApplication>
#include <QHash>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QSaveFile>
#include <algorithm>

namespace {
QString instanceName(const Instance &instance) {
    return instance.name();
}
QSet<QString> instanceNames(const DotMinecraft &minecraft) {
    QSet<QString> names;
    for (const auto &instance : minecraft.instances) {
        const auto name = instanceName(instance);
        if (!name.isEmpty()) names.insert(name);
    }
    return names;
}
QSet<QString> nodeNames(const DotMinecraft &minecraft) {
    auto names = instanceNames(minecraft);
    for (const auto &node : minecraft.instanceNodes) {
        names.insert(node.child);
        if (!node.parent.isEmpty()) names.insert(node.parent);
    }
    return names;
}
bool validName(const QString &name) {
    return !name.trimmed().isEmpty() && name != "." && name != ".." &&
        !name.contains('/') && !name.contains('\\') && !name.contains(QChar::Null);
}
std::expected<void, QString> validate(const DotMinecraft &minecraft, const QList<InstanceNode> &nodes) {
    const auto instances = instanceNames(minecraft);
    QHash<QString, QString> parents;
    for (const auto &node : nodes) {
        if (!validName(node.child) || (!node.parent.isEmpty() && !validName(node.parent)))
            return std::unexpected(QStringLiteral("Invalid instance node name."));
        if (instances.contains(node.parent))
            return std::unexpected(QStringLiteral("Collection name conflicts with an instance: %1").arg(node.parent));
        if (parents.contains(node.child))
            return std::unexpected(QStringLiteral("Node has more than one parent or is duplicated: %1").arg(node.child));
        parents.insert(node.child, node.parent);
    }
    // 将所有未指定父节点的节点挂在唯一的隐式根目录下。
    // 从根遍历必须恰好覆盖所有节点，否则存在无法到达根的环或非法共享节点。
    auto allNodes = instances;
    for (const auto &node : nodes) {
        allNodes.insert(node.child);
        if (!node.parent.isEmpty()) allNodes.insert(node.parent);
    }
    QHash<QString, QStringList> children;
    for (const auto &node : allNodes) children[parents.value(node)].append(node);
    QStringList pending = children.value(QString{});
    QSet<QString> visited;
    for (qsizetype i = 0; i < pending.size(); ++i) {
        const auto node = pending.at(i);
        if (visited.contains(node))
            return std::unexpected(QStringLiteral("Instance nodes do not form a tree: repeated node %1").arg(node));
        visited.insert(node);
        pending.append(children.value(node));
    }
    if (visited.size() != allNodes.size())
        return std::unexpected(QStringLiteral("Instance nodes do not form a tree: some nodes cannot reach the root."));
    return {};
}
}

void InstanceNode::configureConfig(ArrayConfigManager<InstanceNode> &manager) {
    manager.bind("parent", &InstanceNode::parent);
    manager.bind("child", &InstanceNode::child);
}

QString DotMinecraft::instanceNodesConfigPath() const {
    return dotMinecraftDirectory.filePath("zml/instanceNodes.json");
}

std::expected<void, QString> DotMinecraft::validateInstanceNodes() const {
    return validate(*this, instanceNodes);
}

std::expected<void, QString> DotMinecraft::readInstanceNodes() {
    auto reject = [this](const QString &error) -> std::expected<void, QString> {
        instanceNodes.clear();
        return std::unexpected(error);
    };
    // 通用数组管理器会忽略非对象元素，并将非字符串转为空值。
    // 分组关系不能容忍这种隐式修复，先校验完整文件结构，再由管理器读取字段。
    const auto path = instanceNodesConfigPath();
    if (QFileInfo::exists(path)) {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) return reject(file.errorString());
        const auto document = QJsonDocument::fromJson(file.readAll());
        if (!document.isArray()) return reject(QStringLiteral("Instance nodes config must be a JSON array."));
        for (const auto &entry : document.array()) {
            const auto object = entry.toObject();
            if (!entry.isObject() || object.size() != 2 ||
                !object.value("parent").isString() || !object.value("child").isString())
                return reject(QStringLiteral("Each instance node must contain only string parent and child fields."));
        }
    }
    auto loaded = instanceNodes;
    ArrayConfigManager<InstanceNode> manager(instanceNodesConfigPath(), loaded);
    std::expected<void, QString> result;
    // 没有 Keychain 字段，完成回调同步执行。
    manager.readAsync([&result](bool ok, const QString &error) {
        if (!ok) result = std::unexpected(error);
    });
    if (!result) return reject(result.error());
    if (auto valid = validate(*this, loaded); !valid) return reject(valid.error());
    instanceNodes = std::move(loaded);
    return {};
}

std::expected<void, QString> DotMinecraft::writeInstanceNodes() {
    if (auto valid = validateInstanceNodes(); !valid) return valid;
    InstanceWriteLocks locks;
    if (!locks.acquire(dotMinecraftDirectory) || QFileInfo(instanceNodesConfigPath()).isSymLink() ||
        QFileInfo(instanceNodesConfigPath()).isJunction())
        return std::unexpected(QCoreApplication::translate("GameInstance", "游戏目录正忙或分组文件不可写，未保存分组。"));
    ArrayConfigManager<InstanceNode> manager(instanceNodesConfigPath(), instanceNodes);
    std::expected<void, QString> result;
    manager.writeAsync([&result](bool ok, const QString &error) {
        if (!ok) result = std::unexpected(error);
    });
    return result;
}

std::expected<void, QString> DotMinecraft::setInstanceNodes(QList<InstanceNode> nodes) {
    auto candidate = *this;
    candidate.instanceNodes = std::move(nodes);
    if (auto saved = candidate.writeInstanceNodes(); !saved) return saved;
    instanceNodes = std::move(candidate.instanceNodes);
    return {};
}

std::expected<void, QString> DotMinecraft::createInstanceFolder(const QString &name, const QString &parent) {
    if (auto valid = validateInstanceNodes(); !valid) return valid;
    if (!validName(name) || (!parent.isEmpty() && !validName(parent)))
        return std::unexpected(QStringLiteral("Invalid collection name."));
    const auto instances = instanceNames(*this);
    if (instances.contains(name) || instances.contains(parent))
        return std::unexpected(QStringLiteral("Collection name conflicts with an instance."));
    QSet<QString> collections;
    for (const auto &node : instanceNodes) {
        if (!node.parent.isEmpty()) collections.insert(node.parent);
        if (!instances.contains(node.child)) collections.insert(node.child);
    }
    if (collections.contains(name))
        return std::unexpected(QStringLiteral("Collection already exists: %1").arg(name));
    if (!parent.isEmpty() && !collections.contains(parent))
        return std::unexpected(QStringLiteral("Parent collection does not exist: %1").arg(parent));
    auto candidate = instanceNodes;
    candidate.append(InstanceNode{parent, name});
    if (auto valid = validate(*this, candidate); !valid) return valid;
    instanceNodes = std::move(candidate);
    return {};
}

QStringList DotMinecraft::instanceFolderNames() const {
    if (!validateInstanceNodes()) return {};
    auto names = nodeNames(*this);
    names.subtract(instanceNames(*this));
    auto folders = names.values();
    std::sort(folders.begin(), folders.end());
    return folders;
}

std::expected<void, QString> DotMinecraft::renameInstanceFolder(const QString &name, const QString &newName) {
    if (auto valid = validateInstanceNodes(); !valid) return valid;
    if (!instanceFolderNames().contains(name))
        return std::unexpected(QStringLiteral("Collection does not exist: %1").arg(name));
    if (!validName(newName))
        return std::unexpected(QStringLiteral("Invalid collection name."));
    if (name == newName) return {};
    if (nodeNames(*this).contains(newName))
        return std::unexpected(QStringLiteral("Node name already exists: %1").arg(newName));
    auto candidate = instanceNodes;
    for (auto &node : candidate) {
        if (node.parent == name) node.parent = newName;
        if (node.child == name) node.child = newName;
    }
    if (auto valid = validate(*this, candidate); !valid) return valid;
    instanceNodes = std::move(candidate);
    return {};
}

std::expected<void, QString> DotMinecraft::removeEmptyInstanceFolder(const QString &name) {
    if (auto valid = validateInstanceNodes(); !valid) return valid;
    auto candidate = instanceNodes;
    const auto folder = std::find_if(candidate.begin(), candidate.end(),
                                     [&](const InstanceNode &node) { return node.child == name; });
    if (folder == candidate.end() || instanceNames(*this).contains(name) ||
        std::any_of(candidate.cbegin(), candidate.cend(), [&](const InstanceNode &node) { return node.parent == name; }))
        return std::unexpected(QCoreApplication::translate("GameInstance", "只能删除空目录。"));

    const auto parent = folder->parent;
    candidate.erase(folder);
    // 隐式顶层目录可能只出现在这条关系中，删除最后一个子目录时需显式保留它。
    if (!parent.isEmpty() && std::none_of(candidate.cbegin(), candidate.cend(), [&](const InstanceNode &node) {
            return node.parent == parent || node.child == parent;
        }))
        candidate.append(InstanceNode{{}, parent});
    if (auto valid = validate(*this, candidate); !valid) return valid;
    instanceNodes = std::move(candidate);
    return {};
}

std::expected<void, QString> DotMinecraft::moveInstanceNode(const QString &name, const QString &parent) {
    if (auto valid = validateInstanceNodes(); !valid) return valid;
    if (name.isEmpty() || !nodeNames(*this).contains(name))
        return std::unexpected(QStringLiteral("Node does not exist: %1").arg(name));
    if (!parent.isEmpty() && !instanceFolderNames().contains(parent))
        return std::unexpected(QStringLiteral("Parent collection does not exist: %1").arg(parent));
    auto candidate = instanceNodes;
    bool found = false;
    for (auto &node : candidate) {
        if (node.child == name) {
            node.parent = parent;
            found = true;
            break;
        }
    }
    if (!found) candidate.append(InstanceNode{parent, name});
    // 隐式根集合可能只作为父节点出现；移走最后一个子节点后仍保留这个空集合。
    QSet<QString> remaining;
    for (const auto &node : candidate) {
        remaining.insert(node.parent);
        remaining.insert(node.child);
    }
    for (const auto &folder : instanceFolderNames())
        if (!remaining.contains(folder)) candidate.append(InstanceNode{{}, folder});
    if (auto valid = validate(*this, candidate); !valid) return valid;
    instanceNodes = std::move(candidate);
    return {};
}

QStringList DotMinecraft::instanceChildren(const QString &parent) const {
    // 无效关系不向调用方暴露成一棵合法树；详细错误由 validateInstanceNodes() 返回。
    if (!validateInstanceNodes()) return {};
    auto names = instanceNames(*this);
    QHash<QString, QString> parents;
    for (const auto &node : instanceNodes) {
        if (!node.parent.isEmpty()) names.insert(node.parent);
        names.insert(node.child);
        parents.insert(node.child, node.parent);
    }
    QStringList children;
    for (const auto &name : names)
        if (parents.value(name) == parent) children.append(name);
    std::sort(children.begin(), children.end());
    return children;
}

QString DotMinecraft::selectedInstanceConfigPath() const {
    return dotMinecraftDirectory.filePath("zml/instanceSelection.json");
}

std::expected<void, QString> DotMinecraft::readSelectedInstance() {
    auto reject = [this](const QString &error) -> std::expected<void, QString> {
        selectedInstance.clear();
        return std::unexpected(error);
    };
    const auto path = selectedInstanceConfigPath();
    if (!QFileInfo::exists(path)) {
        if (!instanceNames(*this).contains(selectedInstance)) selectedInstance.clear();
        return {};
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return reject(file.errorString());
    const auto document = QJsonDocument::fromJson(file.readAll());
    if (!document.isObject() || !document.object().value("selectedInstance").isString())
        return reject(QStringLiteral("Invalid instance selection config."));
    const auto name = document.object().value("selectedInstance").toString();
    if (!name.isEmpty() && !instanceNames(*this).contains(name))
        return reject(QStringLiteral("Selected instance no longer exists: %1").arg(name));
    selectedInstance = name;
    return {};
}

std::expected<void, QString> DotMinecraft::selectInstance(const QString &name) {
    if (auto valid = validateInstanceNodes(); !valid) return valid;
    if (name.isEmpty() || !instanceNames(*this).contains(name))
        return std::unexpected(QStringLiteral("Instance does not exist: %1").arg(name));
    InstanceWriteLocks locks;
    if (!locks.acquire(dotMinecraftDirectory) || QFileInfo(selectedInstanceConfigPath()).isSymLink() ||
        QFileInfo(selectedInstanceConfigPath()).isJunction())
        return std::unexpected(QCoreApplication::translate("GameInstance", "游戏目录正忙或选择文件不可写，未更改启动选择。"));
    for (const auto &item : std::as_const(instances)) {
        if (item.name() != name || item.config.isEmpty()) continue;
        const auto marker = item.versionAsInstance ? item.directory.filePath(name + ".json") : item.config;
        if (!QFileInfo(marker).isFile())
            return std::unexpected(QCoreApplication::translate("GameInstance", "实例已移动，请重新加载目录。"));
    }
    QSaveFile file(selectedInstanceConfigPath());
    if (!file.open(QIODevice::WriteOnly)) return std::unexpected(file.errorString());
    const auto json = QJsonDocument(QJsonObject{{"selectedInstance", name}}).toJson();
    if (file.write(json) != json.size() || !file.commit()) return std::unexpected(file.errorString());
    selectedInstance = name;
    return {};
}
