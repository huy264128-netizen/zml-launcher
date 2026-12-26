#include "CloudStorage/StorageManager.hpp"
#include "Sync_p.hpp"

#include <QCoreApplication>
#include <QFile>
#include <QFutureWatcher>
#include <QJsonArray>
#include <QJsonDocument>
#include <QThread>
#include <QtConcurrentRun>
#include <algorithm>

namespace zml::storage {
namespace sync {
struct S3Access {
    QUuid check;
    SyncBinding binding;
    bool write = false;
};
} // namespace sync
QString InstanceSync::destinationId(const StorageAccount &account) {
    const QJsonArray scope{account.uuid.toString(), account.credentialScope(), account.rootDirectory};
    return sync::sha256(QJsonDocument(scope).toJson(QJsonDocument::Compact));
}

namespace {
using namespace sync;

void validateBinding(const SyncBinding &binding) {
    if (binding.accountId.isNull() || binding.channel.isNull() || !digest(binding.destination) ||
        (!binding.worlds && !binding.mods && !binding.manifest))
        fail(QCoreApplication::translate("CloudStorage", "请确认存储账号、同步编号并至少选择一项同步内容。"));
}

QString bindingPath(const QDir &game) {
    if (!game.isAbsolute()) fail(QCoreApplication::translate("CloudStorage", "实例路径必须是绝对路径。"));
    checkDirectory(game, true);
    const auto path = game.filePath("zml/cloud-sync.json");
    checkFile(path, false);
    return path;
}

SyncBinding requireBinding(const QDir &game) {
    const auto binding = InstanceSync::binding(game);
    if (!binding) fail(binding.error());
    if (!*binding) fail(QCoreApplication::translate("CloudStorage", "请先绑定同步账号和编号。"));
    return **binding;
}

InstanceModLock::Ptr reserve(const QDir &game) {
    auto lock = InstanceModLock::acquire(game);
    if (!lock) fail(lock.error());
    return *lock;
}

void validateTarget(const SyncTarget &target, const Session &session) {
    if (session.provider != Provider::Local) return;
    const QDir local(session.root);
    checkDirectory(local, true);
    const auto root = target.root.canonicalPath();
    const auto folder = local.canonicalPath();
    if (root.isEmpty() || folder.isEmpty()) fail(QCoreApplication::translate("CloudStorage", "游戏根目录或同步目录不可用。"));
    const auto contains = [](const QDir &a, const QString &b) {
        const auto path = a.relativeFilePath(b);
        return !QDir::isAbsolutePath(path) && path != ".." && !path.startsWith("../");
    };
    if (contains(QDir(root), folder) || contains(QDir(folder), root))
        fail(QCoreApplication::translate("CloudStorage", "同步目录和游戏根目录不能相同或相互包含。"));
}

void confirmAccess(Session &session, const SyncBinding &binding, const S3SyncAccess &access) {
    if (session.provider != Provider::S3) return;
    auto &caps = session.capabilities;
    if (!access || access->binding != binding || access->check != caps.checkId)
        fail(QCoreApplication::translate("CloudStorage", "请先验证当前同步位置的 S3 对象权限。"));
    if (caps.support(Capability::Download) != Support::Unsupported)
        caps.features[Capability::Download] = Support::Verified;
    if (access->write && caps.support(Capability::Upload) != Support::Unsupported)
        caps.features[Capability::Upload] = Support::Verified;
    negotiate(caps, false, false);
}

template<class T>
QFuture<InstanceSync::Result<T>> rejected(const QString &message) {
    return QtFuture::makeReadyValueFuture(InstanceSync::Result<T>(std::unexpected(message)));
}

template<class T, class Work>
QFuture<InstanceSync::Result<T>> run(StorageManager &manager, InstanceSync::Progress progress, Work work) {
    using Result = InstanceSync::Result<T>;
    if (!progress) return rejected<T>(QCoreApplication::translate("CloudStorage", "同步控制对象无效。"));
    auto *watcher = new QFutureWatcher<Result>(&manager);
    const auto cancel = [progress] { progress->cancelled = true; };
    QObject::connect(&manager, &StorageManager::stateChanged, watcher, cancel);
    QObject::connect(&manager, &StorageManager::capabilitiesChanged, watcher, cancel);
    QObject::connect(&manager, &QObject::destroyed, watcher, cancel);
    QObject::connect(watcher, &QFutureWatcherBase::finished, watcher, &QObject::deleteLater);
    auto future = QtConcurrent::run([work = std::move(work), progress]() mutable -> Result {
        try {
            return work(*progress);
        } catch (const Error &error) {
            return std::unexpected(error.message);
        } catch (const std::exception &) {
            return std::unexpected(QCoreApplication::translate("CloudStorage", "处理同步文件时出现异常，已停止。请重新预览。"));
        }
    });
    watcher->setFuture(future);
    return future;
}
} // namespace

QUuid SyncPlan::id() const { return data ? data->id : QUuid{}; }
QList<SyncItem> SyncPlan::items() const { return data ? data->items : QList<SyncItem>{}; }
SyncStats SyncPlan::estimate() const { return data ? data->estimate : SyncStats{}; }
bool SyncPlan::needsModTrust() const { return data && data->trustMods; }
QStringList SyncPlan::heads() const { return data ? data->heads : QStringList{}; }
QStringList SyncPlan::revisions() const { return data ? data->revisions : QStringList{}; }
QString SyncPlan::revision() const { return data ? data->revision : QString{}; }
bool SyncPlan::needsRevisionChoice() const { return data && data->needsChoice(); }
bool SyncPlan::canApply() const {
    return data && !data->needsChoice() && (data->recordBase || data->upload || !data->items.isEmpty());
}
bool SyncPlan::mergesBranches() const { return data && data->heads.size() == 2 && data->upload; }
QJsonObject SyncPlan::localVersion() const { return data ? data->local.groups.value("instance").version : QJsonObject{}; }
QJsonObject SyncPlan::remoteVersion() const { return data ? data->remote.value("instance").version : QJsonObject{}; }

InstanceSync::Result<std::optional<SyncBinding>> InstanceSync::binding(const QDir &game) {
    try {
        const auto path = bindingPath(game);
        if (!QFileInfo::exists(path)) return std::optional<SyncBinding>{};
        const auto json = QJsonDocument::fromJson(readFile(path, 4096)).object();
        if (json.value("format").toInteger() != 1 || !json.value("worlds").isBool() ||
            !json.value("mods").isBool() || !json.value("manifest").isBool())
            fail(QCoreApplication::translate("CloudStorage", "实例同步绑定损坏或版本不兼容。"));
        SyncBinding result{QUuid(json.value("account").toString()), QUuid(json.value("channel").toString()),
                           json.value("worlds").toBool(), json.value("mods").toBool(),
                           json.value("manifest").toBool(), json.value("destination").toString()};
        validateBinding(result);
        return result;
    } catch (const Error &error) { return std::unexpected(error.message); }
}

InstanceSync::Result<void> InstanceSync::bind(const QDir &game, const StorageAccount &metadata, SyncBinding binding) {
    try {
        const auto lock = reserve(game);
        if (auto valid = metadata.validate(false); !valid) fail(valid.error());
        if (binding.accountId != metadata.uuid) fail(QCoreApplication::translate("CloudStorage", "绑定的账号标识不匹配。"));
        binding.destination = destinationId(metadata);
        validateBinding(binding);
        const QJsonObject json{{"format", 1}, {"account", binding.accountId.toString(QUuid::WithoutBraces)},
            {"channel", binding.channel.toString(QUuid::WithoutBraces)}, {"worlds", binding.worlds},
            {"mods", binding.mods}, {"manifest", binding.manifest}, {"destination", binding.destination}};
        const auto path = bindingPath(game);
        const auto state = lockSyncState(game);
        writeFile(path, QJsonDocument(json).toJson());
        return {};
    } catch (const Error &error) { return std::unexpected(error.message); }
}

InstanceSync::Result<void> InstanceSync::unbind(const QDir &game) {
    try {
        const auto lock = reserve(game);
        const auto path = bindingPath(game);
        if (!QFileInfo::exists(path)) return {};
        const auto state = lockSyncState(game);
        if (!QFile::remove(path)) fail(QCoreApplication::translate("CloudStorage", "无法解除本机同步绑定。"));
        return {};
    } catch (const Error &error) { return std::unexpected(error.message); }
}

sync::Session InstanceSync::session(StorageManager &manager, const SyncBinding &binding) {
    if (manager.thread() != QThread::currentThread() || manager.state() != StorageManager::State::Ready)
        fail(QCoreApplication::translate("CloudStorage", "存储账号尚未就绪。"));
    const auto &accounts = std::as_const(manager.stored);
    const auto account = std::ranges::find(accounts, binding.accountId, &StorageAccount::uuid);
    if (account == accounts.end()) fail(QCoreApplication::translate("CloudStorage", "绑定的账号已移除，请重新绑定。"));
    if (destinationId(*account) != binding.destination)
        fail(QCoreApplication::translate("CloudStorage", "存储账号的身份或路径已变更，请确认目标后重新绑定。"));
    if (const auto valid = account->validate(); !valid) fail(valid.error());
    const auto report = manager.capabilities(account->uuid);
    if (!report) fail(QCoreApplication::translate("CloudStorage", "检测结果已失效，请重新预览。"));
    Session result{*report, account->provider, account->rootDirectory, QUrl(account->endpoint, QUrl::StrictMode), {}, {}};
    if (account->provider == Provider::S3) {
        if (report->support(Capability::List) != Support::Verified)
            fail(QCoreApplication::translate("CloudStorage", "S3 列桶权限未验证。"));
        result.s3 = *account;
        return result;
    }
    negotiate(*report, false, false);
    if (account->provider == Provider::WebDav) {
        result.authorization = "Basic " + (account->username + ":" + account->password).toUtf8().toBase64();
    } else if (account->usesOAuth()) {
        const auto token = manager.syncTokens.value(account->uuid);
        if (token.isEmpty() || token.contains('\r') || token.contains('\n'))
            fail(QCoreApplication::translate("CloudStorage", "同步授权已过期，请重新预览。"));
        result.authorization = "Bearer " + token;
    }
    return result;
}

QFuture<InstanceSync::Result<S3SyncAccess>> InstanceSync::verifyS3(StorageManager &manager, const QDir &game,
        SyncBinding binding, S3Verification mode, Progress progress) {
    try {
        if (binding != requireBinding(game)) fail(QCoreApplication::translate("CloudStorage", "绑定已变化，请重新核对同步目标。"));
        auto connection = session(manager, binding);
        const bool write = mode == S3Verification::CreateTestObject;
        const auto &caps = connection.capabilities;
        if (!connection.s3 || caps.support(Capability::Download) == Support::Unsupported ||
            (write && caps.support(Capability::Upload) == Support::Unsupported))
            fail(QCoreApplication::translate("CloudStorage", "当前账号不支持所选 S3 操作。"));
        return run<S3SyncAccess>(manager, std::move(progress),
            [game, binding, write, connection = std::move(connection)](SyncProgress &progress) -> S3SyncAccess {
                const auto lock = reserve(game);
                if (binding != requireBinding(game)) fail(QCoreApplication::translate("CloudStorage", "同步绑定已变化。"));
                auto store = openStore(connection, binding.channel, progress);
                const auto remote = history(*store);
                if (write) {
                    // 独立于预览。只创建一个随机对象，不修改或删除已有的桶内容。
                    const auto bytes = QUuid::createUuid().toRfc4122();
                    const auto key = "check-" + sha256(bytes);
                    if (binding != requireBinding(game)) fail(QCoreApplication::translate("CloudStorage", "同步绑定已变化。"));
                    store->create(key, bytes);
                    if (store->read(key, bytes.size()) != bytes)
                        fail(QCoreApplication::translate("CloudStorage", "S3 测试对象读回校验失败。"));
                } else {
                    if (remote.heads.isEmpty())
                        fail(QCoreApplication::translate("CloudStorage", "此同步编号下没有可读取的 S3 清单。请检查编号，或选择仅上传并验证读写。"));
                    (void)fetchRevision(*store, remote, remote.heads.first(), binding.channel);
                }
                return std::make_shared<S3Access>(connection.capabilities.checkId, binding, write);
            });
    } catch (const Error &error) { return rejected<S3SyncAccess>(error.message); }
}

QFuture<InstanceSync::Result<SyncPlan>> InstanceSync::preview(StorageManager &manager, SyncTarget target,
                                                           SyncOptions options, Progress progress) {
    try {
        const auto binding = requireBinding(target.game);
        auto connection = session(manager, binding);
        confirmAccess(connection, binding, options.s3);
        return run<SyncPlan>(manager, std::move(progress),
            [target = std::move(target), binding, options = std::move(options),
             connection = std::move(connection)](SyncProgress &progress) {
                const auto lock = reserve(target.game);
                if (binding != requireBinding(target.game)) fail(QCoreApplication::translate("CloudStorage", "绑定已变化，请重新预览。"));
                validateTarget(target, connection);
                auto store = openStore(connection, binding.channel, progress);
                auto data = std::make_shared<Plan>();
                data->target = target;
                data->binding = binding;
                data->options = options;
                prepare(*data, *store, connection.capabilities, progress);
                SyncPlan preview;
                preview.data = std::move(data);
                return preview;
            });
    } catch (const Error &error) { return rejected<SyncPlan>(error.message); }
}

QFuture<InstanceSync::Result<SyncStats>> InstanceSync::apply(StorageManager &manager, const SyncPlan &plan,
                                                          SyncConsent consent, Progress progress) {
    try {
        if (!plan.canApply() || !consent.confirmed || plan.id() != consent.planId)
            fail(QCoreApplication::translate("CloudStorage", "请先预览并明确确认当前同步计划。"));
        if (plan.needsModTrust() && !consent.trustMods)
            fail(QCoreApplication::translate("CloudStorage", "请先确认信任此来源的模组。"));
        auto connection = session(manager, plan.data->binding);
        confirmAccess(connection, plan.data->binding, plan.data->options.s3);
        if (connection.capabilities.checkId != plan.data->check)
            fail(QCoreApplication::translate("CloudStorage", "账号能力检测已变更，请重新预览。"));
        negotiate(connection.capabilities, plan.data->upload, plan.data->createFolder);
        return run<SyncStats>(manager, std::move(progress),
            [data = plan.data, consent, connection = std::move(connection)](SyncProgress &progress) {
                const auto lock = reserve(data->target.game);
                if (data->binding != requireBinding(data->target.game)) fail(QCoreApplication::translate("CloudStorage", "绑定已变化，请重新预览。"));
                validateTarget(data->target, connection);
                auto store = openStore(connection, data->binding.channel, progress);
                return execute(*data, *store, consent, progress);
            });
    } catch (const Error &error) { return rejected<SyncStats>(error.message); }
}
} // namespace zml::storage
