#include "Sync_p.hpp"
#include "ModLibrary/ModMetadata.hpp"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QJsonDocument>
#include <QTemporaryDir>

namespace zml::storage::sync {
namespace {
using enum SyncAction;
[[noreturn]] void stale() {
    fail(QCoreApplication::translate("CloudStorage", "同步预览之后文件、绑定或云端版本已变化。请重新预览。"));
}

void verifyLocal(const Plan &plan, SyncProgress &progress) {
    const auto binding = InstanceSync::binding(plan.target.game);
    if (!binding || !*binding || **binding != plan.binding || readBase(plan) != plan.base) stale();
    const auto current = scan(plan.target, plan.binding, progress);
    if (current.markers != plan.local.markers || current.groups != plan.local.groups) stale();
}

History verifyRemote(const Plan &plan, Store &store) {
    auto remote = history(store);
    if (remote.heads != plan.heads || remote.newestFirst != plan.revisions ||
        fetchRevision(store, remote, plan.revision, plan.binding.channel) != plan.remote) stale();
    return remote;
}

QByteArray localBytes(const LocalBlock &block, const QString &hash) {
    checkFile(block.path);
    QFile file(block.path);
    if (!file.open(QIODevice::ReadOnly) || !file.seek(block.offset)) stale();
    auto data = file.read(block.size);
    if (data.size() != block.size || sha256(data) != hash) stale();
    return data;
}

QByteArray checkedBytes(Store &store, const QString &hash, qint64 size) {
    const auto data = store.read("b-" + hash, size);
    if (data.size() != size || sha256(data) != hash)
        fail(QCoreApplication::translate("CloudStorage", "云端内容块校验失败，已停止。请检查存储目录。"));
    return data;
}

struct Transfer {
    const Plan &plan;
    Store &store;
    SyncProgress &progress;
    SyncStats stats;
    QSet<QString> parts;

    QByteArray download(const QString &chunk, qint64 size) {
        if (plan.local.blocks.contains(chunk)) {
            ++stats.reusedBlocks;
            return localBytes(plan.local.blocks.value(chunk), chunk);
        }
        const auto path = partPath(plan, chunk);
        checkFile(path, false);
        parts.insert(path);
        if (QFileInfo(path).size() == size) {
            const auto bytes = readFile(path, size);
            if (sha256(bytes) == chunk) {
                ++stats.reusedBlocks;
                return bytes;
            }
        }
        auto data = checkedBytes(store, chunk, size);
        writeFile(path, data);
        stats.downloadBytes += size;
        progress.bytes += size;
        return data;
    }

    void stageDownload(const QDir &stage, const SyncItem &item) {
        if (item.group == "instance") return;
        const auto &incoming = plan.remote.constFind(item.group)->files;
        const auto &old = plan.local.groups.value(item.group).files;
        for (auto it = incoming.cbegin(); it != incoming.cend(); ++it) {
            const auto relative = it.key();
            if (item.group == "mods" && item.action == Download && old.value(relative) == *it) continue;
            const auto path = stage.filePath(relative);
            makeDirectory(QFileInfo(path).dir());
            QFile output(path);
            if (!output.open(QIODevice::WriteOnly | QIODevice::NewOnly))
                fail(QCoreApplication::translate("CloudStorage", "无法创建暂存文件：%1").arg(relative));
            QCryptographicHash hash(QCryptographicHash::Sha256);
            qint64 remaining = it->size;
            for (const auto &chunk : it->chunks) {
                checkCancelled(progress);
                const auto data = download(chunk, qMin(blockSize, remaining));
                if (output.write(data) != data.size()) fail(QCoreApplication::translate("CloudStorage", "写入暂存文件失败，请检查可用空间。"));
                hash.addData(data);
                remaining -= data.size();
            }
            if (remaining || !output.flush() || output.size() != it->size ||
                QString::fromLatin1(hash.result().toHex()) != it->hash)
                fail(QCoreApplication::translate("CloudStorage", "暂存文件完整性校验失败：%1").arg(relative));
            output.close();
            if (item.group == "mods" && item.action == Download && !readModMetadata(path, true))
                fail(QCoreApplication::translate("CloudStorage", "云端模组不是有效的 JAR：%1").arg(relative));
        }
    }

