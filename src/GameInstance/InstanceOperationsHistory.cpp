#include "InstanceOperations_p.hpp"
#include <QCoreApplication>

namespace zml::instances::detail {
namespace {
QDir activeHistory(const QDir &root, bool version, const QString &name) {
    const auto key = hash(relative(version, name).toUtf8());
    return QDir(root.filePath("zml/snapshots/" + QString::fromLatin1(key)));
}

// 只迁移索引。清单文件名覆盖其字节摘要，配置修订版还引用上一条记录的完整文件名。
void indexRevision(Plan &plan, const QFileInfo &folder, bool configuration,
                   QHash<QString, QString> &keys) {
    const QDir dir(folder.absoluteFilePath());
    plan.watchDirectory(dir);
    const auto path = dir.filePath(life::manifestName);
    const auto bytes = plan.read(path, life::maxManifest);
    const auto doc = life::parseObject(bytes);
    const auto &change = plan.change;
    Revision revision{dir.path(), {}, {}, doc["format"] == "zml-local-snapshot"};
    if (revision.local) {
        const auto id = folder.fileName();
        const auto sequence = doc["sequence"].toInt(-1);
        const auto created = QDateTime::fromString(doc["created"].toString(), Qt::ISODateWithMs);
        const auto prefix = configuration ? QStringLiteral("%1").arg(sequence, 10, 10, QChar('0'))
                                          : created.toUTC().toString("yyyyMMdd-HHmmss-zzz");
        require(doc["version"].toInt() == 2 && doc["kind"] == (configuration ? "configuration" : "full") &&
                    doc["instance"] == relative(change.versionAsInstance, change.name) &&
                    created.isValid() && (configuration ? sequence > 0 : sequence == 0) &&
                    id == prefix + '-' + QString::fromLatin1(hash(bytes)),
                QCoreApplication::translate("GameInstance", "快照编号或清单校验值不符，未迁移历史记录：%1").arg(id));
        if (configuration && sequence > 1) {
            const auto old = doc["parent"].toString();
            const auto previous = QStringLiteral("%1-").arg(sequence - 1, 10, 10, QChar('0'));
            require(old.startsWith(previous) && keys.contains(old),
                    QCoreApplication::translate("GameInstance", "找不到此配置修订版依赖的上一条记录，未迁移历史记录：%1").arg(id));
            revision.parent = keys.value(old);
        } else {
            require(doc["parent"].toString().isEmpty(), QCoreApplication::translate("GameInstance", "快照包含无效的父版本。"));
        }
        if (!configuration && change.versionAsInstance) {
            const auto json = folded(change.newName + ".json"), jar = folded(change.newName + ".jar");
            for (const auto &file : doc["state"].toObject()["files"].toObject().keys()) {
                const auto key = folded(file.section('/', 0, 0));
                require(key != json && key != jar && key != json + ".sha1" && key != jar + ".sha1",
                        QCoreApplication::translate("GameInstance", "历史文件会与新版本名冲突，请换一个名称：%1").arg(file));
            }
        }
        const auto after = migratedManifest(revision, bytes, change);
        const auto name = prefix + '-' + QString::fromLatin1(hash(after));
        revision.next = folder.dir().filePath(name);
        require(!occupied(QFileInfo(revision.next)), QCoreApplication::translate("GameInstance", "迁移后的历史索引已经存在。"));
        keys.insert(id, name);
    } else {
        require(!configuration && doc["format"] == "zml-instance" && doc["version"].toInt() == 1 &&
                    doc["kind"] == "snapshot" && doc["instance"] == change.name &&
                    doc["files"].isArray() && folder.fileName().section('-', -1).size() != 64,
                QCoreApplication::translate("GameInstance", "发现无法识别的历史记录，未改名：%1").arg(folder.fileName()));
        plan.watchDirectory(QDir(dir.filePath("game")));
    }
    plan.revisions.append(std::move(revision));
}

void scan(Plan &plan, const QDir &folder, bool configurations) {
    QHash<QString, QString> keys;
    QSet<QString> sequences;
    for (const auto &item : folder.entryInfoList(allEntries, QDir::Name)) {
        checkpoint(plan.cancel);
        require(!link(item) && item.isDir() && !item.fileName().startsWith('.'),
                QCoreApplication::translate("GameInstance", "快照目录中有未完成的写入或未知条目：%1").arg(item.fileName()));
        if (!configurations && item.fileName() == "versions") {
            const QDir versionDir(item.absoluteFilePath());
            plan.watchDirectory(versionDir);
            scan(plan, versionDir, true);
            continue;
        }
        if (configurations) {
            const auto sequence = item.fileName().left(10);
            require(!sequences.contains(sequence), QCoreApplication::translate("GameInstance", "配置修订版序号重复。"));
            sequences.insert(sequence);
        }
        indexRevision(plan, item, configurations, keys);
    }
}
} // namespace

QByteArray migratedManifest(const Revision &revision, const QByteArray &bytes, const Change &change) {
    auto doc = life::parseObject(bytes);
    doc.insert("instance", revision.local ? relative(change.versionAsInstance, change.newName) : change.newName);
    if (!revision.parent.isEmpty()) doc.insert("parent", revision.parent);
    if (revision.local && change.versionAsInstance && doc["kind"] == life::fullKind) {
        // 实例快照可能收录旧名称下的校验文件。原始对象和历史内容不变，但不能在
        // 恢复时因旧清单没有新名称而移除本次改名生成或搬迁的校验文件。
        auto paths = doc["protected"].toArray();
        for (const auto *suffix : {".json.sha1", ".jar.sha1"}) {
            const auto path = change.newName + suffix;
            if (life::safeName(path) && !paths.contains(path)) paths.append(path);
        }
        doc.insert("protected", paths);
    }
    const auto result = encode(doc);
    require(result.size() <= life::maxManifest, QCoreApplication::translate("GameInstance", "迁移后的快照清单过大。"));
    return result;
}

void Plan::prepareHistory() {
    watchDirectory(QDir(root.filePath("zml/snapshots")), true);
    history = change.operation == Operation::Restore
        ? QDir(trash.filePath("history"))
        : activeHistory(root, change.versionAsInstance, change.name);
    watchDirectory(history, true);
    change.hadHistory = history.exists();
    if (change.operation == Operation::Delete) return;
    nextHistory = change.operation == Operation::Trash
        ? QDir(trash.filePath("history"))
        : activeHistory(root, change.versionAsInstance, change.newName);
    require(!occupied(QFileInfo(nextHistory.path())),
            QCoreApplication::translate("GameInstance", "目标名称已有快照历史，不能混用两个实例的历史。"));
    if (change.operation == Operation::Restore)
        require(change.hadHistory == entry.hadHistory, QCoreApplication::translate("GameInstance", "回收站中的历史目录已变化。"));
    else
        entry.hadHistory = change.hadHistory;
    if (change.hadHistory && renaming()) scan(*this, history, false);
}
} // namespace zml::instances::detail
