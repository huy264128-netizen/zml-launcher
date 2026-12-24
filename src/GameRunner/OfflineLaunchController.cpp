#include "GameRunner/OfflineLaunchController.hpp"
#include "AppContext/AppContext.hpp"
#include "AppContext/JvmScanner.hpp"
#include "GameRunner/JniProcessGameRunner.hpp"
#include "GameRunner/JvmGameRunner.hpp"
#include "GameRunner/NativeImageGameRunner.hpp"
#include "NativeImagePlan_p.hpp"

#include <QMutex>
#include <QMetaMethod>
#include <QMutexLocker>
#include <QThread>
#include <atomic>
#include <optional>

struct OfflinePreparation {
    QMutex mutex;
    std::optional<std::expected<LaunchPlan, VersionError>> result;
    LaunchAccount account;
    bool retried = false;
    std::atomic_bool cancelled{false};
    std::shared_ptr<DotMinecraft> minecraft;
    std::shared_ptr<Instance> instance;
    std::shared_ptr<NativeImagePlan> image;
    std::optional<GraalVMSearch> graal;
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
    if (phase == Phase::Idle) modLock.reset();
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
    auto lock = InstanceModLock::acquire(instance.directory);
    if (!lock) {
        emit failed(lock.error(), instance.directory.path());
        emit finished(-1);
        return;
    }
    modLock = std::move(*lock);
    startPrepared(minecraft, instance, *account, backend, context.settings.useGraalVM);
}

