#include "InstanceOperations_p.hpp"
#include <QCoreApplication>
#include <QQueue>

namespace zml::instances::detail {
namespace {
struct VersionEntry {
    QString name;
    QDir game;
    QString parent, jar;
    bool inTrash = false;
    bool managed = false;
    QString path() const { return game.filePath(name + ".json"); }
    QString metadata() const { return game.filePath("zml/version.json"); }
    QString display() const { return inTrash ? QCoreApplication::translate("GameInstance", "回收站 · ") + name : name; }
};

QString reference(const QJsonObject &json, const QString &field) {
    if (!json.contains(field)) return {};
    const auto id = json[field].toString();
    require(life::safeName(id), QCoreApplication::translate("GameInstance", "版本引用字段无效：%1").arg(field));
    return id;
}

VersionEntry inspect(Plan &plan, const QDir &dir, const QString &name, bool inTrash) {
    VersionEntry entry{name, dir, {}, {}, inTrash};
    plan.watchDirectory(dir);
    plan.watchDirectory(QDir(dir.filePath("zml")), true);
    const auto meta = plan.object(entry.metadata(), true, 64 * 1024);
    require(!meta.contains("managed") || meta["managed"].isBool(), QCoreApplication::translate("GameInstance", "版本托管标志无效：%1").arg(name));
    entry.managed = meta["managed"].toBool();
    const auto json = plan.object(entry.path());
    entry.parent = reference(json, "inheritsFrom");
    entry.jar = reference(json, "jar");
    require(folded(entry.parent) != folded(name), QCoreApplication::translate("GameInstance", "版本不能继承自身：%1").arg(name));
    require(folded(entry.jar) != folded(name) || entry.jar == name,
            QCoreApplication::translate("GameInstance", "版本的客户端引用大小写不一致：%1").arg(name));
    return entry;
}

void rememberBase(Plan &plan, const VersionEntry &item) {
    auto meta = plan.object(item.metadata(), true, 64 * 1024);
    if (!meta["minecraftVersion"].toString().isEmpty()) return;
    // 裸版本原本以父链最顶层 id 作为游戏版本。改目录名后保留这个版本要求，
    // 否则旧配置快照会被恢复器误判为切换了 Minecraft 版本。
    meta.insert("minecraftVersion", plan.change.name);
    require(encode(meta).size() <= 64 * 1024, QCoreApplication::translate("GameInstance", "版本元数据过大。"));
    plan.replace(item.metadata(), meta);
}

void writeClient(Plan &plan, const QString &path, const QJsonObject &json) {
    const auto bytes = encode(json);
    require(bytes.size() <= jsonLimit, QCoreApplication::translate("GameInstance", "改名后的版本文件过大。"));
    const auto sidecar = path + ".sha1";
    if (occupied(QFileInfo(sidecar))) {
        const auto before = plan.read(sidecar, 256);
        const auto old = QCryptographicHash::hash(plan.read(path), QCryptographicHash::Sha1).toHex();
        require(before.trimmed().toLower() == old, QCoreApplication::translate("GameInstance", "版本 JSON 的附加摘要不符：%1").arg(sidecar));
        plan.patches.append({sidecar, QCryptographicHash::hash(bytes, QCryptographicHash::Sha1).toHex()});
    }
    plan.replace(path, json);
}

void checkFilenames(Plan &plan) {
    const auto &change = plan.change;
    for (const auto &suffix : QStringList{".json", ".jar", ".json.sha1", ".jar.sha1"}) {
        const auto old = plan.game.filePath(change.name + suffix);
        const auto target = change.newName + suffix;
        const QFileInfo info(old);
        if (occupied(info)) {
            require(!plan.renaming() || life::safeName(target),
                    QCoreApplication::translate("GameInstance", "改名后的版本文件名过长：%1").arg(target));
            const auto id = regularFileIdentity(info.filesystemFilePath());
            require(id.has_value(), QCoreApplication::translate("GameInstance", "版本文件必须是普通文件：%1").arg(old));
            if (suffix == ".json.sha1")
                (void)plan.read(old, 256);
            else if (!plan.stamps.contains(old))
                plan.stamps.insert(old, {*id, QByteArray::number(info.size()) + '/' +
                                               QByteArray::number(info.lastModified().toMSecsSinceEpoch())});
            if (plan.renaming()) plan.moveSuffixes.append(suffix);
        }
        if (!plan.renaming()) continue;
        for (const auto &item : plan.game.entryList(allEntries)) {
            require(folded(item) != folded(target), QCoreApplication::translate("GameInstance", "实例内已存在目标版本文件：%1").arg(target));
        }
    }
}
} // namespace

void Plan::prepareVersions() {
    const auto source = inspect(*this, game, change.name, change.operation == Operation::Restore);
    require(!source.managed, QCoreApplication::translate("GameInstance", "托管依赖不能作为实例操作。"));
    checkFilenames(*this);

    auto json = object(source.path());
    const bool baseChanged = renaming() && source.parent.isEmpty() && json["id"] == change.name;
    if (renaming()) {
        require(folded(source.parent) != folded(change.newName) && folded(source.parent) != folded(change.name),
                QCoreApplication::translate("GameInstance", "版本继承将形成循环。"));
        require(folded(source.jar) != folded(change.newName), QCoreApplication::translate("GameInstance", "新名称与客户端 JAR 引用冲突。"));
        // 第三方启动器可能用安装目录作为显示名，保留与目录名无关的原版 id。
        // 没有需要迁移的字段时只移动文件，避免改写原始 JSON 和附加摘要。
        const bool renameId = json["id"] == change.name;
        if (renameId) json.insert("id", change.newName);
        if (source.jar == change.name) json.insert("jar", change.newName);
        if (baseChanged) rememberBase(*this, source);
        if (renameId || source.jar == change.name) writeClient(*this, source.path(), json);
    }

    QList<VersionEntry> clients;
    const QDir versions(root.filePath("versions"));
    bool reused = false;
    for (const auto &item : versions.entryInfoList(allEntries, QDir::Name)) {
        checkpoint(cancel);
        if (item.absoluteFilePath() == game.absolutePath()) continue;
        require(!link(item), QCoreApplication::translate("GameInstance", "版本目录中有链接，无法查明哪些版本依赖它：%1").arg(item.fileName()));
        if (!item.isDir()) continue;
        const QDir dir(item.absoluteFilePath());
        (void)directoryId(dir);
        if (!occupied(QFileInfo(dir.filePath(item.fileName() + ".json")))) continue;
        auto client = inspect(*this, dir, item.fileName(), false);
        if (folded(client.name) == folded(change.name)) reused = true;
        clients.append(std::move(client));
    }
    const QDir bin(root.filePath(trashPath));
    for (const auto &item : bin.entryInfoList(allEntries, QDir::Name)) {
        checkpoint(cancel);
        if (item.fileName() == change.trashId) continue;
        require(validId(item.fileName()) && !link(item) && item.isDir(),
                QCoreApplication::translate("GameInstance", "回收站中有未知条目，无法检查版本引用。"));
        const QDir dir(item.absoluteFilePath());
        const auto record = loadEntry(dir, this);
        if (record.versionAsInstance && !record.purging)
            clients.append(inspect(*this, QDir(dir.filePath("game")), record.name, true));
    }

    // 恢复到不同名称时，原名称可能已经被其他实例使用，不能替它重新绑定引用。
    QMultiHash<QString, qsizetype> children;
    const auto oldKey = folded(change.name);
    const auto newKey = folded(change.newName);
    for (qsizetype i = 0; i < clients.size(); ++i) {
        const auto &client = clients.at(i);
        // 在回收站和活跃目录中可以各有一个同名版本。jar=<自身> 只指向本条目的客户端。
        for (const auto &ref : {client.parent, client.jar == client.name ? QString{} : client.jar}) {
            if (ref.isEmpty()) continue;
            const auto key = folded(ref);
            require(!renaming() || key != newKey,
                    QCoreApplication::translate("GameInstance", "新名称已被其他版本引用：%1").arg(client.display()));
            if (key == oldKey && !reused) {
                require(ref == change.name, QCoreApplication::translate("GameInstance", "版本引用大小写不一致：%1").arg(client.display()));
                require(change.operation == Operation::Rename ||
                            (change.operation == Operation::Restore && !renaming()),
                        QCoreApplication::translate("GameInstance", "存在版本引用，请先处理依赖它的入口：%1").arg(client.display()));
            }
            children.insert(key, i);
        }
    }
    if (reused || (change.operation != Operation::Rename && change.operation != Operation::Restore)) return;

    // 间接继承者也可能正在使用原 JAR，必须一起获取租约。仅修改实际指向旧入口的字段。
    QQueue<QString> queue;
    queue.enqueue(oldKey);
    QSet<QString> seen;
    QSet<qsizetype> affectedClients;
    while (!queue.isEmpty()) {
        const auto key = queue.dequeue();
        if (seen.contains(key)) continue;
        seen.insert(key);
        for (const auto i : children.values(key)) {
            const auto &other = clients.at(i);
            if (!other.inTrash) queue.enqueue(folded(other.name));
            affectedClients.insert(i);
        }
    }
    for (qsizetype i = 0; i < clients.size(); ++i) {
        if (!affectedClients.contains(i)) continue;
        const auto &other = clients.at(i);
        addAffected(other.game);
        require(!other.managed, QCoreApplication::translate("GameInstance", "托管版本依赖此入口，不能改变引用：%1").arg(other.name));
        if (!renaming()) continue;
        const bool refersToJar = other.jar == change.name && other.jar != other.name;
        if (other.parent == change.name || refersToJar) {
            auto child = object(other.path());
            if (other.parent == change.name) child.insert("inheritsFrom", change.newName);
            if (refersToJar) child.insert("jar", change.newName);
            writeClient(*this, other.path(), child);
            change.references.append(other.display());
        }
    }
    if (!baseChanged) return;
    // 只有继承链改变游戏版本，单独的 jar 引用不会改变版本要求。
    QSet<QString> bases{change.name};
    queue.enqueue(change.name);
    while (!queue.isEmpty()) {
        checkpoint(cancel);
        const auto key = queue.dequeue();
        for (const auto i : children.values(folded(key))) {
            const auto &other = clients.at(i);
            if (other.inTrash || other.parent != key || bases.contains(other.name)) continue;
            bases.insert(other.name);
            queue.enqueue(other.name);
        }
    }
    for (const auto &other : std::as_const(clients)) {
        if (!bases.contains(other.parent)) continue;
        rememberBase(*this, other);
        if (!change.references.contains(other.display())) change.references.append(other.display());
    }
}
} // namespace zml::instances::detail
