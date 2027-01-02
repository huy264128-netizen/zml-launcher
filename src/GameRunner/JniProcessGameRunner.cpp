#include "GameRunner/JniProcessGameRunner.hpp"
#include "GameRunner/JniGameRunner.hpp"

#include <QCoreApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QtEndian>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#ifdef Q_OS_WIN
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#else
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>
#endif

namespace {
constexpr char hostFlag[] = "--jni-worker";
using zml::io::PacketStream;
using zml::io::Packet;
enum Message : quint8 { Launch = 1, Stop, Log, Exit, Metrics, SnapshotRequest, Snapshot };
constexpr qsizetype logLimit = 64 * 1024;

// QProcess 在父进程缓冲，宿主使用无缓冲阻塞管道。短写只消费已写部分。
bool sendPacket(QIODevice &device, Message type, QByteArrayView body = {}) {
    PacketStream tx;
    tx.enqueue(type, std::as_bytes(std::span(body.data(), body.size())));
    while (!tx.empty())
        if (tx.writeSome(device) <= 0) return false;
    return true;
}

bool isMessage(const Packet &packet, Message type) {
    return !packet.empty() && (*packet.begin()).front() == std::byte(type);
}

// JSON 解析和 Qt 日志信号需要连续内存，跳过类型后只合并一次。
QByteArray bodyOf(const Packet &packet) {
    QByteArray body;
    body.reserve(qsizetype(packet.size_bytes()) - 1);
    bool first = true;
    for (auto part : packet) {
        if (first) part = part.subspan(1);
        first = false;
        body.append(reinterpret_cast<const char *>(part.data()), qsizetype(part.size()));
    }
    return body;
}

// 为控制管道保留独立描述符，避免 JVM 读取指令或向协议写入 native 日志。
bool openPipes(QFile &input, QFile &output) {
#ifdef Q_OS_WIN
    const int in = _dup(_fileno(stdin)), out = _dup(_fileno(stdout));
    if (in < 0 || out < 0 || _setmode(in, _O_BINARY) < 0 || _setmode(out, _O_BINARY) < 0
        || !std::freopen("NUL", "rb", stdin) || _dup2(_fileno(stderr), _fileno(stdout)) < 0)
        return false;
    _setmode(_fileno(stderr), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
    if (!SetStdHandle(STD_OUTPUT_HANDLE, GetStdHandle(STD_ERROR_HANDLE))
        || !SetStdHandle(STD_INPUT_HANDLE, reinterpret_cast<HANDLE>(_get_osfhandle(_fileno(stdin)))))
        return false;
#else
    const int in = fcntl(STDIN_FILENO, F_DUPFD_CLOEXEC, 3);
    const int out = fcntl(STDOUT_FILENO, F_DUPFD_CLOEXEC, 3);
    if (in < 0 || out < 0 || !std::freopen("/dev/null", "rb", stdin)
        || dup2(STDERR_FILENO, STDOUT_FILENO) < 0) return false;
#endif
    return input.open(in, QIODevice::ReadOnly | QIODevice::Unbuffered, QFile::AutoCloseHandle)
        && output.open(out, QIODevice::WriteOnly | QIODevice::Unbuffered, QFile::AutoCloseHandle);
}

// QFile 可能循环读满请求长度，保持写端打开时会卡在短包上。
bool readPipe(QFile &input, PacketStream &rx) {
    auto target = rx.prepare(PacketStream::blockSize);
    int count;
    do {
#ifdef Q_OS_WIN
        count = _read(input.handle(), target.data(), unsigned(target.size()));
#else
        count = int(::read(input.handle(), target.data(), target.size()));
#endif
    } while (count < 0 && errno == EINTR);
    rx.commit(count > 0 ? std::size_t(count) : 0);
    return count > 0;
}

bool inputReady(int fd) {
#ifdef Q_OS_WIN
    DWORD available = 0;
    return !PeekNamedPipe(reinterpret_cast<HANDLE>(_get_osfhandle(fd)), nullptr, 0,
                          nullptr, &available, nullptr) || available != 0;
#else
    pollfd input{fd, POLLIN, 0};
    return poll(&input, 1, 0) > 0;
#endif
}

bool readPlan(QFile &input, PacketStream &rx, LaunchPlan &plan) {
    std::optional<Packet> packet;
    while (!(packet = rx.popPacket()))
        if (!readPipe(input, rx)) return false;
    if (!isMessage(*packet, Launch)) return false;
    const auto bytes = bodyOf(*packet);
    const auto object = QJsonDocument::fromJson(bytes).object();
    plan.javaHome = object["java"].toString();
    plan.workingDirectory = QDir::current();
    plan.mainClass = object["main"].toString();
    auto readArgs = [](QJsonValue value, QStringList &args) {
        if (!value.isArray()) return false;
        for (const auto &arg : value.toArray()) {
            if (!arg.isString()) return false;
            args.append(arg.toString());
        }
        return true;
    };
    return !plan.javaHome.isEmpty() && !plan.mainClass.isEmpty()
        && readArgs(object["jvm"], plan.jvmArguments) && readArgs(object["game"], plan.gameArguments);
}
}

bool JniProcessGameRunner::isHost(int argc, char **argv) {
    return argc == 2 && std::strcmp(argv[1], hostFlag) == 0;
}

int JniProcessGameRunner::runHost(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    QFile input, output;
    PacketStream rx;
    LaunchPlan plan;
    try {
        if (!openPipes(input, output) || !readPlan(input, rx, plan)) {
            std::fputs("JNI: invalid launch plan or pipe.\n", stderr);
            return 2;
        }
    } catch (const std::length_error &) {
        return 2;
    }
    JniRuntime runtime(plan, true);
    QTimer monitor;
    bool invalid = false;
    auto readControl = [&](bool &snapshot) {
        try {
            while (true) {
                if (auto packet = rx.popPacket()) {
                    if (packet->size_bytes() == 1 && isMessage(*packet, SnapshotRequest)) {
                        snapshot = true;
                        continue;
                    }
                    invalid = packet->size_bytes() != 1 || !isMessage(*packet, Stop) || !rx.empty();
                    break;
                }
                if (rx.size_bytes() > PacketStream::headerSize) { invalid = true; break; }
                if (!inputReady(input.handle())) return true;
                if (!readPipe(input, rx)) { invalid = !rx.empty(); break; }
            }
        } catch (const std::length_error &) {
            invalid = true;
        }
        return false;
    };
    connect(&monitor, &QTimer::timeout, &runtime, [&] {
        bool snapshot = false;
        if (!readControl(snapshot)) {
            monitor.stop();
            runtime.terminate();
        } else if (snapshot) {
            runtime.requestThreadSnapshot();
        }
    });
    auto publish = [&](Message type, const QByteArray &data) {
        if (!invalid && !sendPacket(output, type, data)) {
            invalid = true;
            runtime.terminate();
        }
    };
    connect(&runtime, &JniRuntime::metricsReady, &app, [&](const QByteArray &data) { publish(Metrics, data); });
    connect(&runtime, &JniRuntime::snapshotReady, &app, [&](const QByteArray &data) { publish(Snapshot, data); });
    connect(&runtime, &JniRuntime::sendLog, &app, [&](const QByteArray &data) {
        QByteArrayView rest(data);
        while (!rest.empty()) {
            auto chunk = rest.first(qMin(logLimit, rest.size()));
            if (!sendPacket(output, Log, chunk)) {
                invalid = true;
                runtime.terminate();
                return;
            }
            rest = rest.sliced(chunk.size());
        }
    });
    auto finish = [&](int code) {
        char bytes[4];
        qToLittleEndian(qint32(code), bytes);
        app.exit(!invalid && sendPacket(output, Exit, QByteArrayView(bytes, 4)) ? 0 : 2);
    };
    connect(&runtime, &JniRuntime::streamFinished, &app, finish);
    // Only this disposable worker may exit the process. After halt0 has been
    // intercepted some modpacks leave non-daemon threads blocking DestroyJavaVM.
    QTimer exitDeadline;
    exitDeadline.setSingleShot(true);
    connect(&monitor, &QTimer::timeout, &app, [&] {
        if (runtime.requestedExitCode() && !exitDeadline.isActive()) exitDeadline.start(5000);
    });
    connect(&exitDeadline, &QTimer::timeout, &app, [&] {
        const auto code = runtime.requestedExitCode();
        if (!code) return;
        publish(Log, "JNI: Java requested exit but the JVM did not shut down within 5 s. Closing worker.\n");
        char bytes[4];
        qToLittleEndian(qint32(*code), bytes);
        const bool sent = !invalid && sendPacket(output, Exit, QByteArrayView(bytes, 4)) && output.flush();
        std::_Exit(sent ? 0 : 2);
    });
    QTimer::singleShot(0, &runtime, [&] {
        // Launch 同批到达的 Stop 必须在创建 JVM 前处理。半包留给后续轮询。
        bool snapshot = false;
        if (!readControl(snapshot)) {
            finish(-1);
            return;
        }
        runtime.launch();
        if (snapshot) runtime.requestThreadSnapshot();
        monitor.start(100);
    });
    return app.exec();
}

JniProcessGameRunner::JniProcessGameRunner(AppContext &context, DotMinecraft &directory,
        Instance &instance, const LaunchPlan &snapshot, QObject *parent)
    : AbstractGameRunner(context, directory, instance, parent), plan(snapshot) {
    killTimer.setSingleShot(true);
    connect(&killTimer, &QTimer::timeout, &process, &GameProcess::kill);
    connect(&process, &GameProcess::started, this, [this] { emit processStarted(process.processId()); });
    connect(&process, &GameProcess::readyReadStandardError, this, [this] {
        emit sendLog(process.readAllStandardError());
    });
    connect(&process, &GameProcess::readyReadStandardOutput, this, [this] {
        drainOutput();
    });
    connect(&process, &GameProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            active = false;
            killTimer.stop();
        }
        QPointer guard(this);
        emit sendLog(("JNI host: " + process.errorString() + '\n').toUtf8());
        if (guard && error == QProcess::FailedToStart)
            emit streamFinished(-1);
    });
    connect(&process, &GameProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
        killTimer.stop();
        QPointer guard(this);
        drainOutput();
        if (!guard) return;
        const auto logs = process.readAllStandardError();
        if (!logs.isEmpty()) emit sendLog(logs);
        if (!guard) return;
        const bool valid = status == QProcess::NormalExit && code == 0
            && !protocolError && replies.empty() && result.has_value();
        active = false;
        emit streamFinished(valid ? *result : -1);
    });
}

