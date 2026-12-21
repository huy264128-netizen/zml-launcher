#pragma once

#include "GameRunner/AbstractGameRunner.hpp"
#include <QPointer>
#include <memory>

struct OfflinePreparation;
class GameInstaller;

// 在所属 Qt 线程调用；不登录，startInstance 可通过安装器下载缺失原版。
class OfflineLaunchController final : public QObject {
    Q_OBJECT
public:
    enum class Backend { Process, Jni };
    Q_ENUM(Backend)
    enum class Phase { Idle, Resolving, Installing, Preparing, Running, Stopping };
    Q_ENUM(Phase)

    explicit OfflineLaunchController(AppContext &context, QObject *parent = nullptr);
    ~OfflineLaunchController() override;
    void start(const DotMinecraft &minecraft, const Instance &instance,
               const Profile &profile, Backend backend = Backend::Process);
    void stop();
    void startInstance(const DotMinecraft &minecraft, const Instance &instance,
                       const Profile &profile, GameInstaller &installer);
    [[nodiscard]] bool isBusy() const { return currentPhase != Phase::Idle; }
    [[nodiscard]] Phase phase() const { return currentPhase; }

signals:
    void phaseChanged(OfflineLaunchController::Phase phase);
    void statusChanged(const QString &message);
    void sendLog(const QByteArray &bytes);
    void failed(const QString &message, const QString &path);
    void finished(int exitCode);

private:
    void startPrepared(const DotMinecraft &minecraft, const Instance &instance,
                       const LaunchAccount &account, Backend backend);
    void setPhase(Phase phase);
    void completePreparation(const std::shared_ptr<OfflinePreparation> &job);
    AppContext &context;
    Phase currentPhase = Phase::Idle;
    QPointer<AbstractGameRunner> runner;
    std::shared_ptr<OfflinePreparation> preparation;
    QPointer<QObject> resolution;
};