    Groups uploadBlocks(const Inventory &inventory) {
        auto next = plan.remote;
        QSet<QString> referenced, sent;
        for (const auto &group : plan.remote)
            for (const auto &file : group.files)
                for (const auto &chunk : file.chunks) referenced.insert(chunk);
        for (const auto &item : plan.items) {
            if (item.action != Upload) continue;
            const auto &group = *plan.local.groups.constFind(item.group);
            next.insert(item.group, group);
            for (const auto &file : group.files) {
                for (const auto &chunk : file.chunks) {
                    checkCancelled(progress);
                    const auto block = plan.local.blocks.value(chunk);
                    if (sent.contains(chunk) || referenced.contains(chunk)) {
                        ++stats.reusedBlocks;
                    } else if (inventory.keys.contains("b-" + chunk)) {
                        // 断线后可能只留下部分写入的孤立对象，不能仅凭文件名提交它。
                        (void)checkedBytes(store, chunk, block.size);
                        ++stats.reusedBlocks;
                    } else {
                        store.create("b-" + chunk, localBytes(block, chunk));
                        stats.uploadBytes += block.size;
                        progress.bytes += block.size;
                    }
                    sent.insert(chunk);
                }
            }
        }
        return next;
    }

    void commitRemote(const Groups &next, const Inventory &inventory) {
        for (const auto &group : next)
            for (const auto &file : group.files)
                for (const auto &chunk : file.chunks)
                    if (!inventory.keys.contains("b-" + chunk))
                        fail(QCoreApplication::translate("CloudStorage", "尚未在云端确认全部内容块。请等待网盘同步后重试。"));
        const auto bytes = serialize(next, plan.heads, plan.binding.channel);
        const auto id = sha256(bytes);
        store.create(revisionName(id, plan.heads), bytes);
        const auto updated = history(store);
        if (updated.heads != QStringList{id} ||
            fetchRevision(store, updated, id, plan.binding.channel) != next)
            fail(QCoreApplication::translate("CloudStorage", "云端出现并发版本或尚未完成同步。各版本已保留，请重新预览。"));
    }

    void record(const Groups &next) {
        if (plan.historyCopy) return;
        Base base = plan.base;
        for (auto it = next.cbegin(); it != next.cend(); ++it) {
            const auto key = it.key();
            if (!selected(plan.binding, key)) continue;
            const auto local = plan.local.groups.constFind(key);
            if (local != plan.local.groups.cend() && *local == *it) {
                base.insert(key, it->hash());
                if (key == "instance") base.remove("active");
            }
        }
        for (const auto &item : plan.items) {
            if (item.action != Download) continue;
            base.insert(item.group, next.value(item.group).hash());
            if (item.group == "instance")
                base.insert("active", plan.local.groups.value("instance").hash());
        }
        QJsonObject json;
        for (auto it = base.cbegin(); it != base.cend(); ++it) json.insert(it.key(), it.value());
        writeFile(plan.cache.filePath("base.json"), QJsonDocument(json).toJson(QJsonDocument::Compact));
    }
};
} // namespace

SyncStats execute(const Plan &plan, Store &store, const SyncConsent &consent, SyncProgress &progress) {
    if (plan.needsChoice() || !consent.confirmed || consent.planId != plan.id || (plan.trustMods && !consent.trustMods))
        fail(QCoreApplication::translate("CloudStorage", "请确认当前计划及模组来源。"));
    checkCancelled(progress);
    const auto lock = lockSyncState(plan.target.game);
    verifyLocal(plan, progress);
    auto remote = verifyRemote(plan, store);
    if (!remote.inventory.exists && plan.upload && !plan.createFolder) stale();
    Transfer task{plan, store, progress, {}, {}};
    progress.total = plan.estimate.uploadBytes + plan.estimate.downloadBytes;
    progress.phase = SyncProgress::Transferring;
    makeDirectory(plan.cache);
    QTemporaryDir stage(plan.cache.filePath("stage-XXXXXX"));
    if (!stage.isValid()) fail(QCoreApplication::translate("CloudStorage", "无法创建同步暂存目录。"));
    const QDir staging(stage.path());
    for (const auto &item : plan.items) {
        checkCancelled(progress);
        if (item.action != SyncAction::Upload) task.stageDownload(staging, item);
    }
    if (plan.createFolder && !remote.inventory.exists) store.createFolder();
    const auto next = task.uploadBlocks(remote.inventory);
    // 先确认双方仍与用户看到的预览相符。正式发布期间不在两个本地重命名之间响应取消。
    const auto now = verifyRemote(plan, store);
    verifyLocal(plan, progress);
    checkCancelled(progress);
    if (plan.upload) {
        task.commitRemote(next, now.inventory);
        // 等待服务端确认新版本期间，其他程序可能又改动了本机存档。
        verifyLocal(plan, progress);
    }
    checkCancelled(progress);
    progress.phase = SyncProgress::Publishing;
    publish(plan, staging, task.stats, [&] { task.record(next); });
    // 只清理本次实际消费过、已经校验且成功提交的中转块。
    for (const auto &path : std::as_const(task.parts)) QFile::remove(path);
    return task.stats;
}
} // namespace zml::storage::sync