void JniProcessGameRunner::drainOutput() {
    if (protocolError) return;
    try {
        while (process.bytesAvailable() > 0) {
            if (replies.readSome(process) <= 0) break;
            while (auto packet = replies.popPacket()) {
                if (!result && isMessage(*packet, Log) && packet->size_bytes() <= logLimit + 1) {
                    QPointer guard(this);
                    emit sendLog(bodyOf(*packet));
                    if (!guard) return;
                } else if (!result && (isMessage(*packet, Metrics)
                        || (snapshotPending && isMessage(*packet, Snapshot)))) {
                    const auto data = QJsonDocument::fromJson(bodyOf(*packet));
                    if (!data.isObject()) {
                        protocolError = true;
                        process.kill();
                        return;
                    }
                    QPointer guard(this);
                    if (isMessage(*packet, Metrics)) {
                        emit metricsUpdated(data.object());
                    } else {
                        snapshotPending = false;
                        emit threadSnapshotReady(data.object());
                    }
                    if (!guard) return;
                } else if (!result && isMessage(*packet, Exit) && packet->size_bytes() == 5) {
                    result = qFromLittleEndian<qint32>(bodyOf(*packet).constData());
                } else {
                    protocolError = true;
                    process.kill();
                    return;
                }
            }
        }
    } catch (const std::length_error &) {
        protocolError = true;
        process.kill();
    }
}

