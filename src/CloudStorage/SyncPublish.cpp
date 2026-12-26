#include "Sync_p.hpp"
#include "File/HardLink.hpp"
#include "ModLibrary/ModLibrary.hpp"

#include <QCoreApplication>
#include <QFileInfo>
#include <QJsonDocument>
#ifdef Q_OS_WIN
#include <windows.h>
#else
#include <cstdio>
#include <fcntl.h>
#endif

namespace zml::storage::sync {
namespace {
void move(const QString &from, const QString &to, bool directory) {
    makeDirectory(QFileInfo(to).dir());
    if (directory) {
        checkDirectory(QDir(from), true);
        checkDirectory(QDir(to));
        // 将“不替换”交给文件系统原子执行，不能先判断为空再覆盖后来出现的目录。
        const auto source = QFileInfo(from).filesystemFilePath();
        const auto destination = QFileInfo(to).filesystemFilePath();
#ifdef Q_OS_WIN
        if (::MoveFileExW(source.c_str(), destination.c_str(), 0)) return;
#else
        if (::renameat2(AT_FDCWD, source.c_str(), AT_FDCWD, destination.c_str(), RENAME_NOREPLACE) == 0) return;
#endif
    } else {
        checkFile(from);
        checkFile(to, false);
        if (moveFileNoReplace(QFileInfo(from).filesystemFilePath(), QFileInfo(to).filesystemFilePath())) return;
    }
    fail(QCoreApplication::translate("CloudStorage", "无法移动同步文件，目标可能已存在：%1").arg(to));
}

struct Entry {
    QString relative;
    bool directory;
};

class Publisher {
public:
    Publisher(const Plan &plan, const QDir &stage, SyncStats &stats)
        : plan(plan), stage(stage), stats(stats), game(plan.target.game),
          backup(plan.cache.filePath("preserved/" + plan.id.toString(QUuid::Id128))) {}

    void apply(const SyncItem &item) {
        if (item.action == SyncAction::Upload) return;
        const auto &incoming = *plan.remote.constFind(item.group);
        if (item.action == SyncAction::PreserveBoth) {
            // 冲突副本与运行目录隔离，尤其不能把未信任的 JAR 放进 mods。
            stats.preservedDirectory = backup.path();
            if (item.group == "instance") {
                makeDirectory(QDir(backup.filePath("cloud")));
                stats.receivedManifest = backup.filePath("cloud/instance.json");
                publishNew(stats.receivedManifest, QJsonDocument(incoming.version).toJson(QJsonDocument::Compact));
            } else if (item.group == "mods") {
                for (const auto &path : incoming.files.keys()) move(stage.filePath(path), backup.filePath("cloud/" + path), false);
            } else {
                const auto relative = incoming.worldPath(item.group);
                move(stage.filePath(relative), backup.filePath("cloud/" + relative), true);
            }
        } else if (item.group == "instance") {
            // 只接收可移植清单。不得把云端内容直接写入当前版本 JSON、实例配置或启动参数。
            const auto path = plan.cache.filePath("received-" + incoming.hash() + ".json");
            checkFile(path, false);
            const auto bytes = QJsonDocument(incoming.version).toJson(QJsonDocument::Compact);
            if (!QFileInfo::exists(path)) publishNew(path, bytes);
            else if (readFile(path, maxManifest) != bytes) fail(QCoreApplication::translate("CloudStorage", "本机已有同名但内容不同的清单。"));
            stats.receivedManifest = path;
        } else if (item.group == "mods") {
            publishMods(incoming);
        } else {
            const auto current = plan.local.groups.constFind(item.group);
            const auto destination = incoming.worldPath(item.group);
            linkDataPacks(incoming);
            if (current != plan.local.groups.cend()) {
                for (const auto &file : current->files) packsTouched |= file.sharedDataPack;
                preserve(current->worldPath(item.group), true);
            }
            move(stage.filePath(destination), game.filePath(destination), true);
            installed.append({destination, true});
        }
    }

    bool rollback() {
        bool ok = true;
        // 不删任何新旧内容。回滚操作也禁止替换任何在途出现的文件。
        for (auto it = installed.crbegin(); it != installed.crend(); ++it) {
            try { move(game.filePath(it->relative), backup.filePath("failed/" + it->relative), it->directory); }
            catch (const Error &) { ok = false; }
        }
        for (auto it = previous.crbegin(); it != previous.crend(); ++it) {
            try { move(backup.filePath("local/" + it->relative), game.filePath(it->relative), it->directory); }
            catch (const Error &) { ok = false; }
        }
        return ok;
    }

