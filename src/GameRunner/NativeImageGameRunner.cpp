#include "GameRunner/NativeImageGameRunner.hpp"
#include "GameRunner/JniProcessGameRunner.hpp"
#include "GameRunner/JvmGameRunner.hpp"
#include "NativeImagePlan_p.hpp"
#include <QCoreApplication>
#include <QFutureWatcher>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLibrary>
#include <QPointer>
#include <QtConcurrentRun>
#include <cstdio>
#include <cstring>
#ifdef Q_OS_WIN
#include <windows.h>
#else
#include <signal.h>
#endif

namespace {
constexpr char hostFlag[] = "--native-image-worker";
constexpr int maxBytes = 16 * 1024 * 1024;
}

bool NativeImageGameRunner::isHost(int argc, char **argv) {
    return argc == 2 && std::strcmp(argv[1], hostFlag) == 0;
}

int NativeImageGameRunner::runHost(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    // 只在独立宿主中加载。共享库可直接退出进程，不能装入 GUI，也不再次创建 JVM。
    QByteArray bytes;
    char buffer[8192];
    do {
        if (!std::fgets(buffer, sizeof buffer, stdin)) return 2;
        bytes += buffer;
        if (bytes.size() > maxBytes) return 2;
    } while (!bytes.endsWith('\n'));
    const auto args = QJsonDocument::fromJson(bytes).array();
    if (args.isEmpty() || !QDir::isAbsolutePath(args.first().toString())) return 2;
    QList<QByteArray> storage;
    for (const auto &arg : args) {
        if (!arg.isString() || arg.toString().contains(QChar::Null)) return 2;
        storage.append(arg.toString().toUtf8());
    }
    QLibrary library(args.first().toString());
    library.setLoadHints(QLibrary::ResolveAllSymbolsHint | QLibrary::PreventUnloadHint);
    // native-image --shared <主类> 生成的头文件中声明 int run_main(int, char **)。
    const auto run = reinterpret_cast<int (*)(int, char **)>(library.resolve("run_main"));
    if (!run) {
        std::fprintf(stderr, "Native Image: run_main: %s\n", qPrintable(library.errorString()));
        return 1;
    }
    QList<char *> pointers;
    for (auto &arg : storage) pointers.append(arg.data());
    pointers.append(nullptr);
    return run(static_cast<int>(storage.size()), pointers.data());
}

NativeImageGameRunner::NativeImageGameRunner(AppContext &context, DotMinecraft &directory,
        Instance &instance, const LaunchPlan &snapshot, std::shared_ptr<NativeImagePlan> prepared, QObject *parent)
    : AbstractGameRunner(context, directory, instance, parent), plan(snapshot), image(std::move(prepared)) {
    process.setProcessChannelMode(QProcess::MergedChannels);
    killTimer.setSingleShot(true);
    connect(&killTimer, &QTimer::timeout, this, &NativeImageGameRunner::killProcess);
    connect(&process, &QProcess::started, this, [this] {
#ifdef Q_OS_WIN
        // 将编译驱动及其后续子进程放入同一个 Job，取消时一并回收。
        if (image->firstLaunch()) {
            const auto child = OpenProcess(PROCESS_SET_QUOTA | PROCESS_TERMINATE, FALSE, DWORD(process.processId()));
            if (child) {
                compilerJob = CreateJobObjectW(nullptr, nullptr);
                if (compilerJob && !AssignProcessToJobObject(compilerJob, child)) {
                    CloseHandle(compilerJob);
                    compilerJob = nullptr;
                }
                CloseHandle(child);
            }
        }
#endif
        if (stopping) killProcess();
        if (!image->firstLaunch()) emit processStarted(process.processId());
    });
    connect(&process, &QProcess::readyReadStandardOutput, this, [this] {
        emit sendLog(process.readAllStandardOutput());
    });
    connect(&process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            finish(-1, tr("无法启动 Native Image 进程：%1").arg(process.errorString()));
    });
    connect(&process, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
        killTimer.stop();
        QPointer guard(this);
        const auto logs = process.readAllStandardOutput();
        if (!logs.isEmpty()) emit sendLog(logs);
        if (!guard || !image) return;
        if (status != QProcess::NormalExit) code = -1;
        if (stopping || !image->firstLaunch()) finish(code);
        else if (code != 0) finish(code, tr("Native Image 构建失败，请查看游戏日志。"));
        else verify();
    });
}

