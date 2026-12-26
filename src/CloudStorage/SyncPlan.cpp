#include "Sync_p.hpp"

#include <QCoreApplication>
#include <QFile>
#include <QJsonDocument>

namespace zml::storage::sync {
namespace {
using enum SyncAction;

void useLibrary(Plan &plan, const File &file, SyncProgress &progress) {
    // 索引只供查找。共享资源库内容可能已被外部工具修改，逐块复核再计为可复用。
    const auto library = QDir(plan.target.root.filePath(".modlib"));
    for (const auto &path : plan.target.hashes.find(file.hash).libraryFiles) {
        if (QFileInfo(path).dir().absolutePath() != library.absolutePath()) continue;
        checkFile(path, false);
        QFile input(path);
        if (!input.open(QIODevice::ReadOnly) || input.size() != file.size) continue;
        for (const auto &chunk : file.chunks) {
            checkCancelled(progress);
            const auto offset = input.pos();
            const auto data = input.read(blockSize);
            if (sha256(data) != chunk) break;
            plan.local.blocks.insert(chunk, {path, offset, data.size()});
        }
    }
}

void estimate(Plan &plan, const Inventory &inventory, SyncProgress &progress) {
    QSet<QString> up, down;
    for (const auto &item : std::as_const(plan.items)) {
        const bool upload = item.action == Upload;
        const auto &groups = upload ? plan.local.groups : plan.remote;
        const auto group = groups.constFind(item.group);
        for (const auto &file : group->files) {
            if (!upload && (item.group == "mods" || file.sharedDataPack)) useLibrary(plan, file, progress);
            auto remaining = file.size;
            for (const auto &chunk : file.chunks) {
                checkCancelled(progress);
                const auto size = qMin(blockSize, remaining);
                remaining -= size;
                if (upload) {
                    if (up.contains(chunk) || inventory.keys.contains("b-" + chunk))
                        ++plan.estimate.reusedBlocks;
                    else plan.estimate.uploadBytes += size;
                    up.insert(chunk);
                } else {
                    const auto path = partPath(plan, chunk);
                    checkFile(path, false);
                    if (down.contains(chunk) || plan.local.blocks.contains(chunk) ||
                        (QFileInfo(path).size() == size && sha256(readFile(path, size)) == chunk))
                        ++plan.estimate.reusedBlocks;
                    else plan.estimate.downloadBytes += size;
                    down.insert(chunk);
                }
            }
        }
    }
}

void describe(Plan &plan, const QString &key) {
    if (!selected(plan.binding, key)) return;
    const auto &local = plan.local.groups;
    const auto &remote = plan.remote;
    const auto here = local.contains(key) ? local.value(key).hash() : QString{};
    const auto there = remote.contains(key) ? remote.value(key).hash() : QString{};
    const auto previous = plan.base.value(key);
    if (!plan.historyCopy && here == there) {
        plan.recordBase |= here != previous;
        return;
    }
    // 已接收的清单不会自动更改实例。当前选择未动时，下一份云端清单仍作为单侧更新接收。
    const bool pendingVersion = key == "instance" && !previous.isEmpty() && plan.base.value("active") == here;
    if (pendingVersion && !plan.historyCopy && plan.options.direction == SyncDirection::Both && previous == there) {
        const auto path = plan.cache.filePath("received-" + there + ".json");
        checkFile(path, false);
        if (QFileInfo::exists(path) && sha256(readFile(path, maxManifest)) == there) return;
    }
    const bool unchangedHere = here == previous || pendingVersion;
    const bool conflict = !plan.historyCopy && !unchangedHere && there != previous;
    SyncAction action;
    if (plan.historyCopy) {
        if (there.isEmpty()) return;
        action = PreserveBoth;
    } else if (plan.options.direction == SyncDirection::Upload) {
        if (here.isEmpty()) return;
        action = Upload;
    } else if (plan.options.direction == SyncDirection::Download) {
        if (there.isEmpty()) return;
        action = Download;
    } else if (there.isEmpty()) {
        if (!previous.isEmpty())
            fail(QCoreApplication::translate("CloudStorage", "云端缺少上次同步的内容。请检查挂载或选择仅上传后重新预览。"));
        action = Upload;
    } else if (here.isEmpty()) {
        // 不把用户删除过的存档或整套模组自动放回游戏目录。
        action = previous.isEmpty() ? Download : PreserveBoth;
    } else if (conflict) {
        action = PreserveBoth;
    } else {
        action = unchangedHere ? Download : Upload;
    }
    plan.upload |= action == Upload;
    plan.trustMods |= key == "mods" && action == Download;
    const auto &old = local.value(key).files;
    const auto &incoming = remote.value(key).files;
    SyncItem item{key, action, old.size(), incoming.size(), {},
                  conflict || (!plan.historyCopy && action == PreserveBoth)};
    if (key.startsWith("saves/")) {
        const auto disabled = "zml/disabled-resources/" + key + "/level.dat";
        item.localDisabled = old.contains(disabled);
        item.remoteDisabled = incoming.contains(disabled);
    }
    auto names = old.keys() + incoming.keys();
    names.removeDuplicates();
    names.sort();
    for (const auto &name : std::as_const(names)) {
        const auto left = old.value(name).hash;
        const auto right = incoming.value(name).hash;
        const bool sharing = old.value(name).sharedDataPack != incoming.value(name).sharedDataPack;
        if (left != right || sharing || action == PreserveBoth)
            item.differences.append({name, left, right, sharing});
    }
    plan.items.append(std::move(item));
}
} // namespace

bool selected(const SyncBinding &binding, const QString &key) {
    return key == "instance" ? binding.manifest : key == "mods" ? binding.mods : binding.worlds;
}

QString revisionName(const QString &id, const QStringList &parents) {
    return "r-" + id + (parents.isEmpty() ? QString{} : "-" + parents.join('-')) + ".json";
}

QString partPath(const Plan &plan, const QString &hash) {
    return plan.cache.filePath("parts/" + hash);
}

History history(Store &store) {
    History result;
    result.inventory = store.list();
    QMap<QString, qsizetype> children;
    for (const auto &key : std::as_const(result.inventory.keys)) {
        if (!key.startsWith("r-")) continue;
        auto path = key.mid(2, key.size() - 7).split('-');
        const auto id = path.takeFirst();
        if (result.parents.contains(id) || path.contains(id) || path.removeDuplicates())
            fail(QCoreApplication::translate("CloudStorage", "云端存在重复或无效的同步版本。"));
        for (const auto &parent : std::as_const(path)) ++children[parent];
        result.parents.insert(id, path);
    }
    for (const auto &id : children.keys())
        if (!result.parents.contains(id))
            fail(QCoreApplication::translate("CloudStorage", "云端历史版本不完整，可能尚未同步完毕。"));
    for (const auto &id : result.parents.keys())
        if (!children.contains(id)) result.heads.append(id);
    // 逐层消去每个版本的子节点，检查并发分支和无关分支，避免递归深度取决于网盘内容。
    auto queue = result.heads;
    for (qsizetype i = 0; i < queue.size(); ++i) {
        const auto &ids = *result.parents.constFind(queue.at(i));
        for (const auto &parent : ids)
            if (--children[parent] == 0) queue.append(parent);
    }
    if (queue.size() != result.parents.size()) fail(QCoreApplication::translate("CloudStorage", "同步历史中存在循环。"));
    result.newestFirst = std::move(queue);
    return result;
}

Groups fetchRevision(Store &store, const History &remote, const QString &id, const QUuid &channel) {
    if (id.isEmpty()) return {};
    if (!remote.parents.contains(id)) fail(QCoreApplication::translate("CloudStorage", "所选的云端版本不存在，请重新预览。"));
    const auto parents = remote.parents.value(id);
    const auto bytes = store.read(revisionName(id, parents), maxManifest);
    if (sha256(bytes) != id) fail(QCoreApplication::translate("CloudStorage", "云端版本清单校验失败。"));
    const auto result = parse(bytes, parents, channel);
    for (const auto &group : result)
        for (const auto &file : group.files)
            for (const auto &chunk : file.chunks)
                if (!remote.inventory.keys.contains("b-" + chunk))
                    fail(QCoreApplication::translate("CloudStorage", "云端缺少清单引用的内容块，请检查存储目录或等待网盘同步。"));
    return result;
}

Base readBase(const Plan &plan) {
    const auto path = plan.cache.filePath("base.json");
    checkFile(path, false);
    if (!QFileInfo::exists(path)) return {};
    const auto doc = QJsonDocument::fromJson(readFile(path, maxManifest));
    if (!doc.isObject()) fail(QCoreApplication::translate("CloudStorage", "本机同步记录已损坏。"));
    Base result;
    const auto json = doc.object();
    for (auto it = json.constBegin(); it != json.constEnd(); ++it) {
        if (!digest(it.value().toString())) fail(QCoreApplication::translate("CloudStorage", "本机同步记录中的摘要无效。"));
        result.insert(it.key(), it.value().toString());
    }
    return result;
}

void negotiate(const StorageCapabilities &caps, bool upload, bool createFolder) {
    using enum Capability;
    StorageRequirements requirements{{List, Download}, {QuotaQuery}};
    if (upload) requirements.required.insert(Upload);
    if (createFolder) requirements.required.insert(MakeDirectory);
    const auto plan = caps.negotiate(requirements);
    if (!plan.ready()) {
        if (plan.missing.contains(Download) || plan.missing.contains(List))
            fail(QCoreApplication::translate("CloudStorage", "服务未确认列目录或下载权限，请检查授权及检测结果。"));
        fail(QCoreApplication::translate("CloudStorage", "服务未确认上传或建目录权限。可改为仅下载后重新预览。"));
    }
}

void prepare(Plan &plan, Store &store, const StorageCapabilities &caps, SyncProgress &progress) {
    checkCancelled(progress);
    negotiate(caps, false, false);
    plan.check = caps.checkId;
    plan.cache = QDir(plan.target.game.filePath("zml/cloud-sync/" +
        plan.binding.channel.toString(QUuid::Id128) + "-" + plan.binding.destination));
    plan.base = readBase(plan);
    const auto remote = history(store);
    plan.heads = remote.heads;
    plan.revisions = remote.newestFirst;
    plan.revision = plan.options.revision;
    if (plan.revision.isEmpty() && plan.heads.size() == 1) plan.revision = plan.heads.first();
    if (plan.needsChoice()) return;
    plan.historyCopy = !plan.revision.isEmpty() && (!plan.heads.contains(plan.revision) || plan.heads.size() > 2 ||
        (plan.heads.size() == 2 && plan.options.direction != SyncDirection::Upload));
    if (plan.historyCopy && plan.options.direction == SyncDirection::Upload)
        fail(QCoreApplication::translate("CloudStorage", "此版本只能另存副本。请选择可上传的当前版本，或改为仅下载。"));
    plan.remote = fetchRevision(store, remote, plan.revision, plan.binding.channel);
    plan.local = scan(plan.target, plan.binding, progress);
    auto keys = plan.local.groups.keys() + plan.remote.keys();
    keys.removeDuplicates();
    keys.sort();
    QSet<QString> folded;
    for (const auto &key : std::as_const(keys)) {
        const auto normalized = key.normalized(QString::NormalizationForm_C).toCaseFolded();
        if (folded.contains(normalized)) fail(QCoreApplication::translate("CloudStorage", "两端存档名称仅大小写或编码不同，请先重命名。"));
        folded.insert(normalized);
        describe(plan, key);
    }
    // 用户选择并发版本作为后续同步基础时，以一份新清单记录两个父版本，不删除任何旧版本。
    if (plan.heads.size() == 2 && plan.options.direction == SyncDirection::Upload && !plan.historyCopy)
        plan.upload = true;
    plan.createFolder = plan.upload && !remote.inventory.exists;
    negotiate(caps, plan.upload, plan.createFolder);
    estimate(plan, remote.inventory, progress);
    if (plan.upload) {
        auto next = plan.remote;
        for (const auto &item : std::as_const(plan.items))
            if (item.action == Upload) next.insert(item.group, plan.local.groups.value(item.group));
        const auto bytes = serialize(next, plan.heads, plan.binding.channel);
        // 校验合并后的大小写冲突和总量；尚未上传任何内容。
        (void)parse(bytes, plan.heads, plan.binding.channel);
        if (caps.support(Capability::QuotaQuery) == Support::Verified && caps.availableBytes &&
            *caps.availableBytes < quint64(plan.estimate.uploadBytes + bytes.size()))
            fail(QCoreApplication::translate("CloudStorage", "云端可用空间不足，已停止同步。"));
    }
    checkCancelled(progress);
}
} // namespace zml::storage::sync