    QString refreshMods() const {
        if (!modsTouched && !packsTouched) return {};
        auto hashes = plan.target.hashes;
        hashes.rebuild();
        if (!modsTouched) return {};
        auto mods = plan.target.mods;
        if (mods.isFor(game)) mods.rebuild();
        else mods.initialize(game);
        return mods.error();
    }

    const Plan &plan;
    QDir stage;
    SyncStats &stats;
    QDir game, backup;

private:
    QList<Entry> previous, installed;
    bool modsTouched = false, packsTouched = false;

    void preserve(const QString &relative, bool directory) {
        move(game.filePath(relative), backup.filePath("local/" + relative), directory);
        previous.append({relative, directory});
        stats.preservedDirectory = backup.path();
    }

    void linkDataPacks(const Group &incoming) {
        const ModLibrary library(plan.target.root, plan.target.hashes);
        for (auto it = incoming.files.cbegin(); it != incoming.files.cend(); ++it) {
            if (!it->sharedDataPack) continue;
            // 仅给清单中已明确标记的共享数据包恢复库链接，世界的可变数据始终独立。
            packsTouched = true;
            const QFileInfo target(stage.filePath(it.key()));
            const auto input = stage.filePath("payload/" + it.key());
            move(target.absoluteFilePath(), input, false);
            const ModRef ref{"local", {}, it->hash};
            const ModFile file{target.fileName(), it->size, {{"sha256", it->hash}}, {}};
            auto result = library.install(ref, file, target.dir(), {}, true);
            if (result && result->status == ModLibrary::Status::NeedsDownload)
                result = library.install(ref, file, target.dir(), input);
            if (!result) fail(result.error());
            if (result->status != ModLibrary::Status::Linked)
                fail(QCoreApplication::translate("CloudStorage", "无法恢复数据包共享链接：%1").arg(it.key()));
        }
    }

    void publishMods(const Group &incoming) {
        const auto old = plan.local.groups.value("mods");
        const ModLibrary library(plan.target.root, plan.target.hashes);
        modsTouched = true;
        for (auto it = old.files.cbegin(); it != old.files.cend(); ++it)
            if (incoming.files.value(it.key()) != *it) preserve(it.key(), false);
        for (auto it = incoming.files.cbegin(); it != incoming.files.cend(); ++it) {
            if (old.files.value(it.key()) == *it) continue;
            const QFileInfo target(game.filePath(it.key()));
            checkFile(target.absoluteFilePath(), false);
            if (target.exists()) fail(QCoreApplication::translate("CloudStorage", "目标模组已存在，请重新预览。"));
            // 按内容生成来源键，不把账号、服务地址、临时 URL 或令牌写入共享资源库。
            const ModRef ref{"sync", {}, it->hash};
            const ModFile file{target.fileName(), it->size, {{"sha256", it->hash}},
                               {QUrl("zml-sync://sha256/" + it->hash)}};
            auto result = library.install(ref, file, target.dir(), {}, true);
            if (result && result->status == ModLibrary::Status::NeedsDownload)
                result = library.install(ref, file, target.dir(), stage.filePath(it.key()));
            if (!result) fail(result.error());
            if (result->status != ModLibrary::Status::Linked)
                fail(QCoreApplication::translate("CloudStorage", "相同模组已存在或目标被占用：%1").arg(it.key()));
            installed.append({it.key(), false});
        }
    }
};
} // namespace

void publish(const Plan &plan, const QDir &stage, SyncStats &stats, const std::function<void()> &record) {
    Publisher publisher(plan, stage, stats);
    try {
        for (const auto &item : plan.items) publisher.apply(item);
        if (const auto error = publisher.refreshMods(); !error.isEmpty()) fail(error);
        record();
    } catch (const Error &error) {
        const auto rolledBack = publisher.rollback();
        const auto indexError = publisher.refreshMods();
        if (!rolledBack || !indexError.isEmpty())
            fail(error.message + QCoreApplication::translate("CloudStorage", "\n请检查实例和保留目录：%1\n%2").arg(publisher.backup.path(), indexError));
        fail(error.message + (plan.upload ?
             QCoreApplication::translate("CloudStorage", "\n云端版本已发布，本机运行目录未更新。请重新预览。") :
             QCoreApplication::translate("CloudStorage", "\n本机运行目录未更新。请重新预览。")));
    }
}
} // namespace zml::storage::sync
