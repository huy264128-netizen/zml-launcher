#pragma once

#include "GameRunner/AbstractGameRunner.hpp"
#include <QPointer>
#include <QThread>
#include <QTimer>
#include <memory>

struct JniGameRunnerState;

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
    void poll();
    const LaunchPlan plan;
    std::shared_ptr<JniGameRunnerState> state;
    QPointer<QThread> worker;
    QTimer pollTimer;
};
