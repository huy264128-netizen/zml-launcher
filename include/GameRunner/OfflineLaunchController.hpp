#pragma once
#include <QJsonObject>

#include "GameRunner/AbstractGameRunner.hpp"
#include "ModLibrary/InstanceMods.hpp"
#include "GameInstance/LaunchMode.hpp"
#include <QPointer>
#include <memory>

struct OfflinePreparation;
class GameInstaller;

// 在所属 Qt 线程调用。startInstance 可补装缺失的托管版本，账号刷新交给调用方。
class OfflineLaunchController final : public QObject {
    Q_OBJECT
public:
    using Backend = LaunchModes::Backend;
    enum class Phase { Idle, Resolving, Installing, Preparing, Running, Stopping, Building, Refreshing };
    Q_ENUM(Phase)

    explicit OfflineLaunchController(AppContext &context, QObject *parent = nullptr);
    ~OfflineLaunchController() override;
    void start(const DotMinecraft &minecraft, const Instance &instance,
               const Profile &profile, Backend backend = Backend::Process);
    void stop();
    // 仅处理准备期间过期的会话。调用方刷新原账号且持久化成功后才可继续。
    void resumeAfterRefresh(const Profile &profile);
    void failRefresh(const QString &message);
    bool requestThreadSnapshot();
    [[nodiscard]] bool runtimeMonitorActive() const;
    void startInstance(const DotMinecraft &minecraft, const Instance &instance,
                       const Profile &profile, GameInstaller &installer);
    [[nodiscard]] bool isBusy() const { return currentPhase != Phase::Idle; }
    [[nodiscard]] Phase phase() const { return currentPhase; }

signals:
    void metricsUpdated(const QJsonObject &metrics);
    void threadSnapshotReady(const QJsonObject &snapshot);
    void phaseChanged(OfflineLaunchController::Phase phase);
    // 独立实例命中磁盘版本或补装完成。接收方只需同步版本关联。
    void instanceResolved(const Instance &instance);
    void refreshRequired(const QUuid &account);
    void statusChanged(const QString &message);
    void sendLog(const QByteArray &bytes);
    void failed(const QString &message, const QString &path);
    void finished(int exitCode);

private:
    void startPrepared(const DotMinecraft &minecraft, const Instance &instance,
                       const LaunchAccount &account, Backend backend, bool useGraalVM, bool retried = false);
    void setPhase(Phase phase);
    void completePreparation(const std::shared_ptr<OfflinePreparation> &job);
    AppContext &context;
    Phase currentPhase = Phase::Idle;
    InstanceModLock::Ptr modLock;
    QPointer<AbstractGameRunner> runner;
    std::shared_ptr<OfflinePreparation> preparation;
    QPointer<QObject> resolution;
};
