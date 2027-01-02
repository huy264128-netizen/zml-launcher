#pragma once

#include "GameRunner/AbstractGameRunner.hpp"
#include "GameRunner/GameProcess.hpp"
#include <QTimer>

// 运行准备完成的启动计划；持有计划快照和 natives 目录租约。
class JvmGameRunner final : public AbstractGameRunner {
    Q_OBJECT
public:
    JvmGameRunner(AppContext &context, DotMinecraft &directory, Instance &instance,
                  const LaunchPlan &plan, QObject *parent = nullptr);
    ~JvmGameRunner() override;

    // 使用计划中的 Java、参数和工作目录，不再读取实例的可变配置。
    // 活动期间再次 launch() 无效；结束后可重启。启动失败通过日志及退出码 -1 报告。
    void launch() override;
    // 先请求退出，3 秒后仍未结束则 kill；空闲时无效。
    void terminate() override;

private:
    void finish(int exitCode);
    GameProcess process;
    QTimer killTimer;
    const LaunchPlan plan;
    bool active = false;
    bool stopping = false;
};
