#include "InstanceOperations_p.hpp"
#include "AppContext/AppContext.hpp"
#include <QCoreApplication>
#include <QFile>
#include <QRegularExpression>
#include <QUuid>
#include <algorithm>

namespace zml::instances::detail {
namespace {
QString freshId() { return QUuid::createUuid().toString(QUuid::Id128); }

QDir checkedRoot(const QDir &root) {
    require(root.isAbsolute() && !root.isRoot(), QCoreApplication::translate("GameInstance", "请指定完整的游戏根目录。"));
    (void)directoryId(root);
    const QDir real(root.canonicalPath());
    require(real.isAbsolute() && !real.isRoot(), QCoreApplication::translate("GameInstance", "无法确定游戏根目录。"));
    for (const auto *part : {"instances", "versions", "zml", "zml/instance-trash", "zml/snapshots"}) {
        const QDir child(real.filePath(part));
        if (occupied(QFileInfo(child.path()))) (void)directoryId(child);
    }
    return real;
}

QString jsonId(const QJsonObject &doc) {
    const auto id = doc.value("id").toString();
    require(doc["format"] == "zml-instance-identity" && doc["version"].toInt() == 1 && validId(id),
            QCoreApplication::translate("GameInstance", "实例身份记录无效。"));
    return id;
}

QJsonObject identity(const QString &id) {
    return {{"format", "zml-instance-identity"}, {"version", 1}, {"id", id}};
}

void verifyClient(const QDir &game, const QString &name, bool version, Plan *plan) {
    const auto read = [&](const QString &path, qint64 limit) {
        return plan ? plan->object(path, false, limit) : life::parseObject(readSmall(path, limit));
    };
    const QDir zml(game.filePath("zml"));
    if (occupied(QFileInfo(zml.path()))) (void)directoryId(zml);
    const auto cfg = game.filePath("zml/config.json");
    if (!version || occupied(QFileInfo(cfg))) (void)read(cfg, jsonLimit);
    if (!version) return;
    const auto metadata = game.filePath("zml/version.json");
    if (occupied(QFileInfo(metadata))) {
        const auto managed = read(metadata, 64 * 1024).value("managed");
        require(managed.isUndefined() || managed == false, QCoreApplication::translate("GameInstance", "托管版本或无效的版本元数据不能操作。"));
    }
    const auto json = read(game.filePath(name + ".json"), jsonLimit);
    require(life::safeName(json["id"].toString()), QCoreApplication::translate("GameInstance", "版本绑定实例的 JSON 没有有效的 id。"));
}

// 活跃和回收站内的同名项可以独立存在，但同一实例身份不能同时指向两个目录。
void checkNamespace(Plan &plan) {
    const auto &change = plan.change;
    const auto live = change.operation != Operation::Restore && change.operation != Operation::Purge;
    const auto target = folded(change.newName);
    for (const auto *part : {"instances", "versions"}) {
        const QDir dir(plan.root.filePath(part));
        plan.watchDirectory(dir, true);
        for (const auto &item : dir.entryInfoList(allEntries, QDir::Name)) {
            checkpoint(plan.cancel);
            const auto sameSource = live && item.absoluteFilePath() == plan.game.absolutePath();
            const auto key = folded(item.fileName());
            if (sameSource) continue;
            require((!live || key != folded(change.name)) && (target.isEmpty() || key != target),
                    QCoreApplication::translate("GameInstance", "已有同名实例、版本或目录：%1").arg(item.fileName()));
            if (!item.isDir() || link(item)) continue;
            const QDir other(item.absoluteFilePath());
            const QFileInfo zml(other.filePath("zml"));
            if (!zml.isDir() || link(zml)) continue;
            if (occupied(QFileInfo(other.filePath(identityPath))))
                require(readId(other) != change.instanceId, QCoreApplication::translate("GameInstance", "另一个实例使用了相同的身份，请检查副本。"));
        }
    }
    const QDir bin(plan.root.filePath(trashPath));
    for (const auto &item : bin.entryInfoList(allEntries, QDir::Name)) {
        checkpoint(plan.cancel);
        if (item.fileName() == change.trashId) continue;
        if (!validId(item.fileName()) || !item.isDir() || link(item)) continue;
        const auto other = run([&] { return loadEntry(QDir(item.absoluteFilePath())); });
        if (other)
            require(other->instanceId != change.instanceId,
                    QCoreApplication::translate("GameInstance", "回收站中已存在相同的实例身份。"));
    }
}

void prepareLive(Plan &plan) {
    auto &change = plan.change;
    validateName(change.name, change.versionAsInstance);
    plan.game = QDir(plan.root.filePath(relative(change.versionAsInstance, change.name)));
    plan.watchDirectory(plan.game);
    verifyClient(plan.game, change.name, change.versionAsInstance, &plan);
    change.sourceIdentity = directoryId(plan.game);
    const auto id = readId(plan.game, &plan);
    if (change.operation == Operation::Delete) {
        change.instanceId = id;
        return;
    }
    if (change.instanceId.isEmpty()) change.instanceId = id.isEmpty() ? freshId() : id;
    require(id.isEmpty() || id == change.instanceId, QCoreApplication::translate("GameInstance", "实例身份已改变，请重新选择。"));
    if (id.isEmpty()) plan.replace(plan.game.filePath(identityPath), identity(change.instanceId));
    if (change.operation == Operation::Trash) {
        if (change.trashId.isEmpty()) change.trashId = freshId();
        plan.trash = QDir(plan.root.filePath(QString(trashPath) + '/' + change.trashId));
        require(!occupied(QFileInfo(plan.trash.path())), QCoreApplication::translate("GameInstance", "回收站条目已存在。"));
        plan.watchDirectory(plan.trash, true);
        plan.destination = QDir(plan.trash.filePath("game"));
        plan.entry.id = change.trashId;
        plan.entry.instanceId = change.instanceId;
        plan.entry.name = change.name;
        plan.entry.versionAsInstance = change.versionAsInstance;
        plan.entry.deleted = QDateTime::currentDateTimeUtc();
    } else {
        require(folded(change.name) != folded(change.newName),
                QCoreApplication::translate("GameInstance", "新名称与原名称相同，或仅大小写和 Unicode 形式不同。"));
    }
}

void prepareDeleted(Plan &plan) {
    auto &change = plan.change;
    require(validId(change.trashId), QCoreApplication::translate("GameInstance", "回收站编号无效。"));
    plan.trash = QDir(plan.root.filePath(QString(trashPath) + '/' + change.trashId));
    plan.entry = loadEntry(plan.trash, &plan);
    change.name = plan.entry.name;
    change.instanceId = plan.entry.instanceId;
    change.deleted = plan.entry.deleted;
    change.versionAsInstance = plan.entry.versionAsInstance;
    change.hadHistory = plan.entry.hadHistory;
    change.purging = plan.entry.purging;
    plan.game = QDir(plan.trash.filePath("game"));
    change.sourceIdentity = change.purging ? directoryId(plan.trash) : directoryId(plan.game);
    if (change.operation == Operation::Restore) {
        require(!change.purging, QCoreApplication::translate("GameInstance", "此条目已开始永久删除，不能恢复。"));
        if (change.newName.isEmpty()) change.newName = change.name;
        require(change.newName == change.name || folded(change.newName) != folded(change.name),
                QCoreApplication::translate("GameInstance", "请使用原名称或不同的新名称。"));
    }
}

Plan prepare(Change request, Cancel cancel) {
    checkpoint(cancel);
    Plan plan;
    plan.cancel = std::move(cancel);
    plan.root = checkedRoot(QDir(request.root));
    plan.watchDirectory(plan.root);
    const QDir zml(plan.root.filePath("zml"));
    if (zml.exists()) plan.watchDirectory(zml);
    plan.watchDirectory(QDir(plan.root.filePath(trashPath)), true);
    require(zml.entryList({".instance-operation-*"}, allEntries).isEmpty(),
            QCoreApplication::translate("GameInstance", "上次实例操作未完成。请保留以下目录中的临时文件，检查实例后再试：%1").arg(zml.path()));
    auto &change = plan.change;
    change = std::move(request);
    change.root = plan.root.absolutePath();
    change.files = change.bytes = 0;
    change.references.clear();
    const bool purge = change.operation == Operation::Purge;
    if (purge || change.operation == Operation::Restore)
        prepareDeleted(plan);
    else
        prepareLive(plan);

    if (change.operation == Operation::Restore || change.operation == Operation::Rename) {
        validateName(change.newName, change.versionAsInstance);
        plan.destination = QDir(plan.root.filePath(relative(change.versionAsInstance, change.newName)));
        require(!occupied(QFileInfo(plan.destination.path())), QCoreApplication::translate("GameInstance", "目标目录已存在。"));
        plan.addAffected(plan.destination);
    }
    if (!change.purging) {
        plan.addAffected(plan.game);
        checkNamespace(plan);
        if (change.versionAsInstance) plan.prepareVersions();
    } else if (occupied(QFileInfo(plan.game.path()))) {
        plan.addAffected(plan.game);
    }
    if (!purge) {
        plan.prepareHistory();
        plan.prepareTree();
    }
    if (purge || change.operation == Operation::Delete) plan.preparePurge();
    plan.affected.sort();
    checkpoint(plan.cancel);
    return plan;
}

Preview livePreview(const QDir &game, Operation operation, const QString &newName, Cancel cancel) {
    require(game.isAbsolute(), QCoreApplication::translate("GameInstance", "需要实例的绝对路径。"));
    const QFileInfo info(game.absolutePath());
    const auto parent = info.dir();
    const auto version = parent.dirName() == "versions";
    require(version || parent.dirName() == "instances", QCoreApplication::translate("GameInstance", "请选择真实的游戏实例。"));
    Change change{};
    change.operation = operation;
    change.root = QFileInfo(parent.absolutePath()).dir().absolutePath();
    change.name = info.fileName();
    change.newName = newName;
    change.versionAsInstance = version;
    return prepare(change, std::move(cancel)).finish();
}

Preview trashPreview(const QDir &root, Operation operation, const QString &id, const QString &newName,
                     Cancel cancel) {
    Change change{};
    change.operation = operation;
    change.root = root.path();
    change.trashId = id;
    change.newName = newName;
    return prepare(change, std::move(cancel)).finish();
}

struct Locks {
    std::vector<std::unique_ptr<QLockFile>> files;
    QList<InstanceModLock::Ptr> leases;

