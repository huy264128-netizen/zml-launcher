#include "InstanceOperations_p.hpp"
#include <QCoreApplication>
#include <QFile>
#ifdef Q_OS_WIN
#include <io.h>
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#endif

namespace zml::instances::detail {
namespace {
void worldLock(const QString &path) {
    const QFileInfo marker(path);
    if (!occupied(marker)) return;
    QFile file(path);
    require(regularFileIdentity(marker.filesystemFilePath()) && file.open(QIODevice::ReadOnly),
            QCoreApplication::translate("GameInstance", "无法检查世界锁：%1").arg(marker.absolutePath()));
#ifdef Q_OS_WIN
    OVERLAPPED offset{};
    auto handle = reinterpret_cast<HANDLE>(_get_osfhandle(file.handle()));
    const bool available = LockFileEx(handle, LOCKFILE_FAIL_IMMEDIATELY | LOCKFILE_EXCLUSIVE_LOCK,
                                      0, 1, 0, &offset);
    if (available) UnlockFileEx(handle, 0, 1, 0, &offset);
#else
    struct flock query{};
    query.l_type = F_WRLCK;
    query.l_whence = SEEK_SET;
    const bool available = ::fcntl(file.handle(), F_GETLK, &query) == 0 && query.l_type == F_UNLCK &&
                           ::flock(file.handle(), LOCK_EX | LOCK_NB) == 0;
#endif
    require(available, QCoreApplication::translate("GameInstance", "世界正在使用，请先退出游戏：%1").arg(marker.absolutePath()));
}

bool nodeName(const QString &name) {
    return !name.trimmed().isEmpty() && name != "." && name != ".." && !name.contains('/') &&
           !name.contains('\\') && !name.contains(QChar::Null);
}

bool isInstance(const QDir &root, const QString &name) {
    if (!nodeName(name)) return false;
    for (const auto version : {false, true}) {
        const QDir dir(root.filePath(relative(version, name)));
        if (!occupied(QFileInfo(dir.path()))) continue;
        (void)directoryId(dir);
        life::checkDirectory(QDir(dir.filePath("zml")), true);
        const auto marker = dir.filePath(version ? name + ".json" : QString(life::configName));
        if (!occupied(QFileInfo(marker))) continue;
        require(bool(regularFileIdentity(QFileInfo(marker).filesystemFilePath())),
                QCoreApplication::translate("GameInstance", "实例标记不是普通文件：%1").arg(marker));
        if (!version) return true;
        const auto meta = dir.filePath("zml/version.json");
        if (!occupied(QFileInfo(meta))) return true;
        const auto managed = life::parseObject(readSmall(meta, 64 * 1024)).value("managed");
        require(managed.isUndefined() || managed.isBool(), QCoreApplication::translate("GameInstance", "版本元数据无效。"));
        if (!managed.toBool()) return true;
    }
    return false;
}

void validateTree(const QHash<QString, QString> &parents) {
    QSet<QString> visited;
    for (auto it = parents.cbegin(); it != parents.cend(); ++it) {
        QSet<QString> chain;
        auto name = it.key();
        while (!name.isEmpty() && !visited.contains(name)) {
            require(!chain.contains(name), QCoreApplication::translate("GameInstance", "实例分组存在循环，请先修复。"));
            chain.insert(name);
            name = parents.value(name);
        }
        visited.unite(chain);
    }
}
} // namespace

void Plan::watchDirectory(const QDir &dir, bool optional) {
    const auto path = dir.absolutePath();
    const auto value = optional && !occupied(QFileInfo(path))
        ? Stamp{{}, "absent-dir"} : Stamp{directoryId(dir), "dir"};
    require(!stamps.contains(path) || stamps.value(path) == value, QCoreApplication::translate("GameInstance", "读取期间目录已变化：%1").arg(path));
    stamps.insert(path, value);
}

QByteArray Plan::read(const QString &path, qint64 limit, bool optional) {
    checkpoint(cancel);
    const QFileInfo info(path);
    if (optional && !occupied(info)) {
        require(!stamps.contains(path) || stamps.value(path).digest == "absent",
                QCoreApplication::translate("GameInstance", "读取时找不到原文件，请检查文件是否已被移动或删除：%1").arg(path));
        stamps.insert(path, {{}, "absent"});
        return {};
    }
    const auto identity = regularFileIdentity(info.filesystemFilePath());
    require(identity.has_value(), QCoreApplication::translate("GameInstance", "配置或清单不是普通文件：%1").arg(path));
    const auto data = readSmall(path, limit);
    require(!data.isEmpty() && regularFileIdentity(info.filesystemFilePath()) == identity,
            QCoreApplication::translate("GameInstance", "配置或清单为空或读取期间被替换：%1").arg(path));
    const Stamp stamp{*identity, hash(data)};
    require(!stamps.contains(path) || stamps.value(path) == stamp,
            QCoreApplication::translate("GameInstance", "读取期间配置已变化：%1").arg(path));
    stamps.insert(path, stamp);
    return data;
}

QJsonObject Plan::object(const QString &path, bool optional, qint64 limit) {
    const auto data = read(path, limit, optional);
    return data.isNull() ? QJsonObject{} : life::parseObject(data);
}

void Plan::replace(const QString &path, const QJsonObject &doc) {
    const auto bytes = encode(doc);
    require(stamps.contains(path), QCoreApplication::translate("GameInstance", "尚未核对原文件：%1").arg(path));
    if (stamps.value(path).digest != hash(bytes)) patches.append({path, bytes});
}

void Plan::checkFile(const QString &path) const {
    const auto old = stamps.constFind(path);
    require(old != stamps.cend(), QCoreApplication::translate("GameInstance", "未核对文件：%1").arg(path));
    const QFileInfo info(path);
    const auto available = old->digest == "absent"
        ? !occupied(info)
        : regularFileIdentity(info.filesystemFilePath()) == old->identity &&
              hash(readSmall(path, life::maxManifest)) == old->digest;
    require(available, QCoreApplication::translate("GameInstance", "文件已被外部更改，已停止覆盖：%1").arg(path));
}

void Plan::checkDirectories() const {
    for (auto it = stamps.cbegin(); it != stamps.cend(); ++it) {
        if (it->digest == "dir")
            require(directoryId(QDir(it.key())) == it->identity, QCoreApplication::translate("GameInstance", "目录已更换：%1").arg(it.key()));
        else if (it->digest == "absent-dir")
            require(!occupied(QFileInfo(it.key())), QCoreApplication::translate("GameInstance", "目标目录已出现：%1").arg(it.key()));
    }
}

void Plan::checkWorlds(const QDir &dir) const {
    (void)directoryId(dir);
    life::checkDirectory(QDir(dir.filePath("zml")), true);
    const QDir natives(dir.filePath("zml/natives"));
    if (occupied(QFileInfo(natives.path()))) {
        (void)directoryId(natives);
        require(natives.entryList({"launch-*"}, allEntries).isEmpty(),
                QCoreApplication::translate("GameInstance", "上次启动的工作目录仍在使用或尚未清理。请确认游戏及启动准备都已结束：%1").arg(natives.path()));
    }
    life::checkDirectory(QDir(dir.filePath("zml/disabled-resources")), true);
    for (const auto *part : {"saves", "zml/disabled-resources/saves"}) {
        const QDir saves(dir.filePath(part));
        if (!occupied(QFileInfo(saves.path()))) continue;
        (void)directoryId(saves);
        for (const auto &world : saves.entryInfoList(allEntries)) {
            checkpoint(cancel);
            require(!link(world), QCoreApplication::translate("GameInstance", "世界目录中存在链接，请先检查。"));
            if (!world.isDir()) continue;
            (void)directoryId(QDir(world.absoluteFilePath()));
            worldLock(QDir(world.absoluteFilePath()).filePath("session.lock"));
        }
    }
}

void Plan::addAffected(const QDir &path) {
    const auto name = path.absolutePath();
    if (affected.contains(name)) return;
    affected.append(name);
    if (!occupied(QFileInfo(name))) return;
    watchDirectory(path);
    watchDirectory(QDir(path.filePath("zml")), true);
    require(!occupied(QFileInfo(path.filePath("zml/cloud-sync.lock"))),
            QCoreApplication::translate("GameInstance", "实例正在云同步或遗留同步锁，请检查后重试。"));
    checkWorlds(path);
}

void Plan::prepareTree() {
    const auto tree = root.filePath("zml/instanceNodes.json");
    const auto selection = root.filePath("zml/instanceSelection.json");
    const auto raw = read(tree, jsonLimit, true);
    const auto doc = raw.isNull() ? QJsonDocument(QJsonArray{}) : QJsonDocument::fromJson(raw);
    require(doc.isArray(), QCoreApplication::translate("GameInstance", "无法读取实例分组，请先修复 instanceNodes.json。"));
    const auto nodes = doc.array();
    const bool restoring = change.operation == Operation::Restore;
    const bool removing = change.operation == Operation::Delete || change.operation == Operation::Trash;
    const auto target = folded(change.newName);
    QJsonArray next;
    QHash<QString, QString> parents;
    QSet<QString> folders, children;
    for (const auto &item : nodes) {
        checkpoint(cancel);
        auto node = item.toObject();
        const auto parent = node["parent"].toString(), child = node["child"].toString();
        require(node.size() == 2 && node["parent"].isString() && node["child"].isString() &&
                    (parent.isEmpty() || nodeName(parent)) && nodeName(child) && !parents.contains(child),
                QCoreApplication::translate("GameInstance", "实例分组记录有误或包含重复节点。"));
        parents.insert(child, parent);
        if (!parent.isEmpty()) folders.insert(parent);
        children.insert(child);
        if (!change.newName.isEmpty())
            require(folded(child) != target && folded(parent) != target, QCoreApplication::translate("GameInstance", "目标名称与已有分组或节点冲突。"));
        if (!restoring && child == change.name) {
            change.parent = parent;
            if (removing) {
                entry.parent = parent;
                continue;
            }
            node.insert("child", change.newName);
        }
        next.append(node);
    }
    validateTree(parents);
    for (const auto &folder : std::as_const(folders))
        require(!isInstance(root, folder), QCoreApplication::translate("GameInstance", "实例不能作为分组：%1").arg(folder));
    if (removing && !entry.parent.isEmpty() && !children.contains(entry.parent)) {
        // 移走隐式根集合的最后一个成员时也保留空集合。
        bool remains = false;
        for (const auto &item : next) remains |= item.toObject()["parent"] == entry.parent;
        if (!remains) next.append(QJsonObject{{"parent", ""}, {"child", entry.parent}});
    }
    if (restoring) {
        change.parent.clear();
        if (!entry.parent.isEmpty() && (folders.contains(entry.parent) || children.contains(entry.parent)) &&
            !isInstance(root, entry.parent)) {
            change.parent = entry.parent;
            next.append(QJsonObject{{"parent", entry.parent}, {"child", change.newName}});
        }
    }
    if (next != nodes) patches.append({tree, QJsonDocument(next).toJson()});

    auto selected = object(selection, true);
    require(stamps.value(selection).digest == "absent" || selected["selectedInstance"].isString(),
            QCoreApplication::translate("GameInstance", "实例选择配置损坏，请先修复 instanceSelection.json。"));
    const auto name = selected["selectedInstance"].toString();
    require(name.isEmpty() || isInstance(root, name), QCoreApplication::translate("GameInstance", "已选实例不再存在，请重新选择后重试。"));
    change.selectedInstance = name;
    if (!restoring && name == change.name) {
        entry.wasSelected = true;
        change.selectedInstance = change.newName;
    }
    if (restoring && name.isEmpty() && entry.wasSelected) change.selectedInstance = change.newName;
    if (change.selectedInstance != name) {
        selected.insert("selectedInstance", change.selectedInstance);
        replace(selection, selected);
    }
}
} // namespace zml::instances::detail
