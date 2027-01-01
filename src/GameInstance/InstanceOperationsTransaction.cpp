#include "InstanceOperations_p.hpp"
#include <QCoreApplication>
#include <QFile>
#include <algorithm>

namespace zml::instances::detail {
#ifdef ZML_INSTANCE_OPERATIONS_TESTS
thread_local std::function<void()> beforeTreeCommit;
#endif
namespace {
using Identity = std::expected<FileIdentity, std::error_code>;

Identity identify(const QString &path, bool directory) {
    const auto native = QFileInfo(path).filesystemFilePath();
    return directory ? directoryIdentity(native) : regularFileIdentity(native);
}

void verifyParents(const Plan &plan, const QString &path) {
    QDir parent(plan.root);
    require(directoryId(parent) == plan.stamps.value(parent.path()).identity, QCoreApplication::translate("GameInstance", "游戏根目录已更换。"));
    const auto relative = parent.relativeFilePath(path);
    require(!QDir::isAbsolutePath(relative) && !relative.startsWith("../") && relative != "..",
            QCoreApplication::translate("GameInstance", "操作路径超出游戏目录。"));
    const auto parts = relative.split('/');
    for (qsizetype i = 0; i + 1 < parts.size(); ++i) {
        parent = QDir(parent.filePath(parts.at(i)));
        const auto id = directoryId(parent);
        const auto stamp = plan.stamps.constFind(parent.absolutePath());
        require(stamp == plan.stamps.cend() || stamp->digest != "dir" || id == stamp->identity,
                QCoreApplication::translate("GameInstance", "操作目录被外部替换：%1").arg(parent.path()));
    }
}

void relocate(const Plan &plan, const QString &from, const QString &to, bool directory, const FileIdentity &id) {
    verifyParents(plan, from);
    verifyParents(plan, to);
    require(identify(from, directory) == id && !occupied(QFileInfo(to)),
            QCoreApplication::translate("GameInstance", "原文件或目录已变化，或目标位置已被占用：%1").arg(to));
    if (directory) {
        life::moveDirectory(from, to);
    } else {
        require(bool(moveFileNoReplace(QFileInfo(from).filesystemFilePath(), QFileInfo(to).filesystemFilePath())),
                QCoreApplication::translate("GameInstance", "无法移动文件，请检查权限及所在磁盘：%1").arg(to));
    }
}

void journal(const QTemporaryDir &stage, const QJsonObject &doc) {
    const auto path = stage.filePath("journal.jsonl");
    const QFileInfo info(path);
    const auto bytes = encode(doc) + '\n';
    QFile file(path);
    require((!occupied(info) || (!link(info) && hardLinkCount(info.filesystemFilePath()) == 1u)) &&
                file.open(QIODevice::WriteOnly | QIODevice::Append) &&
                file.write(bytes) == bytes.size() && file.flush(),
            QCoreApplication::translate("GameInstance", "无法保存还原实例所需的操作记录。"));
}

std::unique_ptr<QLockFile> cloudLock(const QDir &game) {
    (void)directoryId(game);
    const QDir zml(game.filePath("zml"));
    if (!occupied(QFileInfo(zml.path()))) return {};
    (void)directoryId(zml);
    const auto path = zml.filePath("cloud-sync.lock");
    auto lock = std::make_unique<QLockFile>(path);
    lock->setStaleLockTime(0);
    require(!occupied(QFileInfo(path)) && lock->tryLock(0),
            QCoreApplication::translate("GameInstance", "实例正在同步，或无法创建同步锁：%1").arg(game.path()));
    return lock;
}
} // namespace

Transaction::Transaction(Plan &plan)
    : plan(plan), stage(plan.root.filePath("zml/.instance-operation-XXXXXX")) {
    require(stage.isValid(), QCoreApplication::translate("GameInstance", "无法创建本次实例操作所需的临时目录。"));
    plan.watchDirectory(QDir(stage.path()));
    journal(stage, {{"format", "zml-instance-operation"}, {"version", 1},
                    {"instanceId", plan.change.instanceId}, {"name", plan.change.name},
                    {"newName", plan.change.newName}, {"trashId", plan.change.trashId}});
    // 只允许显式清理本事务创建的文件。回退失败时不能由析构函数递归移除旧数据。
    stage.setAutoRemove(false);
}

void Transaction::record(const Move &move) {
    verifyParents(plan, stage.filePath("journal.jsonl"));
    journal(stage, {{"from", move.from.isEmpty() ? QString{} : plan.root.relativeFilePath(move.from)},
                    {"to", plan.root.relativeFilePath(move.to)}, {"directory", move.directory}});
}

void Transaction::move(const QString &from, const QString &to, bool directory) {
    checkpoint(plan.cancel);
    const auto id = identify(from, directory);
    require(id.has_value(), QCoreApplication::translate("GameInstance", "无法确认文件是否仍是操作前的原文件：%1").arg(from));
    const auto old = plan.stamps.constFind(from);
    if (directory && old != plan.stamps.cend() && old->digest == "dir")
        require(old->identity == *id, QCoreApplication::translate("GameInstance", "原目录在操作过程中被更换。"));
    const Move step{from, to, directory, *id};
    record(step);
    relocate(plan, from, to, directory, *id);
    steps.append(step);
}

void Transaction::createDirectory(const QString &path) {
    checkpoint(plan.cancel);
    verifyParents(plan, path);
    const auto expected = plan.stamps.value(path);
    if (occupied(QFileInfo(path))) {
        require(expected.digest == "dir" && directoryId(QDir(path)) == expected.identity,
                QCoreApplication::translate("GameInstance", "目录已被外部替换或占用：%1").arg(path));
        return;
    }
    require(expected.digest == "absent-dir", QCoreApplication::translate("GameInstance", "原目录已消失：%1").arg(path));
    Move step{{}, path, true, {}};
    record(step);
    require(QDir().mkdir(path), QCoreApplication::translate("GameInstance", "无法创建目录：%1").arg(path));
    step.identity = directoryId(QDir(path));
    plan.stamps.insert(path, {step.identity, "dir"});
    steps.append(step);
}

void Transaction::retire(const QString &path) {
    const auto old = stage.filePath("previous-" + QString::number(steps.size()));
    plan.checkFile(path);
    move(path, old, false);
    scratch.insert(old, {steps.last().identity, plan.stamps.value(path).digest});
}

void Transaction::replace(const QString &path, const QByteArray &bytes) {
    checkpoint(plan.cancel);
    verifyParents(plan, path);
    if (plan.stamps.contains(path))
        plan.checkFile(path);
    else
        require(!occupied(QFileInfo(path)), QCoreApplication::translate("GameInstance", "新配置路径已被占用：%1").arg(path));
    const auto incoming = stage.filePath("next-" + QString::number(steps.size()));
    verifyParents(plan, incoming);
    const QFileInfo info(path);
    require(!info.exists() || info.isWritable(), QCoreApplication::translate("GameInstance", "配置为只读，未覆盖：%1").arg(path));
    QFile file(incoming);
    require(file.open(QIODevice::WriteOnly | QIODevice::NewOnly), QCoreApplication::translate("GameInstance", "无法将新配置写入临时文件：%1").arg(path));
    const auto id = identify(incoming, false);
    require(id.has_value(), QCoreApplication::translate("GameInstance", "无法核对暂存文件。"));
    scratch.insert(incoming, {*id, {}});
    const auto mode = info.exists() ? info.permissions() : QFile::Permissions(QFile::ReadOwner | QFile::WriteOwner);
    require(file.setPermissions(mode) && file.write(bytes) == bytes.size() && file.flush(),
            QCoreApplication::translate("GameInstance", "无法写入新配置的临时文件，请检查磁盘空间和写入权限：%1").arg(path));
    file.close();
    scratch[incoming].digest = hash(bytes);
    if (info.exists()) retire(path);
    move(incoming, path, false);
}

bool Transaction::clean() {
    if (!run([&] { verifyParents(plan, stage.filePath("journal.jsonl")); })) return false;
    bool ok = true;
    for (auto it = scratch.cbegin(); it != scratch.cend(); ++it) {
        if (!occupied(QFileInfo(it.key()))) continue;
        const auto intact = run([&] {
            return identify(it.key(), false) == it->identity &&
                   (it->digest.isEmpty() || hash(readSmall(it.key(), life::maxManifest)) == it->digest);
        });
        if (!intact.value_or(false) || !QFile::remove(it.key())) ok = false;
    }
    const auto empty = stage.filePath("empty-entry");
    if (occupied(QFileInfo(empty)) &&
        (!directoryIdentity(QFileInfo(empty).filesystemFilePath()) || !QDir().rmdir(empty))) ok = false;
    if (!ok || QDir(stage.path()).entryList(allEntries) != QStringList{"journal.jsonl"}) return false;
    return QFile::remove(stage.filePath("journal.jsonl")) && QDir().rmdir(stage.path());
}

void Transaction::commit() {
    verifyParents(plan, stage.filePath("journal.jsonl"));
    journal(stage, {{"committed", true}});
}

QString Transaction::finish() {
    if (plan.change.operation == Operation::Delete) {
        const auto result = run([&] { plan.removeFiles(); });
        if (!result)
            return result.error() + QCoreApplication::translate("GameInstance", "\n实例已移除，部分文件未能删除，请检查：%1").arg(stage.path());
    }
    return clean() ? QString{} : QCoreApplication::translate("GameInstance", "操作已完成，但仍有临时文件未清理，请检查：%1").arg(stage.path());
}

void Transaction::rollback(const QString &message) {
    QStringList errors;
    for (auto it = steps.crbegin(); it != steps.crend(); ++it) {
        const auto result = run([&] {
            if (it->from.isEmpty()) {
                verifyParents(plan, it->to);
                require(identify(it->to, true) == it->identity && QDir().rmdir(it->to),
                        QCoreApplication::translate("GameInstance", "新目录已被占用：%1").arg(it->to));
            } else {
                // 保存后的配置还可能被不遵守锁的外部程序原地编辑。不能把这些新内容当临时文件清理。
                const auto pending = scratch.constFind(it->from);
                if (pending != scratch.cend())
                    require(hash(readSmall(it->to, life::maxManifest)) == pending->digest,
                            QCoreApplication::translate("GameInstance", "已保存的文件又被更改：%1").arg(it->to));
                relocate(plan, it->to, it->from, it->directory, it->identity);
            }
        });
        if (!result) errors.append(result.error());
    }
    if (!errors.isEmpty() || !clean())
        throw Failure{message + QCoreApplication::translate("GameInstance", "\n未能完全还原或清理文件。请保留原文件和以下目录中的操作日志：%1").arg(stage.path()) +
                      '\n' + errors.join('\n')};
    throw Failure{message};
}

void Plan::publish() {
    checkDirectories();
    checkpoint(cancel);
    Transaction tx(*this);
    try {
        const auto tree = root.filePath("zml/instanceNodes.json");
        const auto selection = root.filePath("zml/instanceSelection.json");
        const bool deleting = change.operation == Operation::Delete;
        if (!deleting) tx.createDirectory(game.filePath("zml"));
        auto moving = cloudLock(game);
        std::vector<std::unique_ptr<QLockFile>> readers;
        for (const auto &path : std::as_const(affected))
            if (path != game.path() && path != destination.path()) readers.push_back(cloudLock(QDir(path)));
        if (deleting) {
            destination = QDir(tx.stagePath("game"));
            nextHistory = QDir(tx.stagePath("history"));
        } else if (change.operation == Operation::Trash) {
            tx.createDirectory(root.filePath(trashPath));
            require(!occupied(QFileInfo(trash.path())), QCoreApplication::translate("GameInstance", "回收站目录已被占用。"));
            tx.createDirectory(trash.path());
            tx.replace(trash.filePath(entryFile), encode(encodeEntry(entry)));
        } else {
            tx.createDirectory(QFileInfo(destination.path()).absolutePath());
            if (change.hadHistory) tx.createDirectory(root.filePath("zml/snapshots"));
        }

        // 先只写有身份凭据的原路径，最后才移动实例目录并提交树和选择。
        for (const auto &patch : std::as_const(patches)) {
            if (patch.path == tree || patch.path == selection) continue;
            tx.createDirectory(QFileInfo(patch.path).absolutePath());
            tx.replace(patch.path, patch.after);
        }
        for (const auto &revision : std::as_const(revisions)) {
            checkpoint(cancel);
            const auto path = QDir(revision.directory).filePath(life::manifestName);
            const auto bytes = migratedManifest(revision, readSmall(path, life::maxManifest), change);
            tx.replace(path, bytes);
            if (revision.local) tx.move(revision.directory, revision.next);
        }
        for (const auto &suffix : std::as_const(moveSuffixes)) {
            const auto from = game.filePath(change.name + suffix);
            if (suffix.startsWith(".jar")) {
                const QFileInfo info(from);
                const auto stamp = stamps.value(from);
                const auto signature = QByteArray::number(info.size()) + '/' +
                                       QByteArray::number(info.lastModified().toMSecsSinceEpoch());
                require(identify(from, false) == stamp.identity && signature == stamp.digest,
                        QCoreApplication::translate("GameInstance", "客户端 JAR 已变化，请重新预览。"));
            } else {
                const auto patch = std::ranges::find(std::as_const(patches), from, &FileChange::path);
                if (patch == patches.cend()) checkFile(from);
                else require(readSmall(from, jsonLimit) == patch->after,
                             QCoreApplication::translate("GameInstance", "版本配置在改名期间发生变化。"));
            }
            tx.move(from, game.filePath(change.newName + suffix), false);
        }
        for (const auto &path : std::as_const(affected))
            if (path != destination.path()) checkWorlds(QDir(path));
        if (change.hadHistory) tx.move(history.path(), nextHistory.path());
        // QLockFile 以文件路径释放，不能把它随目录搬走。根锁和两端生命周期锁始终持有。
        moving.reset();
        tx.move(game.path(), destination.path());
        moving = cloudLock(destination);
#ifdef ZML_INSTANCE_OPERATIONS_TESTS
        if (beforeTreeCommit) beforeTreeCommit();
#endif
        require(directoryId(destination) == change.sourceIdentity && readId(destination) == change.instanceId,
                QCoreApplication::translate("GameInstance", "移动后实例目录或身份已改变。"));
        if (change.hadHistory)
            require(directoryId(nextHistory) == stamps.value(history.path()).identity,
                    QCoreApplication::translate("GameInstance", "移动后历史目录已改变。"));
        for (const auto &path : {tree, selection}) {
            checkFile(path);
            for (const auto &patch : std::as_const(patches))
                if (patch.path == path) tx.replace(path, patch.after);
        }
        if (change.operation == Operation::Restore) {
            tx.retire(trash.filePath(entryFile));
            require(trash.isEmpty(allEntries), QCoreApplication::translate("GameInstance", "回收站内出现额外文件，已停止恢复。"));
            tx.move(trash.path(), tx.stagePath("empty-entry"));
        }
        if (deleting) {
            checkWorlds(destination);
            relocateRemovals();
        }
        checkpoint(cancel);
        tx.commit();
    } catch (const Failure &error) {
        tx.rollback(error.message);
    } catch (...) {
        tx.rollback(QCoreApplication::translate("GameInstance", "实例变更异常中断。"));
    }
    // 分组和选择已提交，释放同步锁后才开始逐项删除。中途失败不能还原残缺的实例。
    change.warning = tx.finish();
}
} // namespace zml::instances::detail
