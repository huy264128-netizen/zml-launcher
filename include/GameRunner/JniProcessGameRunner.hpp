#pragma once
#include <QJsonObject>

#include "GameRunner/AbstractGameRunner.hpp"
#include "IO/PacketStream.hpp"
#include "GameRunner/GameProcess.hpp"
#include <QTimer>

// 每次启动由当前可执行文件的新进程持有一个 JVM。
class JniProcessGameRunner final : public AbstractGameRunner {
    Q_OBJECT
public:
    JniProcessGameRunner(AppContext &, DotMinecraft &, Instance &, const LaunchPlan &, QObject * = nullptr);
    ~JniProcessGameRunner() override;
    void launch() override;
    void terminate() override;
    // 仅允许一个未完成请求，进程退出即取消。
    bool requestThreadSnapshot();

    static bool isHost(int argc, char **argv);
    static int runHost(int argc, char **argv);

signals:
    void metricsUpdated(const QJsonObject &metrics);
    void threadSnapshotReady(const QJsonObject &snapshot);

private:
    void drainOutput();
    const LaunchPlan plan;
    GameProcess process;
    QTimer killTimer;
    zml::io::PacketStream replies{2 * 1024 * 1024 + 1};
    std::optional<qint32> result;
    bool protocolError = false;
    bool snapshotPending = false;
    bool active = false;
};