void OfflineLaunchController::startPrepared(const DotMinecraft &minecraft, const Instance &instance,
                                           const LaunchAccount &account, Backend backend, bool useGraalVM, bool retried) {
    auto job = std::make_shared<OfflinePreparation>();
    job->minecraft = std::make_shared<DotMinecraft>(minecraft);
    job->instance = std::make_shared<Instance>(instance);
    if (useGraalVM) {
        job->graal.emplace(context, instance.selectedJvm);
    } else if (job->instance->selectedJvm.isEmpty() && instance.usingVersion) {
        const int minimum = std::max(8, instance.usingVersion->requiredJavaMajorVersion());
        if (context.jvmList.isEmpty() && context.settings.scanJavaOnStartup) context.scanJvm();
        const auto runtime = context.findCompatibleJvm(minimum);
        if (!runtime) {
            setPhase(Phase::Idle);
            emit failed(tr("没有找到与本机架构兼容的 Java %1 或更高版本。请在全局设置中添加 Java。").arg(minimum), {});
            emit finished(-1);
            return;
        }
        job->instance->selectedJvm = runtime->path.absolutePath();
    }
    job->backend = backend;
    job->account = account;
    job->retried = retried;
    preparation = job;
    setPhase(Phase::Preparing);
    emit statusChanged(useGraalVM ? tr("正在检查游戏文件和 GraalVM 原生镜像…") : tr("正在检查游戏文件并准备启动…"));
    auto *thread = QThread::create([job, profile = context.launcherProfileDir] {
        // generateBootArg 只消费已有版本快照，不在此线程重新关联版本或读取上下文。
        auto result = job->instance->generateBootArg(job->account, job->graal ? LaunchTarget::NativeImage : LaunchTarget::Jvm);
        if (result && !job->cancelled && job->graal) {
            auto image = NativeImagePlan::prepare(*result, job->backend, profile, *job->instance->usingVersion, *job->graal);
            if (image) job->image = std::move(*image);
            else result = std::unexpected(image.error());
        }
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
        job->image.reset();
        setPhase(Phase::Idle);
        emit statusChanged(tr("已取消启动准备。"));
        emit finished(-1);
        return;
    }
    if (!job->account.isVerified()) {
        // 刷新后会重新准备。先释放当前镜像锁，避免同步刷新时锁住自己。
        job->image.reset();
        // 安装、解压或校验期间恰好过期。丢弃已组装的旧参数，保留原实例及本次加入的服务器。
        if (!job->retried && isSignalConnected(QMetaMethod::fromSignal(&OfflineLaunchController::refreshRequired))) {
            preparation = job;
            setPhase(Phase::Refreshing);
            if (preparation == job) emit refreshRequired(job->account.uuid);
            return;
        }
        setPhase(Phase::Idle);
        emit failed(tr("准备期间登录已过期，请重新登录。"), {});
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
    const auto &plan = result->value();
    AbstractGameRunner *game;
    const bool nativeRun = job->image && !job->image->staging;
    const bool build = job->image && job->image->staging;
    QString nativeLog;
    if (job->image) {
        nativeLog = build ? tr("[ZML] %1将用 GraalVM 采集并构建。\n").arg(job->image->buildReason)
                          : tr("[ZML] 原生镜像校验通过，直接运行。\n");
        auto *native = new NativeImageGameRunner(context, *job->minecraft, *job->instance, plan,
                                                 std::move(job->image), this);
        connect(native, &NativeImageGameRunner::failed, this, &OfflineLaunchController::failed);
        connect(native, &NativeImageGameRunner::building, this, [this] {
            setPhase(Phase::Building);
            emit statusChanged(tr("采集完成，正在编译原生镜像…"));
            emit sendLog(tr("\n[ZML] 正在构建 GraalVM Native Image…\n").toUtf8());
        });
        game = native;
    } else if (job->backend == Backend::Jni) {
        auto *jni = new JniProcessGameRunner(context, *job->minecraft, *job->instance, plan, this);
        connect(jni, &JniProcessGameRunner::metricsUpdated, this, &OfflineLaunchController::metricsUpdated);
        connect(jni, &JniProcessGameRunner::threadSnapshotReady, this, &OfflineLaunchController::threadSnapshotReady);
        game = jni;
    } else
        game = new JvmGameRunner(context, *job->minecraft, *job->instance, plan, this);
    runner = game;
    // 即使下次启动替换快照或 controller 正在析构，也保持引用对象有效到 Runner 销毁。
    connect(game, &QObject::destroyed,
            [minecraft = job->minecraft, instance = job->instance] {});
    connect(game, &AbstractGameRunner::sendLog, this, &OfflineLaunchController::sendLog);
    connect(game, &AbstractGameRunner::streamFinished, this, [this, game, build](int code) {
        runner.clear();
        game->deleteLater();
        const bool stopped = currentPhase == Phase::Stopping;
        setPhase(Phase::Idle);
        if (build && stopped) emit statusChanged(tr("已取消采集或原生构建。"));
        else if (build && code == 0) emit statusChanged(tr("原生镜像已生成，下次启动将自动复用。"));
        else if (build) emit statusChanged(tr("采集或原生构建失败，退出码：%1。请查看日志。").arg(code));
        else emit statusChanged(code == 0 ? tr("游戏已退出。") : tr("游戏已退出，退出码：%1。请查看日志。").arg(code));
        emit finished(code);
    });
    setPhase(Phase::Running);
    emit statusChanged(build ? tr("正在用 GraalVM 采集，正常退出游戏后将开始构建…")
                             : nativeRun ? tr("正在运行原生镜像…") : tr("正在运行游戏…"));
    if (!nativeLog.isEmpty()) emit sendLog(nativeLog.toUtf8());
    game->launch();
}

bool OfflineLaunchController::runtimeMonitorActive() const {
    return currentPhase == Phase::Running && qobject_cast<JniProcessGameRunner *>(runner.data());
}

bool OfflineLaunchController::requestThreadSnapshot() {
    auto *jni = qobject_cast<JniProcessGameRunner *>(runner.data());
    return currentPhase == Phase::Running && jni && jni->requestThreadSnapshot();
}

void OfflineLaunchController::resumeAfterRefresh(const Profile &profile) {
    if (currentPhase != Phase::Refreshing || !preparation) return;
    const auto account = profile.launchAccount();
    if (!account || !account->isVerified() || account->uuid != preparation->account.uuid) {
        failRefresh(tr("重新验证的账号与启动账号不匹配或会话无效，已取消启动。"));
        return;
    }
    const auto snapshot = std::move(preparation);
    startPrepared(*snapshot->minecraft, *snapshot->instance, *account, snapshot->backend, snapshot->graal.has_value(), true);
}

void OfflineLaunchController::failRefresh(const QString &message) {
    if (currentPhase != Phase::Refreshing) return;
    preparation.reset();
    setPhase(Phase::Idle);
    emit failed(message, {});
    emit finished(-1);
}

void OfflineLaunchController::stop() {
    if (currentPhase == Phase::Refreshing) {
        preparation.reset();
        setPhase(Phase::Idle);
        emit statusChanged(tr("已取消登录刷新及后续启动。"));
        emit finished(-1);
        return;
    }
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
        const bool compiling = currentPhase == Phase::Building;
        setPhase(Phase::Stopping);
        emit statusChanged(compiling ? tr("正在取消原生构建…") : tr("已请求停止，等待游戏退出…"));
        runner->terminate();
    }
}
