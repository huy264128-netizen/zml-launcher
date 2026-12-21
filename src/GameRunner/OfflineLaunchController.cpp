#include "GameRunner/OfflineLaunchController.hpp"
#include "GameRunner/JniGameRunner.hpp"
#include "GameRunner/JvmGameRunner.hpp"

#include <QMutex>
#include <QMutexLocker>
#include <QThread>
#include <atomic>
#include <optional>

struct OfflinePreparation {
    QMutex mutex;
    std::optional<std::expected<LaunchPlan, VersionError>> result;
    LaunchAccount account;
    std::atomic_bool cancelled{false};
    std::shared_ptr<DotMinecraft> minecraft;
    std::shared_ptr<Instance> instance;
    OfflineLaunchController::Backend backend;
};

OfflineLaunchController::OfflineLaunchController(AppContext &context, QObject *parent)
    : QObject(parent), context(context) {}

OfflineLaunchController::~OfflineLaunchController() {
    if (preparation)
        preparation->cancelled = true;
    if (runner)
        runner->terminate();
    // 准备线程只持有快照和共享结果，不访问 controller、GUI 或 AppContext。
}

void OfflineLaunchController::setPhase(Phase phase) {
    currentPhase = phase;
    emit phaseChanged(phase);
}

void OfflineLaunchController::start(const DotMinecraft &minecraft, const Instance &instance,
                                     const Profile &profile, Backend backend) {
    if (isBusy()) {
        emit sendLog(QByteArrayLiteral("A game launch is already active.\n"));
        return;
    }
    const auto account = profile.launchAccount();
    if (!account || !account->isVerified()) {
        emit failed(account ? tr("请登录微软账号并验证游戏所有权。") : account.error(), {});
        emit finished(-1);
        return;
    }
    startPrepared(minecraft, instance, *account, backend);
}

void OfflineLaunchController::startPrepared(const DotMinecraft &minecraft, const Instance &instance,
                                           const LaunchAccount &account, Backend backend) {
    auto job = std::make_shared<OfflinePreparation>();
    job->minecraft = std::make_shared<DotMinecraft>(minecraft);
    job->instance = std::make_shared<Instance>(instance);
    job->backend = backend;
    job->account = account;
    preparation = job;
    setPhase(Phase::Preparing);
    emit statusChanged(tr("正在检查游戏文件并准备启动…"));
    auto *thread = QThread::create([job] {
        // generateBootArg 只消费已有版本快照，不在此线程重新关联版本或读取上下文。
        auto result = job->instance->generateBootArg(job->account);
        QMutexLocker lock(&job->mutex);
        job->result.emplace(std::move(result));
    });
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    connect(thread, &QThread::finished, this, [this, job] { completePreparation(job); });
    thread->start();
}

void OfflineLaunchController::completePreparation(const std::shared_ptr<OfflinePreparation> &job) {
    if (preparation != job)
        return;
    std::optional<std::expected<LaunchPlan, VersionError>> result;
    {
        QMutexLocker lock(&job->mutex);
        result = std::move(job->result);
    }
    preparation.reset();
    if (job->cancelled) {
        setPhase(Phase::Idle);
        emit statusChanged(tr("已取消启动准备。"));
        emit finished(-1);
        return;
    }
    if (!result || !*result) {
        const auto error = result ? result->error() : VersionError{VersionErrorCode::Io, {}, tr("启动准备未返回结果。")};
        setPhase(Phase::Idle);
        emit statusChanged(tr("启动准备失败。"));
        emit failed(error.message, error.path);
        emit finished(-1);
        return;
    }
    if (!job->account.isVerified()) {
        setPhase(Phase::Idle);
        emit failed(tr("准备期间登录已过期，请重新登录。"), {});
        emit finished(-1);
        return;
    }
    const auto &plan = result->value();
    AbstractGameRunner *game;
    if (job->backend == Backend::Jni)
        game = new JniGameRunner(context, *job->minecraft, *job->instance, plan, this);
    else
        game = new JvmGameRunner(context, *job->minecraft, *job->instance, plan, this);
    runner = game;
    // 即使下次启动替换快照或 controller 正在析构，也保持引用对象有效到 Runner 销毁。
    connect(game, &QObject::destroyed,
            [minecraft = job->minecraft, instance = job->instance] {});
    connect(game, &AbstractGameRunner::sendLog, this, &OfflineLaunchController::sendLog);
    connect(game, &AbstractGameRunner::streamFinished, this, [this, game](int code) {
        runner.clear();
        game->deleteLater();
        setPhase(Phase::Idle);
        emit statusChanged(code == 0 ? tr("游戏已退出。") : tr("游戏已退出，退出码：%1。请查看日志。").arg(code));
        emit finished(code);
    });
    setPhase(Phase::Running);
    emit statusChanged(tr("正在运行游戏…"));
    game->launch();
}

void OfflineLaunchController::stop() {
    if (resolution) {
        delete resolution.data();
        resolution.clear();
        setPhase(Phase::Idle);
        emit statusChanged(tr("已取消启动；已提交的安装任务继续完成。"));
        emit finished(-1);
    } else if (preparation) {
        preparation->cancelled = true;
        setPhase(Phase::Stopping);
        emit statusChanged(tr("正在取消启动，等待文件检查结束…"));
    } else if (runner) {
        setPhase(Phase::Stopping);
        emit statusChanged(tr("已请求停止，等待游戏退出…"));
        runner->terminate();
    }
}