JniProcessGameRunner::~JniProcessGameRunner() {
    disconnect(&process, nullptr, this, nullptr);
    if (process.state() != QProcess::NotRunning)
        process.kill();
    // process 在 plan 前析构，确保宿主退出后才释放 natives。
}

void JniProcessGameRunner::launch() {
    if (active) return;
    const QJsonObject object{{"java", plan.javaHome}, {"main", plan.mainClass},
        {"jvm", QJsonArray::fromStringList(plan.jvmArguments)},
        {"game", QJsonArray::fromStringList(plan.gameArguments)}};
    const auto bytes = QJsonDocument(object).toJson(QJsonDocument::Compact);
    if (bytes.size() >= qsizetype(PacketStream::defaultMaxPayload)) {
        QPointer guard(this);
        emit sendLog(tr("JNI: 启动计划超过 16 MiB。\n").toUtf8());
        if (guard) emit streamFinished(-1);
        return;
    }
    active = true;
    replies.clear();
    result.reset();
    snapshotPending = false;
    protocolError = false;
#ifdef ZML_SANDBOX
    process.sandbox = plan.sandbox;
    configureGameProcess(process.normal, plan.workingDirectory);
#else
    configureGameProcess(process, plan.workingDirectory);
#endif
    QPointer guard(this);
    process.start(QCoreApplication::applicationFilePath(), {QString::fromLatin1(hostFlag)});
    if (guard && active && !sendPacket(process, Launch, bytes))
        process.kill();
}

bool JniProcessGameRunner::requestThreadSnapshot() {
    if (!active || snapshotPending || result || protocolError || killTimer.isActive()) return false;
    if (!sendPacket(process, SnapshotRequest)) return false;
    snapshotPending = true;
    return true;
}

void JniProcessGameRunner::terminate() {
    if (!active || killTimer.isActive()) return;
    if (!sendPacket(process, Stop)) process.closeWriteChannel();
    killTimer.start(3000);
}
