#pragma once
#include <QJsonObject>

#include "GameRunner/AbstractGameRunner.hpp"
#include "ModLibrary/InstanceMods.hpp"
#include "GameInstance/LaunchMode.hpp"
#include <QPointer>
#include <functional>
#include <memory>

struct OfflinePreparation;
class GameInstaller;
class QLockFile;
class RunSessionManager;

// 在所属 Qt 线程调用。startInstance 可补装缺失的托管版本，账号刷新交给调用方。
class OfflineLaunchController final : public QObject {
    Q_OBJECT
public:
    using Backend = LaunchModes::Backend;
    enum class Phase { Idle, Resolving, Installing, Preparing, Running, Stopping, Building, Refreshing, InstallingJava, Queued };
    Q_ENUM(Phase)

    explicit OfflineLaunchController(AppContext &context, QObject *parent = nullptr);
    ~OfflineLaunchController() override;
    void start(const DotMinecraft &minecraft, const Instance &instance,
               const Profile &profile, Backend backend = Backend::Process);
    // 仅供一次性 CLI 宿主在启动前选择。GUI 需要独立 JVM 以支持多次启动。
    void useCurrentProcessForJni() { hostJniHere = true; }
    void stop();
    // 仅处理准备期间过期的会话。调用方刷新原账号且持久化成功后才可继续。
    void resumeAfterRefresh(const Profile &profile);
    void failRefresh(const QString &message);
    // Java 下载不接收账号或实例。登记成功后重新匹配，更新失败时仍可使用原来的兼容安装。
    void resumeAfterJava(const QString &error = {});
    bool requestThreadSnapshot();
    [[nodiscard]] bool runtimeMonitorActive() const;
    // 仅在进程启动时更新，区分直接运行镜像与使用 GraalVM Java 采集。
    [[nodiscard]] qint64 lastProcessStartedMs() const { return processStartMs; }
    [[nodiscard]] bool lastProcessWasNativeImage() const { return nativeStarted; }
    void startInstance(const DotMinecraft &minecraft, const Instance &instance,
                       const Profile &profile, GameInstaller &installer);
    [[nodiscard]] bool isBusy() const { return currentPhase != Phase::Idle; }
    [[nodiscard]] Phase phase() const { return currentPhase; }

signals:
    void processStarted(qint64 pid);
    void metricsUpdated(const QJsonObject &metrics);
    void threadSnapshotReady(const QJsonObject &snapshot);
    void phaseChanged(OfflineLaunchController::Phase phase);
    // 独立实例命中磁盘版本或补装完成。接收方只需同步版本关联。
    void instanceResolved(const Instance &instance);
    void refreshRequired(const QUuid &account);
    void javaRequired(int major, bool updating);
    void statusChanged(const QString &message);
    void sendLog(const QByteArray &bytes);
    void failed(const QString &message, const QString &path);
    void finished(int exitCode);

private:
    friend class RunSessionManager;
    void startReserved(const DotMinecraft &minecraft, const Instance &instance,
                       const LaunchAccount &account, GameInstaller &installer,
                       InstanceModLock::Ptr reservation, std::shared_ptr<QLockFile> sharedFiles);
    void startPrepared(const DotMinecraft &minecraft, const Instance &instance,
                       const LaunchAccount &account, Backend backend, bool retried = false);
    void resumeVerified(const LaunchAccount &account);
    void setPhase(Phase phase);
    void beginPreparation(const std::shared_ptr<OfflinePreparation> &job);
    void completePreparation(const std::shared_ptr<OfflinePreparation> &job);
    AppContext &context;
    Phase currentPhase = Phase::Idle;
    qint64 processStartMs = 0;
    bool nativeStarted = false;
    bool hostJniHere = false;
    InstanceModLock::Ptr modLock;
    std::shared_ptr<QLockFile> sharedFiles;
    std::function<bool()> verifyDirectories;
    QPointer<AbstractGameRunner> runner;
    std::shared_ptr<OfflinePreparation> preparation;
    QPointer<QObject> resolution;
};