    void acquire(const QString &path) {
        const QFileInfo info(path);
        require(!occupied(info) || (!link(info) && hardLinkCount(info.filesystemFilePath()) == 1u),
                QCoreApplication::translate("GameInstance", "实例锁路径不可用：%1").arg(path));
        auto lock = std::make_unique<QLockFile>(path);
        lock->setStaleLockTime(0);
        require(lock->tryLock(0), QCoreApplication::translate("GameInstance", "游戏正在运行或有安装、快照、同步等任务，请稍后再试。"));
        files.push_back(std::move(lock));
    }

    explicit Locks(const Plan &plan) {
        const auto root = checkedRoot(plan.root);
        require(directoryId(root) == plan.stamps.value(root.path()).identity,
                QCoreApplication::translate("GameInstance", "游戏根目录已更换。"));
        const QDir folder(root.filePath("zml"));
        if (!folder.exists()) require(root.mkdir("zml"), QCoreApplication::translate("GameInstance", "无法创建实例锁目录。"));
        (void)directoryId(folder);
        acquire(folder.filePath(".instance-create.lock"));
        acquire(folder.filePath("install.lock"));
        for (const auto &game : plan.affected) {
            const auto key = hash(root.relativeFilePath(game).toUtf8());
            acquire(folder.filePath(".lifecycle-" + QString::fromLatin1(key) + ".lock"));
            auto lease = InstanceModLock::acquire(QDir(game));
            if (!lease) throw Failure{lease.error()};
            leases.append(std::move(*lease));
        }
    }
};
} // namespace

Preview Plan::finish() && {
    cancel.reset();
    return Preview(std::make_shared<const Plan>(std::move(*this)));
}

bool validId(const QString &id) {
    static const QRegularExpression identifier(QStringLiteral(R"(\A[0-9a-f]{32}\z)"));
    return id.contains(identifier) && id != QString(32, QLatin1Char('0'));
}

void validateName(const QString &name, bool version) {
    static const QRegularExpression invisible(QStringLiteral(R"([\x7f\x{202a}-\x{202e}\x{2066}-\x{2069}])"));
    require(life::safeName(name) && name.isValidUtf16() && name == name.trimmed() && !name.startsWith('.') &&
                !name.contains(invisible) && (!version || name.toUtf8().size() <= 250),
            QCoreApplication::translate("GameInstance", "名称无效。请去掉路径符号、首尾空格、开头的点、保留设备名或过长的文字。"));
}

QString readId(const QDir &game, Plan *plan) {
    const auto file = game.filePath(identityPath);
    if (plan) {
        plan->watchDirectory(QDir(game.filePath("zml")), true);
        const auto bytes = plan->read(file, 4096, true);
        return bytes.isNull() ? QString{} : jsonId(life::parseObject(bytes));
    }
    life::checkDirectory(game);
    life::checkDirectory(QDir(game.filePath("zml")), true);
    if (!occupied(QFileInfo(file))) return {};
    return jsonId(life::parseObject(readSmall(file, 4096)));
}

QJsonObject encodeEntry(const TrashEntry &entry) {
    return {{"format", "zml-instance-trash"}, {"version", 1}, {"id", entry.id},
            {"instanceId", entry.instanceId}, {"name", entry.name}, {"versionAsInstance", entry.versionAsInstance},
            {"parent", entry.parent}, {"wasSelected", entry.wasSelected}, {"hadHistory", entry.hadHistory},
            {"purging", entry.purging}, {"deleted", entry.deleted.toUTC().toString(Qt::ISODateWithMs)}};
}

TrashEntry loadEntry(const QDir &dir, Plan *plan) {
    (void)directoryId(dir);
    if (plan) plan->watchDirectory(dir);
    const auto path = dir.filePath(entryFile);
    const auto doc = plan ? plan->object(path, false, 64 * 1024) : life::parseObject(readSmall(path, 64 * 1024));
    TrashEntry entry;
    entry.id = doc["id"].toString();
    entry.instanceId = doc["instanceId"].toString();
    entry.name = doc["name"].toString();
    entry.versionAsInstance = doc["versionAsInstance"].toBool();
    entry.parent = doc["parent"].toString();
    entry.wasSelected = doc["wasSelected"].toBool();
    entry.hadHistory = doc["hadHistory"].toBool();
    entry.purging = doc["purging"].toBool();
    entry.deleted = QDateTime::fromString(doc["deleted"].toString(), Qt::ISODateWithMs);
    require(validId(entry.id) && entry.id == dir.dirName() && validId(entry.instanceId) && entry.deleted.isValid() &&
                doc == encodeEntry(entry), QCoreApplication::translate("GameInstance", "回收站记录损坏或身份不符。"));
    validateName(entry.name, entry.versionAsInstance);
    for (const auto &item : dir.entryInfoList(allEntries))
        require(!link(item) && (item.fileName() == entryFile || (item.isDir() &&
                                (item.fileName() == "game" || (entry.hadHistory && item.fileName() == "history")))),
                QCoreApplication::translate("GameInstance", "回收站条目内出现未知文件或链接。"));
    const QDir game(dir.filePath("game"));
    const QDir history(dir.filePath("history"));
    if (game.exists() || !entry.purging) {
        (void)directoryId(game);
        if (plan) plan->watchDirectory(game);
        if (!entry.purging || occupied(QFileInfo(game.filePath(identityPath)))) {
            require(readId(game, plan) == entry.instanceId, QCoreApplication::translate("GameInstance", "回收站实例身份不符。"));
        }
        if (!entry.purging) {
            verifyClient(game, entry.name, entry.versionAsInstance, plan);
        } else if (entry.versionAsInstance && occupied(QFileInfo(game.filePath("zml/version.json")))) {
            life::checkDirectory(QDir(game.filePath("zml")));
            const auto managed = life::parseObject(readSmall(game.filePath("zml/version.json"), 64 * 1024)).value("managed");
            require(managed.isUndefined() || managed == false, QCoreApplication::translate("GameInstance", "不能删除托管版本或损坏的元数据。"));
        }
    }
    if (entry.hadHistory && (history.exists() || !entry.purging)) (void)directoryId(history);
    return entry;
}
} // namespace zml::instances::detail

