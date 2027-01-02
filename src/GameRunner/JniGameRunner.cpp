#include "GameRunner/JniGameRunner.hpp"
#include "ZmlJniBootstrapBytes.hpp"
#include "JvmtiSnapshot_p.hpp"
#include <QCoreApplication>
#include <QJsonDocument>
#include <QJsonObject>

#include <QFileInfo>
#include <QLibrary>
#include <QMutex>
#include <QMutexLocker>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <limits>
#include <vector>
#include <jni.h>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

struct JniGameRunnerState {
    static constexpr qint64 noExitRequest = std::numeric_limits<qint64>::min();
    QMutex mutex;
    QByteArray output;
    QByteArray metrics, snapshot;
    bool monitor = false;
    jvmtiEnv *tools = nullptr;
    std::atomic_bool snapshotRequested{false};
    std::atomic_bool stopRequested{false};
    std::atomic<qint64> requestedExit{noExitRequest};
    std::atomic<jthrowable> exitSignal{nullptr}; // 全局 JNI 引用，直到 JVM 销毁才释放。
    bool done = false;
    int exitCode = -1;

    void log(const QByteArray &bytes) {
        QMutexLocker lock(&mutex);
        output += bytes;
        // GUI 未处理事件时也不无限积累日志。
        constexpr qsizetype maximum = 1024 * 1024;
        if (output.size() > maximum)
            output = QByteArrayLiteral("[JNI log buffer truncated]\n") + output.right(maximum);
    }
    void complete(int code) {
        QMutexLocker lock(&mutex);
        exitCode = code;
        done = true;
    }
};

