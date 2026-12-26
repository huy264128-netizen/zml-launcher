#include "GameRunner/RunSessionManager.hpp"

#include "File/HardLink.hpp"
#include "InstallVersion/GameInstaller.hpp"
#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QLockFile>
#include <QMetaMethod>
#include <QScopedValueRollback>
#include <algorithm>
#ifdef Q_OS_LINUX
#include <fcntl.h>
#include <unistd.h>
#endif

namespace {
using Phase = RunSession::Phase;
constexpr int historyLimit = 6;

QString realPath(const QDir &dir) {
    // 使用新的 QFileInfo 重新解析，不能复用扫描时的目录缓存。
    const QFileInfo info(dir.absolutePath());
    if (!dir.isAbsolute() || !info.isDir()) return {};
    return info.canonicalFilePath();
}

QString key(QString path) {
#ifdef Q_OS_WIN
    return path.toCaseFolded();
#else
    return path;
#endif
}

bool isLink(const QString &path) {
    const QFileInfo info(path);
    return info.isSymLink() || info.isJunction();
}

bool safeLockPath(const QString &path) {
    const QFileInfo info(path);
    return !isLink(info.absolutePath()) && !isLink(path) &&
           (!info.exists() || (info.isFile() && hardLinkCount(info.filesystemFilePath()) == 1u));
}

// Linux 允许重命名含有活动锁的目录。用目录描述符定位锁，释放时不会删除同路径新目录的锁。
std::shared_ptr<QLockFile> lockFor(const QString &path) {
    if (!safeLockPath(path)) return {};
#ifdef Q_OS_LINUX
    const QFileInfo info(path);
    const auto directory = QFile::encodeName(info.absolutePath());
    const int fd = ::open(directory.constData(), O_PATH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return {};
    const auto pinned = QStringLiteral("/proc/self/fd/%1/").arg(fd) + info.fileName();
    std::shared_ptr<QLockFile> lock(new QLockFile(pinned), [fd](QLockFile *file) {
        delete file;
        ::close(fd);
    });
#else
    auto lock = std::make_shared<QLockFile>(path);
#endif
    lock->setStaleLockTime(0);
    return lock;
}
}

struct RunReservation {
    QDir sourceRoot, sourceGame;
    QString root, game;
    FileIdentity rootId{}, gameId{};
    InstanceModLock::Ptr mod;
    std::shared_ptr<QLockFile> lifecycle, sync;
    QString lifecyclePath, syncPath;
    FileIdentity lifecycleId{}, syncId{};

    bool covers(const QDir &directory, const QDir &instance) const {
        return mod->covers(instance) && key(realPath(directory)) == key(root) &&
               key(realPath(instance)) == key(game) &&
               directoryIdentity(QFileInfo(root).filesystemFilePath()) == rootId &&
               directoryIdentity(QFileInfo(game).filesystemFilePath()) == gameId;
    }
    bool valid() const {
        return covers(sourceRoot, sourceGame) && !isLink(sourceRoot.filePath("zml")) &&
               !isLink(sourceGame.filePath("zml")) && lifecycle->isLocked() && sync->isLocked() &&
               regularFileIdentity(QFileInfo(lifecyclePath).filesystemFilePath()) == lifecycleId &&
               regularFileIdentity(QFileInfo(syncPath).filesystemFilePath()) == syncId;
    }