namespace zml::instances {
using namespace detail;

const Change &Preview::change() const { return plan->change; }

Result<QString> instanceId(const QDir &game) {
    return run([&] { return readId(game); });
}

Result<Preview> previewRename(const QDir &game, const QString &name, Cancel cancel) {
    return run([&] { return livePreview(game, Operation::Rename, name, std::move(cancel)); });
}

Result<Preview> previewDelete(const QDir &game, Cancel cancel) {
    return run([&] { return livePreview(game, Operation::Delete, {}, std::move(cancel)); });
}

Result<Preview> previewTrash(const QDir &game, Cancel cancel) {
    return run([&] { return livePreview(game, Operation::Trash, {}, std::move(cancel)); });
}

Result<QList<TrashEntry>> trashEntries(const QDir &root, Cancel cancel) {
    return run([&] {
        checkpoint(cancel);
        QList<TrashEntry> items;
        const QDir bin(checkedRoot(root).filePath(trashPath));
        for (const auto &info : bin.entryInfoList(allEntries, QDir::Name)) {
            checkpoint(cancel);
            const auto entry = run([&] {
                require(validId(info.fileName()) && !link(info) && info.isDir(),
                        QCoreApplication::translate("GameInstance", "未知的回收站项目，请手动检查。"));
                return loadEntry(QDir(info.absoluteFilePath()));
            });
            if (!entry) {
                TrashEntry broken;
                broken.id = info.fileName();
                broken.error = entry.error();
                items.append(broken);
            } else {
                items.append(*entry);
            }
        }
        std::ranges::stable_sort(items, std::greater{}, &TrashEntry::deleted);
        return items;
    });
}

Result<Preview> previewRestore(const QDir &root, const QString &id, const QString &newName, Cancel cancel) {
    return run([&] { return trashPreview(root, Operation::Restore, id, newName, std::move(cancel)); });
}

Result<Preview> previewPurge(const QDir &root, const QString &id, Cancel cancel) {
    return run([&] { return trashPreview(root, Operation::Purge, id, {}, std::move(cancel)); });
}

Result<Change> apply(const Preview &preview, Confirmation confirmation, const QString &typedName, Cancel cancel) {
    return run([&] {
        checkpoint(cancel);
        require(bool(preview.plan), QCoreApplication::translate("GameInstance", "操作预览已失效。"));
        const auto &old = *preview.plan;
        const bool purge = old.change.operation == Operation::Purge;
        const bool permanent = purge || old.change.operation == Operation::Delete;
        require(confirmation == (permanent ? Confirmation::DeletePermanently : Confirmation::Proceed) &&
                    (!purge || typedName == old.change.name),
                QCoreApplication::translate("GameInstance", "操作未确认，或永久删除时输入的名称不匹配。"));
        const Locks locks(old);
        auto plan = prepare(old.change, std::move(cancel));
        // 旧的第三方版本可完全没有根 zml 目录。锁目录仅在确认后创建。
        auto expected = old.stamps;
        const auto zml = old.root.filePath("zml");
        if (!expected.contains(zml)) expected.insert(zml, {directoryId(QDir(zml)), "dir"});
        require(plan.stamps == expected && plan.affected == old.affected && plan.removals == old.removals &&
                    plan.change.instanceId == old.change.instanceId &&
                    plan.change.sourceIdentity == old.change.sourceIdentity,
                QCoreApplication::translate("GameInstance", "预览后实例、引用、配置或历史已变化，请重新检查。"));
        if (purge) {
            plan.executePurge();
        } else {
            // 与后台模组扫描互斥，避免它在改名后按旧路径重新创建目录。
            const auto index = plan.affected.indexOf(plan.game.absolutePath());
            require(index >= 0, QCoreApplication::translate("GameInstance", "实例锁无效。"));
            const auto result = InstanceModIndex::publishRestore(plan.game, locks.leases.at(index), true,
                [&]() -> Result<void> {
                    return run([&] { plan.publish(); });
                });
            if (!result) throw Failure{result.error()};
        }
        return plan.change;
    });
}

void refreshInstances(DotMinecraft &minecraft) {
    auto &context = minecraft.appContext.get();
    minecraft.instanceNodes.clear();
    minecraft.selectedInstance.clear();
    context.initializeInstances(minecraft);
    for (auto &other : context.minecraftDirs) {
        if (&other == &minecraft || other.dotMinecraftDirectory.canonicalPath() != minecraft.dotMinecraftDirectory.canonicalPath())
            continue;
        other.instances = minecraft.instances;
        other.versions = minecraft.versions;
        other.instanceNodes = minecraft.instanceNodes;
        other.selectedInstance = minecraft.selectedInstance;
        other.modHashIndex = minecraft.modHashIndex;
    }
}
} // namespace zml::instances
