#pragma once

#include "GameRunner/AbstractGameRunner.hpp"
#include <QPointer>
#include <QThread>
#include <QTimer>
#include <memory>
#include <optional>

// 仅依赖启动快照，宿主无需加载启动器配置或账号。
class JniRuntime final : public QObject {
    Q_OBJECT
public:
    explicit JniRuntime(const LaunchPlan &plan, bool monitor = false);
    void requestThreadSnapshot();
    [[nodiscard]] std::optional<int> requestedExitCode() const;
    ~JniRuntime() override;
    void launch();
    void terminate();
signals:
    void workerStarted();
    void metricsReady(const QByteArray &data);
    void snapshotReady(const QByteArray &data);
    void sendLog(QByteArray bytes);
    void streamFinished(int exitCode);

private:
    void poll();
    const LaunchPlan plan;
    const bool monitor;
    std::shared_ptr<struct JniGameRunnerState> state;
    QPointer<QThread> worker;
    QTimer pollTimer;
};

// 在启动器进程的工作线程中创建 JVM。JVM 创建一经尝试，本进程不再重建。
// 通过 Shutdown.halt0 的 JNI 绑定拦截 Java exit/halt；JVM/native 崩溃仍会影响宿主。
class JniGameRunner final : public AbstractGameRunner {
    Q_OBJECT
public:
    JniGameRunner(AppContext &context, DotMinecraft &directory, Instance &instance,
                  const LaunchPlan &plan, QObject *parent = nullptr);
    ~JniGameRunner() override;

    void launch() override;
    // 协作式请求：中断游戏线程组。游戏忽略中断时无法单独强制停止 JVM。
    void terminate() override;

private:
    JniRuntime runtime;
};
