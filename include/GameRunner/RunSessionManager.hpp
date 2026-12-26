#pragma once

#include "Download/DownloadTask.hpp"
#include "GameRunner/OfflineLaunchController.hpp"
#include <QElapsedTimer>
#include <QTimer>
#include <expected>

class DownloadManager;
struct PendingRun;
struct RunReservation;

// 一个运行目录对应一个控制器。再次启动会分配新的 runId，旧回调不能控制新进程。
class RunSession final : public QObject {
    Q_OBJECT
public:
    using Phase = OfflineLaunchController::Phase;
    ~RunSession() override;
    [[nodiscard]] QUuid id() const { return runId; }
    [[nodiscard]] QString instancePath() const { return game; }
    [[nodiscard]] QString rootPath() const { return root; }
    [[nodiscard]] QString name() const { return title; }
    [[nodiscard]] QString mode() const { return backend; }
    [[nodiscard]] bool usesGraalVM() const { return graal; }
    [[nodiscard]] bool active() const { return !runId.isNull() && !result.has_value(); }
    [[nodiscard]] Phase phase() const { return stage; }
    [[nodiscard]] QString status() const { return message; }
    [[nodiscard]] QString error() const { return problem; }
    [[nodiscard]] QString errorPath() const { return file; }
    [[nodiscard]] std::optional<int> exitCode() const { return result; }
    [[nodiscard]] bool stopped() const { return cancelled; }
    [[nodiscard]] qint64 processId() const { return pid; }
    [[nodiscard]] qint64 elapsedMs() const { return active() && clock.isValid() ? clock.elapsed() : duration; }
    // 供日志和 JNI 监控订阅。启动、续跑、取消统一经管理器并校验 runId。
    [[nodiscard]] OfflineLaunchController &controller() { return launch; }

private:
    friend class RunSessionManager;
    RunSession(AppContext &context, QObject *parent);
    QString game, root, title, backend, message, problem, file;
    FileIdentity identity{};
    QUuid runId, accountId;
    Phase stage = Phase::Idle;
    std::optional<int> result;
    bool cancelled = false, graal = false;
    qint64 pid = 0, duration = 0;
    QElapsedTimer clock;
    std::unique_ptr<PendingRun> pending;
    std::optional<LaunchAccount> refreshed;
    QString javaError;
    std::shared_ptr<const RunReservation> reservation;
    OfflineLaunchController launch;
};

// 在 GUI 线程使用。上下文和共享下载服务须比管理器存活更久。
// 每个游戏根只排队处理共享文件的补装和本地检查。游戏运行期间其他实例可继续启动。
class RunSessionManager final : public QObject {
    Q_OBJECT
public:
    using Reservation = std::shared_ptr<const RunReservation>;
    RunSessionManager(AppContext &context, DownloadManager &downloads, QObject *parent = nullptr);
    ~RunSessionManager() override;

    // 首页先申请同一把锁再保存本次启动设置，避免重复启动时先写实例配置。
    [[nodiscard]] static std::expected<Reservation, QString> reserve(const QDir &root, const QDir &game);
    [[nodiscard]] std::expected<QUuid, QString> start(const DotMinecraft &directory, const Instance &instance,
                                                      const Profile &profile, Reservation held = {});
    [[nodiscard]] RunSession *find(const QDir &instance) const;
    [[nodiscard]] RunSession *find(const QUuid &id) const;
    [[nodiscard]] bool isActive(const QDir &instance) const;
    [[nodiscard]] bool hasActiveInRoot(const QDir &root) const;
    [[nodiscard]] int activeCount() const;
    // 取消后续启动不会中断已提交的托管安装。
    [[nodiscard]] bool isInstalling() const;
    [[nodiscard]] QList<RunSession *> sessions() const;
    // 日志页在首次启动之前也要有独立的空白视图。
    [[nodiscard]] RunSession &firstView() const { return *entries.first(); }

    void stop(const QUuid &id);
    void stopAll();
    void forget(const QUuid &id);
    void resumeAfterRefresh(const QUuid &id, const Profile &profile);
    void failRefresh(const QUuid &id, const QString &message);
    void resumeAfterJava(const QUuid &id, const QString &error = {});

signals:
    void sessionPrepared(RunSession *session);
    void sessionChanged(RunSession *session);
    void sessionRemoved(RunSession *session);
    void sessionFinished(const QUuid &runId, int exitCode);
    void refreshRequired(const QUuid &runId, const QUuid &account);
    void javaRequired(const QUuid &runId, int major, bool updating);
    void instanceResolved(const Instance &instance);
    void taskAdded(DownloadTaskPtr task);
    void installationStateChanged();
    // 只报告实际创建的游戏进程。gameExited 在释放实例锁后发出。
    void gameStarted(const QString &instancePath, const QUuid &runId);
    void gameExited(const QString &instancePath, const QUuid &runId, int exitCode, bool stopped);

private:
    RunSession *newSession();
    GameInstaller &installerFor(const QString &root);
    void enqueue(RunSession *session);
    void dispatch();
    void reject(RunSession *session, const QString &message);
    void schedule();
    void pruneInstallers();
    void requestRefresh(RunSession *session);
    void finish(RunSession *session, int code, const QString &error = {});
    AppContext &context;
    DownloadManager &downloads;
    QHash<QString, GameInstaller *> installers;
    QList<RunSession *> entries;
    QList<QUuid> queue;
    QTimer retry;
    bool dispatching = false;
};