NativeImageGameRunner::~NativeImageGameRunner() {
    disconnect(&process, nullptr, this, nullptr);
    killProcess();
#ifdef Q_OS_WIN
    if (compilerJob) CloseHandle(compilerJob);
#endif
    if (training) {
        disconnect(training, nullptr, this, nullptr);
        delete training;
    }
}

void NativeImageGameRunner::launch() {
    if (started || !image) return;
    started = true;
    if (stopping) return finish(-1);
    if (!image->firstLaunch()) return runImage();
    if (image->embedded)
        training = new JniProcessGameRunner(appContext, dotMinecraft, instance, plan, this);
    else
        training = new JvmGameRunner(appContext, dotMinecraft, instance, plan, this);
    connect(training, &AbstractGameRunner::processStarted, this, &AbstractGameRunner::processStarted);
    connect(training, &AbstractGameRunner::sendLog, this, &AbstractGameRunner::sendLog);
    connect(training, &AbstractGameRunner::streamFinished, this, [this](int code) {
        training->deleteLater();
        training = nullptr;
        if (stopping || code != 0) return finish(code);
        compile();
    });
    training->launch();
}

void NativeImageGameRunner::compile() {
    const auto args = image->compilerArguments();
    if (!args) return finish(-1, args.error());
    QPointer guard(this);
    emit building();
    if (!guard) return;
    if (stopping) return finish(-1);
    process.setWorkingDirectory(image->staging->path());
#ifdef Q_OS_UNIX
    // native-image 驱动还会启动 Java 和 C 编译器，用单独会话限定取消范围。
    process.setUnixProcessParameters(QProcess::UnixProcessFlag::CreateNewSession);
#endif
    process.start(image->compiler, *args);
}

void NativeImageGameRunner::verify() {
    using Result = std::expected<QByteArray, QString>;
    auto *watch = new QFutureWatcher<Result>(this);
    connect(watch, &QFutureWatcher<Result>::finished, this, [this, watch] {
        const auto result = watch->result();
        if (stopping) return finish(-1);
        if (!result) return finish(-1, result.error());
        if (!image->publish(*result)) return finish(-1, tr("无法保存原生镜像清单。"));
        finish(0);
    });
    watch->setFuture(QtConcurrent::run([snapshot = image] { return snapshot->verifyBuild(); }));
}

void NativeImageGameRunner::runImage() {
    QStringList args = plan.jvmArguments + plan.gameArguments;
    for (const auto &arg : args)
        if (arg.contains(QChar::Null)) return finish(-1, tr("原生启动参数中含有空字符。"));
    process.setWorkingDirectory(plan.workingDirectory.absolutePath());
    if (!image->embedded) {
        process.start(image->program, args);
        return;
    }
    // 宿主的命令行不携带账号数据。argv[0] 与原生可执行程序一样由入口消费。
    args.prepend(image->program);
    const auto bytes = QJsonDocument(QJsonArray::fromStringList(args)).toJson(QJsonDocument::Compact) + '\n';
    if (bytes.size() > maxBytes) return finish(-1, tr("原生宿主启动参数超过 16 MiB。"));
    QPointer guard(this);
    process.start(QCoreApplication::applicationFilePath(), {QString::fromLatin1(hostFlag)});
    if (!guard || !image) return;
    if (process.write(bytes) != bytes.size()) killProcess();
    process.closeWriteChannel();
}

void NativeImageGameRunner::killProcess() {
    if (process.state() == QProcess::NotRunning) return;
#ifdef Q_OS_WIN
    if (compilerJob) TerminateJobObject(compilerJob, 1);
#else
    if (image && image->firstLaunch() && process.processId() > 1)
        ::kill(-static_cast<pid_t>(process.processId()), SIGKILL);
#endif
    process.kill();
}

void NativeImageGameRunner::terminate() {
    if (!image || stopping) return;
    stopping = true;
    if (training) training->terminate();
    else if (process.state() != QProcess::NotRunning) {
        if (image->firstLaunch()) killProcess();
        else {
            process.terminate();
            killTimer.start(3000);
        }
    }
}

void NativeImageGameRunner::finish(int code, const QString &error) {
    if (!image) return;
    killTimer.stop();
    image.reset();
    QPointer guard(this);
    if (!stopping && !error.isEmpty()) emit failed(error, {});
    if (guard) emit streamFinished(stopping ? -1 : code);
}