    bool matches(const Instance &source) const {
        const auto &storage = source.versionAsInstance ? source.versionDirectory : source.instanceDirectory;
        const auto folder = source.versionAsInstance ? "versions" : "instances";
        return key(realPath(source.minecraftDirectory)) == key(root) &&
               key(realPath(storage)) == key(game) &&
               key(QFileInfo(game).absolutePath()) == key(QDir(root).filePath(folder));
    }
};

struct PendingRun {
    DotMinecraft directory;
    Instance instance;
    std::optional<LaunchAccount> account;
};

RunSession::RunSession(AppContext &context, QObject *parent)
    : QObject(parent), launch(context, this) {}

RunSession::~RunSession() = default;

RunSessionManager::RunSessionManager(AppContext &context, DownloadManager &downloads, QObject *parent)
    : QObject(parent), context(context), downloads(downloads) {
    retry.setSingleShot(true);
    connect(&retry, &QTimer::timeout, this, &RunSessionManager::dispatch);
    entries.append(newSession());
}

RunSessionManager::~RunSessionManager() {
    // 先回收 runner 及安装结果接收者，再由 QObject 销毁各根的安装器。
    retry.stop();
    qDeleteAll(entries);
}

std::expected<RunSessionManager::Reservation, QString>
RunSessionManager::reserve(const QDir &directory, const QDir &instance) {
    auto held = std::make_shared<RunReservation>();
    held->sourceRoot = directory;
    held->sourceGame = instance;
    held->root = realPath(directory);
    held->game = realPath(instance);
    if (held->root.isEmpty() || held->game.isEmpty())
        return std::unexpected(tr("游戏目录或实例目录已不存在，请重新加载。"));
    const auto rootId = directoryIdentity(QFileInfo(held->root).filesystemFilePath());
    const auto gameId = directoryIdentity(QFileInfo(held->game).filesystemFilePath());
    if (!rootId || !gameId) return std::unexpected(tr("无法确认实例目录是否已被替换，请重新加载游戏目录。"));
    held->rootId = *rootId;
    held->gameId = *gameId;
    const QDir root(held->root), game(held->game);
    const auto relative = root.relativeFilePath(held->game);
    const auto parts = relative.split('/');
    if (parts.size() != 2 || (parts.first() != "instances" && parts.first() != "versions") ||
        parts.last().isEmpty() || parts.last() == "..")
        return std::unexpected(tr("实例应位于所选游戏目录的 instances 或 versions 文件夹中。"));
    auto lease = InstanceModLock::acquire(game);
    if (!lease) return std::unexpected(lease.error());
    held->mod = std::move(*lease);
    // 与实例生命周期、存储回收和云同步使用相同的跨进程锁名。
    const auto hash = QCryptographicHash::hash(relative.toUtf8(), QCryptographicHash::Sha256).toHex();
    const auto lifecycle = root.filePath("zml/.lifecycle-" + QString::fromLatin1(hash) + ".lock");
    const auto sync = game.filePath("zml/cloud-sync.lock");
    if (!safeLockPath(lifecycle) || !safeLockPath(sync) || !root.mkpath("zml") || !game.mkpath("zml"))
        return std::unexpected(tr("无法安全访问实例锁目录，请检查 zml 目录和权限。"));
    held->lifecycle = lockFor(lifecycle);
    held->sync = lockFor(sync);
    if (!held->lifecycle || !held->sync || !held->lifecycle->tryLock(0) || !held->sync->tryLock(0))
        return std::unexpected(tr("实例正在运行、备份或同步，或锁文件不可写，请稍后再试。"));
    const auto lifecycleId = regularFileIdentity(QFileInfo(lifecycle).filesystemFilePath());
    const auto syncId = regularFileIdentity(QFileInfo(sync).filesystemFilePath());
    if (!lifecycleId || !syncId) return std::unexpected(tr("无法确认实例是否仍被占用，请重新加载游戏目录。"));
    held->lifecyclePath = lifecycle;
    held->syncPath = sync;
    held->lifecycleId = *lifecycleId;
    held->syncId = *syncId;
    if (!held->valid()) return std::unexpected(tr("实例目录已改变，请重新加载。"));
    return held;
}

RunSession *RunSessionManager::find(const QDir &instance) const {
    const auto path = realPath(instance);
    if (path.isEmpty()) return nullptr;
    const auto identity = directoryIdentity(QFileInfo(path).filesystemFilePath());
    if (!identity) return nullptr;
    for (auto *entry : entries)
        if (entry->identity == *identity && (entry->active() || key(entry->game) == key(path))) return entry;
    return nullptr;
}

RunSession *RunSessionManager::find(const QUuid &id) const {
    if (id.isNull()) return nullptr;
    for (auto *entry : entries)
        if (entry->runId == id) return entry;
    return nullptr;
}

bool RunSessionManager::isActive(const QDir &instance) const {
    const auto *entry = find(instance);
    return entry && entry->active();
}

bool RunSessionManager::hasActiveInRoot(const QDir &root) const {
    const auto path = realPath(root);
    if (path.isEmpty()) return false;
    const auto identity = directoryIdentity(QFileInfo(path).filesystemFilePath());
    return identity && std::any_of(entries.cbegin(), entries.cend(), [&](const auto *entry) {
        return entry->active() && entry->reservation->rootId == *identity;
    });
}

QList<RunSession *> RunSessionManager::sessions() const {
    auto result = entries;
    result.removeIf([](const auto *entry) { return entry->id().isNull(); });
    return result;
}

int RunSessionManager::activeCount() const {
    return int(std::count_if(entries.cbegin(), entries.cend(), [](const auto *entry) { return entry->active(); }));
}

bool RunSessionManager::isInstalling() const {
    return std::any_of(installers.cbegin(), installers.cend(), [](const auto *installer) {
        return installer->isInstalling();
    });
}

RunSession *RunSessionManager::newSession() {
    auto *entry = new RunSession(context, this);
    auto &controller = entry->launch;
    connect(&controller, &OfflineLaunchController::instanceResolved, this, &RunSessionManager::instanceResolved);
    connect(&controller, &OfflineLaunchController::phaseChanged, this, [this, entry](Phase phase) {
        if (!entry->active() || phase == Phase::Idle) return;
        entry->stage = phase;
        if (phase == Phase::Stopping) entry->cancelled = true;
        else if (entry->cancelled) { entry->launch.stop(); return; }
        if (phase == Phase::InstallingJava || phase == Phase::Refreshing) schedule();
        if (phase == Phase::Running) {
            entry->message = tr("正在创建游戏进程…");
            schedule();
        }
        emit sessionChanged(entry);
    });
    connect(&controller, &OfflineLaunchController::processStarted, this, [this, entry](qint64 pid) {
        if (!entry->active() || entry->pid || pid <= 0) return;
        entry->pid = pid;
        entry->clock.start();
        const auto path = entry->game;
        const auto id = entry->runId;
        emit gameStarted(path, id);
        if (entry->runId == id) emit sessionChanged(entry);
    });
    connect(&controller, &OfflineLaunchController::statusChanged, this, [this, entry](const QString &message) {
        if (!entry->active()) return;
        entry->message = message;
        emit sessionChanged(entry);
    });
    connect(&controller, &OfflineLaunchController::failed, this,
            [this, entry](const QString &message, const QString &path) {
        if (!entry->active()) return;
        entry->problem = message;
        entry->file = path;
        emit sessionChanged(entry);
    });
    connect(&controller, &OfflineLaunchController::finished, this, [this, entry](int code) {
        if (entry->active()) finish(entry, code);
    });
    connect(&controller, &OfflineLaunchController::refreshRequired, this, [this, entry](const QUuid &account) {
        if (!entry->active()) return;
        if (account != entry->accountId) entry->launch.failRefresh(tr("启动账号与原账号不一致。"));
        else requestRefresh(entry);
    });
    connect(&controller, &OfflineLaunchController::javaRequired, this, [this, entry](int major, bool updating) {
        if (!entry->active()) return;
        if (isSignalConnected(QMetaMethod::fromSignal(&RunSessionManager::javaRequired)))
            emit javaRequired(entry->runId, major, updating);
        else resumeAfterJava(entry->runId, tr("请在启动设置中指定可用的 Java。"));
    });
    return entry;
}

GameInstaller &RunSessionManager::installerFor(const QString &root) {
    auto &installer = installers[key(root)];
    if (!installer) {
        installer = new GameInstaller(downloads, this, false);
        connect(installer, &GameInstaller::installationTaskAdded, this,
                [this](const QString &, const DownloadTaskPtr &task) { emit taskAdded(task); });
        connect(installer, &GameInstaller::installationStarted, this, &RunSessionManager::installationStateChanged);
        const auto completed = [this] {
            schedule();
            pruneInstallers();
            emit installationStateChanged();
        };
        connect(installer, &GameInstaller::installationFailed, this, completed);
        connect(installer, &GameInstaller::installationFinished, this, completed);
    }
    return *installer;
}

void RunSessionManager::pruneInstallers() {
    QSet<QString> roots;
    for (const auto *entry : std::as_const(entries)) roots.insert(key(entry->root));
    installers.removeIf([&](auto it) {
        if (it.value()->isInstalling() || roots.contains(it.key())) return false;
        it.value()->deleteLater();
        return true;
    });
}

std::expected<QUuid, QString> RunSessionManager::start(const DotMinecraft &directory, const Instance &instance,
                                                       const Profile &profile, Reservation held) {
    auto *entry = find(instance.directory);
    if (entry && (entry->active() || entry->launch.isBusy()))
        return std::unexpected(tr("此实例正在启动或运行。"));
    if (&directory.appContext.get() != &context || &instance.appContext.get() != &context ||
        !LaunchModes::parse(directory.launchMode))
        return std::unexpected(tr("启动信息或运行方式无效，请检查「启动设置」。"));
    // 只在调用线程读取多态 Profile。等待刷新时连旧访问令牌也不保留。
    auto account = profile.launchAccount();
    QUuid identity;
    if (account && account->isVerified()) identity = account->uuid;
    else if (const auto *online = dynamic_cast<const MicrosoftOnlineProfile *>(&profile))
        identity = online->uuid;
    if (identity.isNull() || (!instance.selectedOnlineAccount.isEmpty() &&
        instance.selectedOnlineAccount.compare(identity.toString(QUuid::Id128), Qt::CaseInsensitive) != 0))
        return std::unexpected(tr("请重新选择已验证的原启动账号。"));
    if (!held) {
        auto acquired = reserve(directory.dotMinecraftDirectory, instance.directory);
        if (!acquired) return std::unexpected(acquired.error());
        held = std::move(*acquired);
    }
    if (!held->valid() || !held->covers(directory.dotMinecraftDirectory, instance.directory) || !held->matches(instance))
        return std::unexpected(tr("实例目录已更改，请重新加载游戏目录后再启动。"));

    if (!entry) {
        entry = entries.first()->id().isNull() && !entries.first()->launch.isBusy()
            ? entries.first() : newSession();
    }
    entries.removeOne(entry);
    entries.append(entry);
    const auto id = QUuid::createUuid();
    entry->runId = id;
    entry->game = held->game;
    entry->identity = held->gameId;
    entry->root = held->root;
    entry->title = instance.name();
    entry->backend = directory.launchMode;
    entry->graal = instance.useGraalVM;
    entry->accountId = identity;
    entry->reservation = std::move(held);
    entry->result.reset();
    entry->cancelled = false;
    entry->pid = entry->duration = 0;
    entry->clock.invalidate();
    entry->problem.clear();
    entry->file.clear();
    entry->stage = Phase::Queued;
    entry->message = tr("等待共享依赖安装或检查完成…");
    entry->pending = std::make_unique<PendingRun>(PendingRun{directory, instance, {}});
    if (account && account->isVerified()) entry->pending->account = std::move(*account);
    emit sessionPrepared(entry);
    if (entry->runId != id || !entry->active()) return id;
    if (!entry->pending->account) requestRefresh(entry);
    else enqueue(entry);
    return id;
}

void RunSessionManager::enqueue(RunSession *entry) {
    entry->stage = Phase::Queued;
    entry->message = tr("等待共享依赖安装或检查完成…");
    queue.append(entry->runId);
    emit sessionChanged(entry);
    dispatch();
}

void RunSessionManager::reject(RunSession *entry, const QString &message) {
    if (entry->pending) finish(entry, -1, message);
    else {
        // 已进入控制器的 Java 或账号续跑失败时，也必须让控制器释放准备快照。
        entry->problem = message;
        entry->launch.stop();
    }
}

void RunSessionManager::schedule() {
    if (!queue.isEmpty()) retry.start(0);
}

void RunSessionManager::dispatch() {
    if (dispatching) { schedule(); return; }
    QScopedValueRollback guard(dispatching, true);
    QSet<QString> occupied;
    for (const auto *entry : std::as_const(entries)) {
        if (entry->active() && (entry->stage == Phase::Resolving || entry->stage == Phase::Installing ||
            entry->stage == Phase::Preparing || (entry->stage == Phase::Stopping && !entry->pid)))
            occupied.insert(key(entry->root));
    }
    // 同根按请求顺序复查磁盘。第一个实例发布成功后其余实例直接复用，不共享账号或安装回调。
    const auto pending = queue;
    for (const auto &id : pending) {
        auto *entry = find(id);
        if (!entry || entry->stage != Phase::Queued) continue;
        const auto root = key(entry->root);
        if (occupied.contains(root)) continue;
        occupied.insert(root);
        if (!entry->reservation->valid()) {
            reject(entry, tr("排队期间实例目录已改变，请重新加载。"));
            continue;
        }
        if (entry->pending && (!entry->pending->account || !entry->pending->account->isVerified())) {
            queue.removeAll(id);
            entry->pending->account.reset();
            requestRefresh(entry);
            continue;
        }
        auto &installer = installerFor(entry->root);
        if (installer.isInstalling()) continue; // 先前会话取消后，已提交的下载可能仍在校验或发布。
        const auto path = QDir(entry->root).filePath("zml/install.lock");
        auto files = lockFor(path);
        if (!files) {
            reject(entry, tr("游戏安装锁路径不安全或不可写，请检查游戏目录。"));
            continue;
        }
        if (!files->tryLock(0)) {
            if (files->error() != QLockFile::LockFailedError)
                reject(entry, tr("无法获取安装锁，请检查游戏目录的写入权限。"));
            continue;
        }
        queue.removeAll(id);
        if (!entry->pending) {
            entry->launch.sharedFiles = std::move(files);
            if (auto account = std::exchange(entry->refreshed, std::nullopt))
                entry->launch.resumeVerified(*account);
            else entry->launch.resumeAfterJava(std::exchange(entry->javaError, QString{}));
            continue;
        }
        const auto snapshot = std::move(entry->pending);
        entry->launch.verifyDirectories = [held = entry->reservation] { return held->valid(); };
        // 共享所有权使准备线程在页面关闭时仍持有整组锁。
        InstanceModLock::Ptr lease(entry->reservation, entry->reservation->mod.get());
        entry->launch.startReserved(snapshot->directory, snapshot->instance, *snapshot->account, installer,
                                    std::move(lease), std::move(files));
    }
    if (!queue.isEmpty() && !retry.isActive()) retry.start(250);
}

void RunSessionManager::requestRefresh(RunSession *entry) {
    const auto id = entry->runId;
    entry->stage = Phase::Refreshing;
    entry->message = tr("正在刷新原启动账号并验证游戏所有权…");
    emit sessionChanged(entry);
    if (!entry->active() || entry->runId != id) return;
    if (isSignalConnected(QMetaMethod::fromSignal(&RunSessionManager::refreshRequired)))
        emit refreshRequired(id, entry->accountId);
    else failRefresh(id, tr("登录已过期，请重新登录。"));
}

void RunSessionManager::resumeAfterRefresh(const QUuid &id, const Profile &profile) {
    auto *entry = find(id);
    if (!entry || entry->stage != Phase::Refreshing) return;
    auto account = profile.launchAccount();
    if (!account || !account->isVerified() || account->uuid != entry->accountId) {
        failRefresh(id, tr("重新验证的账号与原启动账号不匹配或会话无效。"));
        return;
    }
    if (entry->pending) entry->pending->account = std::move(*account);
    else entry->refreshed = std::move(*account);
    enqueue(entry);
}

void RunSessionManager::failRefresh(const QUuid &id, const QString &message) {
    auto *entry = find(id);
    if (!entry || entry->stage != Phase::Refreshing) return;
    if (entry->pending) finish(entry, -1, message);
    else entry->launch.failRefresh(message);
}

void RunSessionManager::resumeAfterJava(const QUuid &id, const QString &error) {
    if (auto *entry = find(id); entry && entry->stage == Phase::InstallingJava) {
        entry->javaError = error;
        enqueue(entry);
    }
}

void RunSessionManager::stop(const QUuid &id) {
    auto *entry = find(id);
    if (!entry || !entry->active() || entry->cancelled) return;
    entry->cancelled = true;
    if (entry->pending) {
        entry->message = tr("已取消启动。");
        finish(entry, -1);
    } else entry->launch.stop();
}

void RunSessionManager::stopAll() {
    QList<QUuid> ids;
    for (const auto *entry : std::as_const(entries))
        if (entry->active()) ids.append(entry->runId);
    for (const auto &id : std::as_const(ids)) stop(id);
}

void RunSessionManager::finish(RunSession *entry, int code, const QString &error) {
    const auto id = entry->runId;
    const auto path = entry->game;
    const bool stopped = entry->cancelled;
    queue.removeAll(id);
    entry->duration = entry->elapsedMs();
    entry->result = code;
    entry->stage = Phase::Idle;
    if (!error.isEmpty()) entry->problem = error;
    if (!stopped && !entry->pid && code != 0 && entry->problem.isEmpty())
        entry->problem = tr("无法启动游戏进程，请检查 Java 设置和本次游戏日志。");
    if (!entry->problem.isEmpty()) entry->message = tr("启动失败。");
    entry->pending.reset();
    entry->refreshed.reset();
    entry->javaError.clear();
    entry->reservation.reset();
    entry->accountId = QUuid{};
    if (entry->pid) emit gameExited(path, id, code, stopped);
    if (entry->runId == id) emit sessionChanged(entry);
    emit sessionFinished(id, code);
    schedule();
    while (entries.size() - activeCount() > historyLimit) {
        auto oldest = std::find_if(entries.cbegin(), entries.cend(), [](const auto *item) {
            return !item->active() && !item->id().isNull();
        });
        if (oldest == entries.cend()) break;
        forget((*oldest)->id());
    }
}

void RunSessionManager::forget(const QUuid &id) {
    auto *entry = find(id);
    if (!entry || entry->active()) return;
    entries.removeOne(entry);
    if (entries.isEmpty()) entries.append(newSession());
    pruneInstallers();
    emit sessionRemoved(entry);
    entry->deleteLater();
}
