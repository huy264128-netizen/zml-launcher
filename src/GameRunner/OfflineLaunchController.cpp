#include "GameRunner/OfflineLaunchController.hpp"
#include "AppContext/AppContext.hpp"
#include "AppContext/JvmScanner.hpp"
#include "JavaRuntime/JavaRuntimeInstaller.hpp"
#include "GameRunner/JniGameRunner.hpp"
#include "GameRunner/JniProcessGameRunner.hpp"
#include "GameRunner/JvmGameRunner.hpp"
#include "GameRunner/NativeImageGameRunner.hpp"
#include "NativeImagePlan_p.hpp"

#include <QDateTime>
#include <QJsonArray>
#include <QLockFile>
#include <QMutex>
#include <QMetaMethod>
#include <QMutexLocker>
#include <QThread>
#include <atomic>
#include <optional>

namespace {
// stdout/stderr 的一次读取并不保证包含完整令牌。仅保留可能跨块的前缀，
// 其余字节原样交给每个会话自己的 UTF-8 解码器，不缓存整行或命令行。
class LaunchLogFilter {
public:
    explicit LaunchLogFilter(const QStringList &values) {
        for (const auto &value : values)
            if (!value.isEmpty()) tokens.append(value.toUtf8());
    }

    QByteArray append(const QByteArray &chunk) {
        auto bytes = std::exchange(prefix, QByteArray{});
        bytes += chunk;
        for (const auto &token : tokens) bytes.replace(token, "[redacted]");
        auto keep = bytes.size();
        for (const auto &token : tokens) {
            const auto start = std::max<qsizetype>(0, bytes.size() - token.size() + 1);
            for (auto i = bytes.indexOf(token.front(), start); i >= 0 && i < keep;
                 i = bytes.indexOf(token.front(), i + 1)) {
                if (QByteArrayView(token).startsWith(QByteArrayView(bytes).sliced(i))) {
                    keep = i;
                    break;
                }
            }
        }
        prefix = bytes.mid(keep);
        bytes.truncate(keep);
        return bytes;
    }

    QByteArray finish() {
        tokens.clear();
        return std::exchange(prefix, QByteArray{});
    }

private:
    QList<QByteArray> tokens;
    QByteArray prefix;
};

// Java 代码可以自行设置线程名。快照也会交给诊断工具，须在发出信号前过滤文本字段。
QJsonObject filteredSnapshot(QJsonObject snapshot, const QString &token) {
    if (token.isEmpty() || !snapshot.contains("threads")) return snapshot;
    auto threads = snapshot.value("threads").toArray();
    for (qsizetype i = 0; i < threads.size(); ++i) {
        auto thread = threads.at(i).toObject();
        auto name = thread.value("name").toString();
        if (name.contains(token)) thread.insert("name", name.replace(token, "[redacted]"));
        auto frames = thread.value("frames").toArray();
        for (qsizetype j = 0; j < frames.size(); ++j) {
            auto frame = frames.at(j).toString();
            if (frame.contains(token)) frames[j] = frame.replace(token, "[redacted]");
        }
        thread.insert("frames", frames);
        threads[i] = thread;
    }
    snapshot.insert("threads", threads);
    return snapshot;
}
}

struct OfflinePreparation {
    // 页面在校验过程中关闭时，线程仍持有目录租约，结束前不能被另一个写入者抢占。
    InstanceModLock::Ptr modLock;
    std::shared_ptr<QLockFile> sharedFiles;
    QMutex mutex;
    std::optional<std::expected<LaunchPlan, VersionError>> result;
    LaunchAccount account;
    bool retried = false;
    std::atomic_bool cancelled{false};
    std::shared_ptr<DotMinecraft> minecraft;
    std::shared_ptr<Instance> instance;
    std::shared_ptr<NativeImagePlan> image;
    std::optional<GraalVMSearch> graal;
    std::optional<zml::java::Target> fallbackJava;
    OfflineLaunchController::Backend backend;
};

OfflineLaunchController::OfflineLaunchController(AppContext &context, QObject *parent)
    : QObject(parent), context(context) {}

