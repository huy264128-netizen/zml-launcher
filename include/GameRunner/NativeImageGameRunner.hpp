#pragma once

#include "GameRunner/AbstractGameRunner.hpp"
#include <QProcess>
#include <QTimer>

struct NativeImagePlan;

// 单次任务。首次运行复用原有两个 JVM Runner，随后在独立进程编译。
// 后续运行只启动本机程序，或让新的 ZML 宿主加载共享库。
class NativeImageGameRunner final : public AbstractGameRunner {
    Q_OBJECT
public:
    NativeImageGameRunner(AppContext &, DotMinecraft &, Instance &, const LaunchPlan &,
                          std::shared_ptr<NativeImagePlan>, QObject *parent = nullptr);
    ~NativeImageGameRunner() override;
    void launch() override;
    void terminate() override;

    static bool isHost(int argc, char **argv);
    static int runHost(int argc, char **argv);

signals:
    void building();
    void failed(const QString &message, const QString &path);

private:
    void compile();
    void runImage();
    void verify();
    void killProcess();
    void finish(int code, const QString &error = {});

    const LaunchPlan plan;
    std::shared_ptr<NativeImagePlan> image;
    AbstractGameRunner *training = nullptr;
    QProcess process;
    QTimer killTimer;
#ifdef Q_OS_WIN
    void *compilerJob = nullptr;
#endif
    bool started = false;
    bool stopping = false;
};