namespace {
// JVM 销毁后不能可靠重建；跨所有 runner 保留创建权。
std::atomic_bool vmClaimed{false};
// 进程退出时 Java 线程可能仍在回调；不在 C++ 静态析构阶段释放回调入口。
auto &callbackState = *new std::atomic<std::shared_ptr<JniGameRunnerState>>;

void JNICALL writeBytes(JNIEnv *env, jclass, jbyteArray bytes, jint offset, jint length) {
    const auto state = callbackState.load();
    if (!state || !bytes || offset < 0 || length <= 0)
        return;
    if (offset > env->GetArrayLength(bytes) - length)
        return;
    QByteArray output(length, Qt::Uninitialized);
    env->GetByteArrayRegion(bytes, offset, length, reinterpret_cast<jbyte *>(output.data()));
    if (!env->ExceptionCheck())
        state->log(output);
}

void JNICALL publishMetrics(JNIEnv *, jclass, jlong uptime, jlong used, jlong committed,
        jlong maximum, jlong nonHeap, jlong threads, jlong classes, jlong count, jlong millis) {
    const auto state = callbackState.load();
    if (!state) return;
    const QJsonObject metrics{{"uptimeMs", qint64(uptime)}, {"heapUsed", qint64(used)}, {"heapCommitted", qint64(committed)},
        {"heapMax", qint64(maximum)}, {"nonHeapUsed", qint64(nonHeap)}, {"threads", qint64(threads)}, {"loadedClasses", qint64(classes)},
        {"gcCount", qint64(count)}, {"gcTimeMs", qint64(millis)}, {"jvmti", state->tools != nullptr}};
    auto data = QJsonDocument(metrics).toJson(QJsonDocument::Compact);
    QMutexLocker lock(&state->mutex);
    state->metrics.swap(data);
}

void JNICALL pollSnapshot(JNIEnv *env, jclass) {
    const auto state = callbackState.load();
    if (!state || !state->snapshotRequested.exchange(false)) return;
    // JVM 安全点及符号解析期间不持有日志锁。
    auto data = zml::jni::captureThreads(env, state->tools);
    QMutexLocker lock(&state->mutex);
    state->snapshot.swap(data);
}

jboolean JNICALL stopRequested(JNIEnv *, jclass) {
    const auto state = callbackState.load();
    return state && state->stopRequested.load() ? JNI_TRUE : JNI_FALSE;
}

jboolean JNICALL exitRequested(JNIEnv *, jclass) {
    const auto state = callbackState.load();
    return state && state->requestedExit.load() != JniGameRunnerState::noExitRequest ? JNI_TRUE : JNI_FALSE;
}

// 拦在 JVM_Halt/before_exit 之前；不能用 C++ 异常跨越 JVM 调用栈。
void JNICALL interceptJavaExit(JNIEnv *env, jclass, jint code) {
    const auto state = callbackState.load();
    if (!state || !state->exitSignal.load()) {
        // 缺少绑定状态时也不调用原始 halt，保守地以 Java 异常终止调用。
        if (const auto error = env->FindClass("java/lang/IllegalStateException"))
            env->ThrowNew(error, "JNI exit guard is unavailable");
        return;
    }
    qint64 expected = JniGameRunnerState::noExitRequest;
    if (state->requestedExit.compare_exchange_strong(expected, code))
        state->log(QStringLiteral("JNI: intercepted Java exit request (code %1).\n").arg(code).toUtf8());
    state->stopRequested = true;
    // 设置 Java pending exception 后返回，让 JVM 解开 Java 栈及其监视器。
    env->Throw(state->exitSignal.load());
}

bool installExitGuard(JNIEnv *env, const std::shared_ptr<JniGameRunnerState> &state) {
    const auto shutdown = env->FindClass("java/lang/Shutdown");
    if (!shutdown || env->ExceptionCheck()) return false;
    const auto halt = env->GetStaticMethodID(shutdown, "halt0", "(I)V");
    if (!halt || env->ExceptionCheck()) return false;
    const auto type = env->FindClass("java/lang/ThreadDeath");
    if (!type || env->ExceptionCheck()) return false;
    const auto constructor = env->GetMethodID(type, "<init>", "()V");
    if (!constructor || env->ExceptionCheck()) return false;
    const auto signal = env->NewObject(type, constructor);
    if (!signal || env->ExceptionCheck()) return false;
    const auto global = static_cast<jthrowable>(env->NewGlobalRef(signal));
    if (!global || env->ExceptionCheck()) return false;
    state->exitSignal.store(global);
    JNINativeMethod method{const_cast<char *>("halt0"), const_cast<char *>("(I)V"),
                           reinterpret_cast<void *>(&interceptJavaExit)};
    if (env->RegisterNatives(shutdown, &method, 1) != JNI_OK || env->ExceptionCheck()) {
        state->exitSignal.store(nullptr);
        env->DeleteGlobalRef(global);
        return false;
    }
    // 依赖 OpenJDK/HotSpot 的内部方法。安装失败时不调用游戏 main，避免静默失去保护。
    return true;
}

int vmPrint(FILE *, const char *format, va_list arguments) {
    va_list copy;
    va_copy(copy, arguments);
    const int length = std::vsnprintf(nullptr, 0, format, copy);
    va_end(copy);
    if (length <= 0)
        return length;
    QByteArray bytes(length + 1, Qt::Uninitialized);
    std::vsnprintf(bytes.data(), bytes.size(), format, arguments);
    bytes.chop(1);
    if (const auto state = callbackState.load())
        state->log(bytes);
    return length;
}

void logException(JNIEnv *env, const std::shared_ptr<JniGameRunnerState> &state) {
    if (!env->ExceptionCheck())
        return;
    const auto exception = env->ExceptionOccurred();
    env->ExceptionClear();
    const auto type = env->GetObjectClass(exception);
    const auto method = type ? env->GetMethodID(type, "toString", "()Ljava/lang/String;") : nullptr;
    const auto message = method ? static_cast<jstring>(env->CallObjectMethod(exception, method)) : nullptr;
    if (!env->ExceptionCheck() && message) {
        const auto chars = env->GetStringChars(message, nullptr);
        if (chars) {
            state->log(QString::fromUtf16(reinterpret_cast<const char16_t *>(chars),
                                         env->GetStringLength(message)).toUtf8() + '\n');
            env->ReleaseStringChars(message, chars);
        }
    } else {
        state->log(QByteArrayLiteral("JNI: Java exception while preparing the game.\n"));
    }
    env->ExceptionClear();
    if (message)
        env->DeleteLocalRef(message);
    if (type)
        env->DeleteLocalRef(type);
    env->DeleteLocalRef(exception);
}

jstring javaString(JNIEnv *env, const QString &text) {
    return env->NewString(reinterpret_cast<const jchar *>(text.utf16()),
                          static_cast<jsize>(text.size()));
}

QString javaHome(const QString &selected) {
    if (selected.isEmpty())
        return {};
    const QFileInfo info(selected);
    if (info.isDir())
        return info.canonicalFilePath();
    if (!info.isFile())
        return {};
    const QFileInfo executable(info.canonicalFilePath());
    auto bin = executable.dir();
    if (bin.dirName().compare(QStringLiteral("bin"), Qt::CaseInsensitive) != 0)
        return {};
    bin.cdUp();
    return bin.absolutePath();
}

QString jvmLibrary(const QString &home) {
    if (home.isEmpty())
        return {};
#ifdef Q_OS_WIN
    const QStringList relativePaths = {"bin/server/jvm.dll", "jre/bin/server/jvm.dll",
                                       "bin/client/jvm.dll", "jre/bin/client/jvm.dll"};
#else
    QStringList relativePaths = {"lib/server/libjvm.so", "jre/lib/server/libjvm.so"};
    for (const auto &arch : {"amd64", "aarch64", "i386", "arm"}) {
        relativePaths.append(QStringLiteral("lib/%1/server/libjvm.so").arg(arch));
        relativePaths.append(QStringLiteral("jre/lib/%1/server/libjvm.so").arg(arch));
    }
#endif
    for (const auto &path : relativePaths) {
        const QFileInfo library(QDir(home).filePath(path));
        if (library.isFile())
            return library.absoluteFilePath();
    }
    return {};
}

QString absolutePathList(const QString &value, const QDir &directory) {
    QStringList paths = value.split(QDir::listSeparator(), Qt::KeepEmptyParts);
    for (auto &path : paths)
        path = directory.absoluteFilePath(path.isEmpty() ? QStringLiteral(".") : path);
    return paths.join(QDir::listSeparator());
}

bool prepareOptions(const QStringList &arguments, const QDir &directory,
                    QList<QByteArray> &options, QString &error) {
    // 不改变整个启动器的 cwd。Java 默认相对路径以实例目录为基准。
    options.append(("-Duser.dir=" + directory.absolutePath()).toLocal8Bit());
    options.append(("-Djava.class.path=" + directory.absolutePath()).toLocal8Bit());
    options.append(QByteArrayLiteral("-Xrs"));
    const QStringList paired = {"--module-path", "-p", "--upgrade-module-path",
        "--add-exports", "--add-opens", "--add-reads", "--add-modules",
        "--limit-modules", "--patch-module", "--enable-native-access"};
    for (qsizetype i = 0; i < arguments.size(); ++i) {
        QString argument = arguments.at(i);
        if (argument == "-cp" || argument == "-classpath" || argument == "--class-path") {
            if (++i >= arguments.size()) {
                error = QStringLiteral("Classpath option requires a value.");
                return false;
            }
            argument = "-Djava.class.path=" + absolutePathList(arguments.at(i), directory);
        } else if (argument.startsWith("--class-path=")) {
            argument = "-Djava.class.path=" + absolutePathList(argument.mid(13), directory);
        } else if (paired.contains(argument)) {
            if (++i >= arguments.size()) {
                error = QStringLiteral("JVM option requires a value.");
                return false;
            }
            if (argument == "-p")
                argument = "--module-path";
            argument += '=' + arguments.at(i);
        }
        for (const auto &prefix : {QStringLiteral("-Djava.class.path="),
                                   QStringLiteral("-Djava.library.path="),
                                   QStringLiteral("--module-path="),
                                   QStringLiteral("--upgrade-module-path=")}) {
            if (argument.startsWith(prefix))
                argument = prefix + absolutePathList(argument.mid(prefix.size()), directory);
        }
        if (!argument.startsWith('-') || argument.contains(QChar::Null)) {
            error = QStringLiteral("Expected a JVM option, without main class, -jar or game arguments.");
            return false;
        }
        options.append(argument.toLocal8Bit());
    }
    return true;
}

void runJvm(const QString &home, const QString &libraryPath, QList<QByteArray> options,
            const QString &mainClass, const QStringList &arguments,
            const std::shared_ptr<JniGameRunnerState> &state) {
    using CreateVM = jint (JNICALL *)(JavaVM **, void **, void *);
    using GetVMs = jint (JNICALL *)(JavaVM **, jsize, jsize *);
    CreateVM create = nullptr;
    GetVMs getVMs = nullptr;
#ifdef Q_OS_WIN
    // DLL 依赖从所选 Java 的 bin 目录查找；不修改 PATH/cwd。
    const auto bin = QDir::toNativeSeparators(QDir(home).filePath("bin"));
    const auto cookie = AddDllDirectory(reinterpret_cast<LPCWSTR>(bin.utf16()));
    const auto nativePath = QDir::toNativeSeparators(libraryPath);
    const auto library = LoadLibraryExW(reinterpret_cast<LPCWSTR>(nativePath.utf16()), nullptr,
        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    if (library) {
        create = reinterpret_cast<CreateVM>(GetProcAddress(library, "JNI_CreateJavaVM"));
        getVMs = reinterpret_cast<GetVMs>(GetProcAddress(library, "JNI_GetCreatedJavaVMs"));
        // JVM 及其依赖保持加载到进程结束，不能在 DestroyJavaVM 后卸载。
    } else {
        state->log(QStringLiteral("JNI: cannot load JVM DLL (Windows error %1).\n")
                       .arg(GetLastError()).toUtf8());
        if (cookie)
            RemoveDllDirectory(cookie);
    }
#else
    Q_UNUSED(home);
    QLibrary library(libraryPath);
    library.setLoadHints(QLibrary::ResolveAllSymbolsHint | QLibrary::PreventUnloadHint);
    create = reinterpret_cast<CreateVM>(library.resolve("JNI_CreateJavaVM"));
    getVMs = reinterpret_cast<GetVMs>(library.resolve("JNI_GetCreatedJavaVMs"));
    if (!create || !getVMs)
        state->log((QStringLiteral("JNI: ") + library.errorString() + '\n').toUtf8());
#endif
    if (!create || !getVMs) {
        state->log(QByteArrayLiteral("JNI: JVM invocation API is unavailable.\n"));
        vmClaimed = false;
        state->complete(-1);
        return;
    }
    jsize count = 0;
    JavaVM *existing = nullptr;
    if (getVMs(&existing, 1, &count) != JNI_OK || count != 0) {
        state->log(QByteArrayLiteral("JNI: an existing JVM cannot be reused by this runner.\n"));
        state->complete(-1);
        return;
    }
    if (state->stopRequested.load()) {
        vmClaimed = false;
        state->complete(-1);
        return;
    }
    callbackState.store(state);
    std::vector<JavaVMOption> nativeOptions;
    nativeOptions.reserve(options.size() + 1);
    for (auto &option : options)
        nativeOptions.push_back({option.data(), nullptr});
    nativeOptions.push_back({const_cast<char *>("vfprintf"), reinterpret_cast<void *>(&vmPrint)});
    JavaVMInitArgs init{};
    init.version = JNI_VERSION_1_8;
    init.nOptions = static_cast<jint>(nativeOptions.size());
    init.options = nativeOptions.data();
    init.ignoreUnrecognized = JNI_FALSE;
    JavaVM *vm = nullptr;
    JNIEnv *env = nullptr;
    const auto status = create(&vm, reinterpret_cast<void **>(&env), &init);
    // 一旦调用过创建接口，失败也保守地禁止重试（部分 JVM 无法恢复半初始化状态）。
    if (status != JNI_OK) {
        state->log(QStringLiteral("JNI_CreateJavaVM failed: %1\n").arg(status).toUtf8());
        callbackState.store(nullptr);
        state->complete(-1);
        return;
    }

    if (state->monitor) {
        void *tools = nullptr;
        if (vm->GetEnv(&tools, JVMTI_VERSION_1_2) == JNI_OK)
            state->tools = static_cast<jvmtiEnv *>(tools);
    }
    int result = -1;
    if (env->PushLocalFrame(32) == JNI_OK) {
        const auto bridge = env->DefineClass("org/zml/launcher/ZmlJniBootstrap", nullptr,
            reinterpret_cast<const jbyte *>(zmlJniBootstrap), sizeof(zmlJniBootstrap));
        JNINativeMethod methods[] = {
            {const_cast<char *>("writeBytes"), const_cast<char *>("([BII)V"),
             reinterpret_cast<void *>(&writeBytes)},
            {const_cast<char *>("stopRequested"), const_cast<char *>("()Z"),
             reinterpret_cast<void *>(&stopRequested)},
            {const_cast<char *>("exitRequested"), const_cast<char *>("()Z"),
             reinterpret_cast<void *>(&exitRequested)},
            {const_cast<char *>("publishMetrics"), const_cast<char *>("(JJJJJJJJJ)V"),
             reinterpret_cast<void *>(&publishMetrics)},
            {const_cast<char *>("pollSnapshot"), const_cast<char *>("()V"),
             reinterpret_cast<void *>(&pollSnapshot)}};
        if (bridge && env->RegisterNatives(bridge, methods, std::size(methods)) == JNI_OK && installExitGuard(env, state)) {
            const auto run = env->GetStaticMethodID(bridge, "run", "(Ljava/lang/String;[Ljava/lang/String;Z)I");
            const auto stringClass = run ? env->FindClass("java/lang/String") : nullptr;
            const auto argv = stringClass ? env->NewObjectArray(arguments.size(), stringClass, nullptr) : nullptr;
            const auto name = argv ? javaString(env, mainClass) : nullptr;
            if (name) {
                for (qsizetype i = 0; i < arguments.size() && !env->ExceptionCheck(); ++i) {
                    const auto value = javaString(env, arguments.at(i));
                    if (!value)
                        break;
                    env->SetObjectArrayElement(argv, i, value);
                    env->DeleteLocalRef(value);
                }
                if (!env->ExceptionCheck())
                    result = env->CallStaticIntMethod(bridge, run, name, argv, state->monitor ? JNI_TRUE : JNI_FALSE);
            }
        } else {
            state->log(QByteArrayLiteral("JNI: cannot install Java exit guard; game main was not invoked.\n"));
        }
        if (env->ExceptionCheck()) {
            logException(env, state);
            result = -1;
        }
        env->PopLocalFrame(nullptr);
    } else {
        logException(env, state);
    }
    // main 返回后，仍需等待游戏创建的非守护线程结束。
    const auto destroyed = vm->DestroyJavaVM();
    if (destroyed != JNI_OK) {
        state->log(QStringLiteral("DestroyJavaVM failed: %1\n").arg(destroyed).toUtf8());
        // VM 可能仍有回调，保留状态和已加载的库。
        vm->DetachCurrentThread();
        state->complete(-1);
        return;
    }
    callbackState.store(nullptr);
    const auto requested = state->requestedExit.load();
    state->complete(requested != JniGameRunnerState::noExitRequest ? static_cast<int>(requested)
                    : state->stopRequested.load() ? -1 : result);
}
}

JniGameRunner::JniGameRunner(AppContext &context, DotMinecraft &directory, Instance &gameInstance,
                             const LaunchPlan &launchPlan, QObject *parent)
    : AbstractGameRunner(context, directory, gameInstance, parent),
      runtime(launchPlan) {
    connect(&runtime, &JniRuntime::workerStarted, this, [this] {
        emit processStarted(QCoreApplication::applicationPid());
    });
    connect(&runtime, &JniRuntime::sendLog, this, &AbstractGameRunner::sendLog);
    connect(&runtime, &JniRuntime::streamFinished, this, &AbstractGameRunner::streamFinished);
}

JniGameRunner::~JniGameRunner() = default;
void JniGameRunner::launch() { runtime.launch(); }
void JniGameRunner::terminate() { runtime.terminate(); }

JniRuntime::JniRuntime(const LaunchPlan &launchPlan, bool enableMonitor)
    : plan(launchPlan), monitor(enableMonitor) {
    pollTimer.setParent(this);
    pollTimer.setInterval(25);
    connect(&pollTimer, &QTimer::timeout, this, &JniRuntime::poll);
}

JniRuntime::~JniRuntime() {
    pollTimer.stop();
    if (state)
        state->stopRequested = true;
    // 工作线程只持有参数快照和共享状态，不访问 runner 或实例。
    // 不能等待可能忽略中断的游戏，也不能 QThread::terminate() 破坏整个 JVM。
    if (worker)
        disconnect(worker, nullptr, this, nullptr);
}

void JniRuntime::launch() {
    if (state)
        return;
    const auto reject = [this](const QString &message) {
        const QPointer<JniRuntime> guard(this);
        emit sendLog((QStringLiteral("JNI: ") + message + '\n').toUtf8());
        if (guard)
            emit streamFinished(-1);
    };
    const auto home = javaHome(plan.javaHome);
    const auto library = jvmLibrary(home);
    if (library.isEmpty()) {
        reject(QStringLiteral("Cannot find jvm.dll/libjvm.so in the selected Java installation."));
        return;
    }
    if (!plan.workingDirectory.exists()) {
        reject(QStringLiteral("Game instance directory does not exist."));
        return;
    }
    if (plan.mainClass.isEmpty() || plan.mainClass.contains(QChar::Null)) {
        reject(QStringLiteral("A main class is required."));
        return;
    }
    QList<QByteArray> options;
    QString error;
    if (!prepareOptions(plan.jvmArguments, plan.workingDirectory, options, error)) {
        reject(error);
        return;
    }
    bool expected = false;
    if (!vmClaimed.compare_exchange_strong(expected, true)) {
        reject(QStringLiteral("Only one JVM creation attempt is supported per launcher process."));
        return;
    }
    state = std::make_shared<JniGameRunnerState>();
    state->monitor = monitor;
    auto entryClass = plan.mainClass;
    entryClass.replace('/', '.');
    worker = QThread::create([home, library, options, entryClass,
                              arguments = plan.gameArguments, runState = state,
                              nativeLease = plan.nativeWorkspace] {
        runJvm(home, library, options, entryClass, arguments, runState);
    });
    worker->setStackSize(4 * 1024 * 1024);
    // 不以 runner 为父对象，runner 析构时 Java 可能尚未协作退出。
    connect(worker, &QThread::finished, worker, &QObject::deleteLater);
    connect(worker, &QThread::finished, this, &JniRuntime::poll);
    pollTimer.start();
    worker->start();
    emit workerStarted();
}

std::optional<int> JniRuntime::requestedExitCode() const {
    if (!state) return {};
    const auto code = state->requestedExit.load();
    if (code == JniGameRunnerState::noExitRequest) return {};
    return static_cast<int>(code);
}

void JniRuntime::requestThreadSnapshot() {
    if (state && monitor) state->snapshotRequested = true;
}

void JniRuntime::terminate() {
    if (state)
        state->stopRequested = true;
}

void JniRuntime::poll() {
    if (!state)
        return;
    QByteArray output, metrics, snapshot;
    bool done;
    int code;
    {
        QMutexLocker lock(&state->mutex);
        output.swap(state->output);
        metrics.swap(state->metrics);
        snapshot.swap(state->snapshot);
        done = state->done;
        code = state->exitCode;
    }
    if (done) {
        pollTimer.stop();
        state.reset();
    }
    const QPointer<JniRuntime> guard(this);
    if (!output.isEmpty())
        emit sendLog(output);
    if (guard && !metrics.isEmpty()) emit metricsReady(metrics);
    if (guard && !snapshot.isEmpty()) emit snapshotReady(snapshot);
    if (guard && done)
        emit streamFinished(code);
}