OfflineLaunchController::~OfflineLaunchController() {
    if (preparation)
        preparation->cancelled = true;
    if (runner) {
        disconnect(runner, nullptr, this, nullptr);
        runner->terminate();
        delete runner.data();
    }
    // 准备线程只持有快照和共享结果，不访问 controller、GUI 或 AppContext。
}

void OfflineLaunchController::setPhase(Phase phase) {
    currentPhase = phase;
    if (phase == Phase::Idle) {
        modLock.reset();
        verifyDirectories = {};
    }
    // 等待用户确认 Java 或重新登录时不占用整个游戏根。续跑由管理器重新调度并加锁。
    if (phase == Phase::Idle || phase == Phase::Running || phase == Phase::InstallingJava ||
        phase == Phase::Refreshing) sharedFiles.reset();
    emit phaseChanged(phase);
}

void OfflineLaunchController::start(const DotMinecraft &minecraft, const Instance &instance,
                                     const Profile &profile, Backend backend) {
    if (isBusy()) {
        emit sendLog(tr("已有游戏启动任务正在进行。\n").toUtf8());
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
    startPrepared(minecraft, instance, *account, backend);
}

void OfflineLaunchController::startPrepared(const DotMinecraft &minecraft, const Instance &instance,
                                           const LaunchAccount &account, Backend backend, bool retried) {
#ifdef ZML_SANDBOX
    const bool supportsSandbox = !instance.useGraalVM && !hostJniHere;
#else
    constexpr bool supportsSandbox = false;
#endif
    if (instance.useSandbox && !supportsSandbox) {
        setPhase(Phase::Idle);
        emit failed(tr("此启动方式或构建不支持沙盒，已停止启动。"), {});
        emit finished(-1);
        return;
    }
    auto job = std::make_shared<OfflinePreparation>();
    job->minecraft = std::make_shared<DotMinecraft>(minecraft);
    job->instance = std::make_shared<Instance>(instance);
    job->backend = backend;
    job->account = account;
    job->retried = retried;
    if (instance.useGraalVM) {
        job->graal.emplace(context, instance.selectedJvm);
    } else if (job->instance->selectedJvm.isEmpty() && instance.usingVersion) {
        const auto requirement = instance.usingVersion->javaRequirement();
        if (context.jvmList.isEmpty() && context.settings.scanJavaOnStartup) context.scanJvm();
        const auto runtime = context.findCompatibleJvm(requirement);
        if ((!runtime || zml::java::updateDue(context, *runtime)) &&
            isSignalConnected(QMetaMethod::fromSignal(&OfflineLaunchController::javaRequired))) {
            int major = runtime ? JvmScanner::parseMajorVersion(runtime->version) : requirement.first();
            if (!runtime && requirement.exact()) {
                const auto target = zml::java::targetFor(context, requirement);
                if (!target) {
                    setPhase(Phase::Idle);
                    emit failed(target.error(), {});
                    emit finished(-1);
                    return;
                }
                major = target->major;
            }
            preparation = job;
            setPhase(Phase::InstallingJava);
            if (preparation == job)
                emit statusChanged(runtime ? tr("正在检查托管 Java 更新…") : tr("此实例需要 Java %1。").arg(requirement.label()));
            if (preparation == job)
                emit javaRequired(major, runtime.has_value());
            return;
        }
        if (!runtime) {
            setPhase(Phase::Idle);
            emit failed(tr("未找到适合本机架构的 Java %1。请在“设置 → Java 运行时”中添加。").arg(requirement.label()), {});
            emit finished(-1);
            return;
        }
        job->instance->selectedJvm = runtime->path.absolutePath();
    }
    beginPreparation(job);
}

void OfflineLaunchController::resumeAfterJava(const QString &error) {
    if (currentPhase != Phase::InstallingJava || !preparation) return;
    const auto job = std::move(preparation);
    const auto runtime = context.findCompatibleJvm(job->instance->usingVersion->javaRequirement());
    if (runtime && !error.isEmpty()) {
        const auto target = zml::java::targetFor(context, JvmScanner::parseMajorVersion(runtime->version));
        if (target) job->fallbackJava = *target;
    }
    if (!runtime || (!error.isEmpty() && !job->fallbackJava)) {
        setPhase(Phase::Idle);
        emit failed(error.isEmpty() ? tr("未找到兼容的 Java。请在「设置 → Java 运行时」安装，或在「启动设置」指定安装目录。") : error, {});
        emit finished(-1);
        return;
    }
    job->instance->selectedJvm = runtime->path.absolutePath();
    if (!error.isEmpty()) emit sendLog(tr("[ZML] Java 更新失败，正在校验已有版本。%1\n").arg(error).toUtf8());
    beginPreparation(job);
}

void OfflineLaunchController::beginPreparation(const std::shared_ptr<OfflinePreparation> &job) {
    preparation = job;
    job->modLock = modLock;
    job->sharedFiles = sharedFiles;
    setPhase(Phase::Preparing);
    if (!job->cancelled) emit statusChanged(job->graal ? tr("正在检查游戏文件和 GraalVM 原生镜像…") : tr("正在检查游戏文件并准备启动…"));
    auto *thread = QThread::create([job, profile = context.launcherProfileDir] {
        if (job->fallbackJava && !zml::java::verifyInstalled(QDir(job->instance->selectedJvm),
                                                            *job->fallbackJava, job->cancelled)) {
            QMutexLocker lock(&job->mutex);
            job->result.emplace(std::unexpected(VersionError{VersionErrorCode::InvalidContext,
                job->instance->selectedJvm, tr("已安装的 Java 未通过校验。请在「设置 → Java 运行时」点击「安装或更新」，完成后重试。")}));
            return;
        }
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
    job->modLock.reset();
    job->sharedFiles.reset();
    if (job->cancelled) {
        job->image.reset();
        setPhase(Phase::Idle);
        emit statusChanged(tr("已取消启动准备。"));
        emit finished(-1);
        return;
    }
    if (!modLock || !modLock->covers(job->instance->directory) ||
        (verifyDirectories && !verifyDirectories())) {
        job->image.reset();
        setPhase(Phase::Idle);
        emit failed(tr("准备期间实例运行目录已改变，请重新加载。"), job->instance->directory.path());
        emit finished(-1);
        return;
    }
    if (!job->account.isVerified()) {
        // 刷新后会重新准备。先释放当前镜像锁，避免同步刷新时锁住自己。
        job->image.reset();
        // 安装、解压或校验期间恰好过期。丢弃已组装的旧参数，保留原实例及本次加入的服务器。
        const bool fallbackFailed = job->fallbackJava && (!result || !*result);
        if (!job->retried && !fallbackFailed &&
            isSignalConnected(QMetaMethod::fromSignal(&OfflineLaunchController::refreshRequired))) {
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
    auto plan = result->value();
    QStringList redactions{job->account.accessToken};
#ifdef ZML_SANDBOX
    if (job->instance->useSandbox) {
        if (auto prepared = prepareSandbox(plan, context, *job->instance, job->account, redactions); !prepared) {
            setPhase(Phase::Idle);
            emit failed(tr("沙盒准备失败。%1").arg(prepared.error()), {});
            emit finished(-1);
            return;
        }
        emit statusChanged(tr("正在沙盒内启动游戏…"));
    }
#endif
    AbstractGameRunner *game;
    const bool build = job->image && job->image->firstLaunch();
    const bool nativeRun = job->image && !build;
    QString nativeLog;
    if (job->image) {
        nativeLog = build ? tr("[ZML] %1自动进入首次启动模式，使用 GraalVM 采集并构建。\n").arg(job->image->buildReason)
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
    } else if (job->backend == Backend::Jni && hostJniHere) {
        game = new JniGameRunner(context, *job->minecraft, *job->instance, plan, this);
    } else if (job->backend == Backend::Jni) {
        auto *jni = new JniProcessGameRunner(context, *job->minecraft, *job->instance, plan, this);
        connect(jni, &JniProcessGameRunner::metricsUpdated, this, &OfflineLaunchController::metricsUpdated);
        connect(jni, &JniProcessGameRunner::threadSnapshotReady, this,
                [this, redactions](QJsonObject snapshot) {
            for (const auto &token : redactions) snapshot = filteredSnapshot(std::move(snapshot), token);
            emit threadSnapshotReady(snapshot);
        });
        game = jni;
    } else
        game = new JvmGameRunner(context, *job->minecraft, *job->instance, plan, this);
    runner = game;
    // 即使下次启动替换快照或 controller 正在析构，也保持引用对象有效到 Runner 销毁。
    connect(game, &QObject::destroyed,
            [minecraft = job->minecraft, instance = job->instance] {});
    connect(game, &AbstractGameRunner::processStarted, this, [this, nativeRun, instance = job->instance](qint64 pid) {
        processStartMs = QDateTime::currentMSecsSinceEpoch();
        if (pid > 0) instance->recordOpened(processStartMs);
        nativeStarted = nativeRun;
        emit processStarted(pid);
    });
    auto filter = std::make_shared<LaunchLogFilter>(redactions);
    connect(game, &AbstractGameRunner::sendLog, this, [this, filter](const QByteArray &bytes) {
        const auto safe = filter->append(bytes);
        if (!safe.isEmpty()) emit sendLog(safe);
    });
    auto finish = [this, game, build, filter](int code) {
        if (runner != game) return;
        const auto tail = filter->finish();
        if (!tail.isEmpty()) emit sendLog(tail);
        runner.clear();
        game->deleteLater();
        const bool stopped = currentPhase == Phase::Stopping;
        setPhase(Phase::Idle);
        if (build && stopped) emit statusChanged(tr("已取消采集或原生构建。"));
        else if (stopped) emit statusChanged(tr("游戏已停止。"));
        else if (build && code == 0) emit statusChanged(tr("原生镜像已生成，下次启动将自动复用。"));
        else if (build) emit statusChanged(tr("采集或原生构建失败，退出码：%1。请查看日志。").arg(code));
        else emit statusChanged(code == 0 ? tr("游戏已退出。") : tr("游戏已退出，退出码：%1。请查看日志。").arg(code));
        emit finished(code);
    };
    connect(game, &AbstractGameRunner::streamFinished, this, finish);
    setPhase(Phase::Running);
    if (currentPhase == Phase::Running) emit statusChanged(build ? tr("首次启动模式：正在用 GraalVM 采集，正常退出游戏后将开始构建…")
                             : nativeRun ? tr("正在运行原生镜像…")
                             : plan.sandbox ? tr("正在沙盒内运行游戏…") : tr("正在运行游戏…"));
    if (!nativeLog.isEmpty()) emit sendLog(nativeLog.toUtf8());
    // phaseChanged/statusChanged 的同步接收者可能已取消，未启动的 runner 无法自行发出结束信号。
    if (currentPhase == Phase::Stopping) finish(-1);
    else game->launch();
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
    resumeVerified(*account);
}

void OfflineLaunchController::resumeVerified(const LaunchAccount &account) {
    if (currentPhase != Phase::Refreshing || !preparation) return;
    if (!account.isVerified() || account.uuid != preparation->account.uuid) {
        failRefresh(tr("原账号验证失败，请重新登录。"));
        return;
    }
    const auto snapshot = std::move(preparation);
    startPrepared(*snapshot->minecraft, *snapshot->instance, account, snapshot->backend, true);
}

void OfflineLaunchController::failRefresh(const QString &message) {
    if (currentPhase != Phase::Refreshing) return;
    preparation.reset();
    setPhase(Phase::Idle);
    emit failed(message, {});
    emit finished(-1);
}

void OfflineLaunchController::stop() {
    if (currentPhase == Phase::Stopping) return;
    if (currentPhase == Phase::InstallingJava) {
        preparation.reset();
        setPhase(Phase::Idle);
        emit statusChanged(tr("已取消 Java 安装及后续启动。"));
        emit finished(-1);
        return;
    }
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
        emit statusChanged(tr("已取消启动。已开始的安装任务会继续运行。"));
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
