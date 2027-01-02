#include "GameRunner/GameProcess.hpp"
#ifdef ZML_SANDBOX
#include "AppContext/AppContext.hpp"
#include "File/HardLink.hpp"
#include "GameInstance/instance.hpp"
#include "PrimeRun_p.hpp"
#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPointer>
#include <cstring>
#include <filesystem>
#include <utility>
#ifdef Q_OS_WIN
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

extern "C" {
struct Session;
struct Reply;
int zml_sb_helper();
bool zml_sb_open(const char *, quintptr, void (*)(quintptr, const char *, Reply *),
                 const char *, Session **, char **, char **);
void zml_sb_reply(Reply *, const char *);
void zml_sb_free(char *);
bool zml_sb_spawn(Session *, const char *, qintptr *, quint32 *, char **);
bool zml_sb_poll(Session *, int *);
void zml_sb_kill(Session *);
void zml_sb_close(Session *);
}

int sandboxHelper() { return zml_sb_helper(); }

namespace {
struct Pipe {
    qintptr fd = -1;
    Pipe() = default;
    Pipe(const Pipe &) = delete;
    ~Pipe() { reset(); }
    void reset() {
        if (fd == -1) return;
#ifdef Q_OS_WIN
        CloseHandle(reinterpret_cast<HANDLE>(fd));
#else
        ::close(fd);
#endif
        fd = -1;
    }
    bool configure() const {
#ifdef Q_OS_WIN
        return SetHandleInformation(reinterpret_cast<HANDLE>(fd), HANDLE_FLAG_INHERIT, 0);
#else
        return fcntl(fd, F_SETFD, FD_CLOEXEC) == 0 &&
               fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK) == 0;
#endif
    }
    void drain(QByteArray &buffer) {
        char data[32768];
        for (int i = 0; fd != -1 && i < 64; ++i) {
#ifdef Q_OS_WIN
            DWORD count, available;
            auto h = reinterpret_cast<HANDLE>(fd);
            if (!PeekNamedPipe(h, nullptr, 0, nullptr, &available, nullptr)) { reset(); break; }
            if (!available) break;
            if (!ReadFile(h, data, std::min<DWORD>(sizeof data, available), &count, nullptr)) { reset(); break; }
#else
            auto count = ::read(fd, data, sizeof data);
            if (count < 0 && errno == EINTR) continue;
            if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
#endif
            if (count <= 0) { reset(); break; }
            buffer.append(data, count);
        }
    }
};

struct Binding {
    AppContext *context;
    QUuid uuid;
};

// Rust never borrows a Qt profile. A queued request owns its reply even if the game exits.
void login(quintptr opaque, const char *bytes, Reply *sender) {
    auto weak = *reinterpret_cast<std::weak_ptr<Binding> *>(opaque);
    const auto uuid = QUuid::fromRfc4122(QByteArrayView(bytes, 16));
    struct Request {
        Reply *sender;
        ~Request() { if (sender) zml_sb_reply(sender, nullptr); }
    };
    auto request = std::make_shared<Request>(sender);
    QMetaObject::invokeMethod(qApp, [weak, uuid, request] {
        const auto binding = weak.lock();
        if (!binding || binding->uuid != uuid) return;
        for (const auto &profile : std::as_const(binding->context->OnlineProfiles)) {
            if (profile.uuid != uuid) continue;
            auto account = profile.launchAccount();
            if (account && account->uuid == uuid && account->isVerified())
                zml_sb_reply(std::exchange(request->sender, nullptr), account->accessToken.toUtf8().constData());
            return;
        }
    }, Qt::QueuedConnection);
}

QString takeString(char *s) {
    auto value = QString::fromUtf8(s);
    zml_sb_free(s);
    return value;
}
}

struct SandboxSession {
    Session *handle = nullptr;
    std::shared_ptr<Binding> binding;
    std::weak_ptr<Binding> weak;
    QJsonObject spec;
    Pipe pipes[3];
    quint32 pid = 0;
    ~SandboxSession() {
        binding.reset();
        zml_sb_close(handle);
    }
};

std::expected<void, QString> prepareSandbox(LaunchPlan &plan, AppContext &context,
                                          const Instance &instance, const LaunchAccount &account, QStringList &redactions) {
    namespace fs = std::filesystem;
    const auto game = plan.workingDirectory;
    const auto root = instance.minecraftDirectory;
    const auto cwd = game.absolutePath();
    const auto agent = QCoreApplication::applicationDirPath() + "/SandboxAgent.jar";
    const auto config = context.launcherProfileDir.canonicalPath();
    auto safe = [&](const QString &path) {
        const auto p = QDir::cleanPath(path);
        return !p.isEmpty() && p != "/" && p != QDir::homePath() && QFileInfo(p).canonicalFilePath() == p
            && !config.isEmpty() && config != p && !config.startsWith(p + '/') && !p.startsWith(config + '/');
    };
    if (!account.isVerified() || !safe(cwd) || !safe(agent) || !safe(plan.javaHome)
        || !cwd.startsWith(root.absolutePath() + (instance.versionAsInstance ? "/versions/" : "/instances/")))
        return std::unexpected(QObject::tr("沙盒路径无效、含符号链接或与启动器配置重叠。"));

    QStringList ro{agent, plan.javaHome}, protect;
    for (const auto &name : {"assets", "libraries"}) {
        const auto path = root.absoluteFilePath(name);
        if (QFileInfo::exists(path)) ro << path;
    }
    if (!instance.versionAsInstance && instance.usingVersion)
        ro << instance.usingVersion->directory.absolutePath();
    for (const auto &name : {"libraries", "zml"}) {
        const auto path = game.absoluteFilePath(name);
        if (QFileInfo::exists(path)) protect << path;
    }
    if (instance.versionAsInstance) {
        for (const auto &suffix : {".json", ".jar"}) {
            const auto path = game.absoluteFilePath(game.dirName() + suffix);
            if (QFileInfo::exists(path)) protect << path;
        }
    }
    // A writable hard link also grants writes to its aliases, including the shared mod store.
    const auto mods = game.absoluteFilePath("mods/");
    std::error_code ec;
    for (fs::recursive_directory_iterator it(game.filesystemAbsolutePath(), ec), end;
         !ec && it != end; it.increment(ec)) {
        const QFileInfo file(it->path());
        if (file.isSymLink()) return std::unexpected(QObject::tr("沙盒实例包含符号链接。"));
        if (protect.contains(file.absoluteFilePath())) { it.disable_recursion_pending(); continue; }
        if (file.isDir()) continue;
        const auto links = hardLinkCount(it->path());
        // Some mods generate writable resources below mods/. Protect the binaries
        // and all store aliases individually, including disabled mods.
        if (file.isFile() && links && file.absoluteFilePath().startsWith(mods) &&
            (*links > 1 || file.fileName().endsWith(".jar", Qt::CaseInsensitive)
             || file.fileName().endsWith(".jar.disabled", Qt::CaseInsensitive))) {
            protect << file.absoluteFilePath();
            continue;
        }
        if (!file.isFile() || links != 1u)
            return std::unexpected(QObject::tr("可写目录包含共享文件或特殊文件。") + file.absoluteFilePath());
    }
    if (ec) return std::unexpected(QObject::tr("无法检查实例文件。"));
    for (auto &arg : plan.jvmArguments) {
        if (arg.startsWith("-Dmodrinth.sandboxagent.") || arg.startsWith("-Dminecraft.api.") ||
            arg.startsWith("-Drealms.environment="))
            return std::unexpected(QObject::tr("JVM 参数与沙盒认证服务冲突。"));
    }
    for (int i = 0; i < plan.jvmArguments.size(); ++i) {
        auto &arg = plan.jvmArguments[i];
        if (arg == "-cp" || arg == "-classpath" || arg == "--class-path") {
            if (++i >= plan.jvmArguments.size()) return std::unexpected(QObject::tr("缺少类路径。"));
        } else if (!arg.startsWith("-Djava.class.path=") && !arg.startsWith("--class-path=")) continue;
        auto &cp = plan.jvmArguments[i];
        for (const auto &path : cp.mid(cp.startsWith('-') ? cp.indexOf('=') + 1 : 0).split(QDir::listSeparator())) {
            if (path.startsWith(root.absoluteFilePath("versions/")) && path.endsWith(".jar") &&
                !path.startsWith(cwd + '/')) ro << path;
        }
        cp += QDir::listSeparator() + agent;
    }
    for (const auto &path : ro + protect)
        if (!safe(path)) return std::unexpected(QObject::tr("无法安全挂载文件。") + path);
    auto s = std::make_shared<SandboxSession>();
    s->binding = std::make_shared<Binding>(&context, account.uuid);
    s->weak = s->binding;
    s->spec = {{"cwd", cwd}, {"ro", QJsonArray::fromStringList(ro)},
               {"protect", QJsonArray::fromStringList(protect)}};
    if (instance.usePrimeRun) {
        QJsonObject prime;
        zml::applyPrimeEnvironment([&](const char *name, const char *value) { prime.insert(name, value); });
        s->spec.insert("prime", prime);
    }
    char *options = nullptr, *error = nullptr;
    if (!zml_sb_open(account.uuid.toRfc4122().constData(), quintptr(&s->weak), login, agent.toUtf8().constData(),
                     &s->handle, &options, &error)) return std::unexpected(takeString(error));
    const auto data = QJsonDocument::fromJson(takeString(options).toUtf8()).object();
    const auto token = data["token"].toString();
    if (token.isEmpty() || data["args"].toArray().isEmpty())
        return std::unexpected(QObject::tr("沙盒认证服务未就绪。"));
    for (auto *list : {&plan.gameArguments, &plan.jvmArguments})
        for (auto &arg : *list) arg.replace(account.accessToken, token);
    if (plan.mainClass.contains(account.accessToken)) return std::unexpected(QObject::tr("主类无效。"));
    QStringList args{"-javaagent:" + agent};
#ifdef Q_OS_LINUX
    args << "-Duser.home=/tmp";
#endif
    redactions << token;
    for (const auto &a : data["args"].toArray()) {
        args << a.toString();
        if (args.last().startsWith("-Dmodrinth.sandboxagent.secret="))
            redactions << args.last().section('=', 1);
    }
    plan.jvmArguments = args + plan.jvmArguments;
    plan.sandbox = std::move(s);
    return {};
}

GameProcess::GameProcess() {
    open(ReadWrite | Unbuffered);
    connect(&normal, &QProcess::started, this, &GameProcess::started);
    connect(&normal, &QProcess::finished, this, &GameProcess::finished);
    connect(&normal, &QProcess::readyReadStandardOutput, this, &GameProcess::readyReadStandardOutput);
    connect(&normal, &QProcess::readyReadStandardError, this, &GameProcess::readyReadStandardError);
    connect(&normal, &QProcess::errorOccurred, this, [this](auto code) {
        setErrorString(normal.errorString());
        emit errorOccurred(code);
    });
    connect(&timer, &QTimer::timeout, this, &GameProcess::poll);
}
GameProcess::~GameProcess() {
    if (timer.isActive()) kill();
    disconnect(&normal, nullptr, this, nullptr);
}
void GameProcess::start(const QString &program, const QStringList &args) {
    if (!sandbox) return normal.start(program, args);
    auto spec = sandbox->spec;
    spec.insert("program", program);
    spec.insert("args", QJsonArray::fromStringList(args));
    char *error = nullptr;
    qintptr handles[3];
    if (!zml_sb_spawn(sandbox->handle, QJsonDocument(spec).toJson(QJsonDocument::Compact).constData(),
                      handles, &sandbox->pid, &error)) {
        setErrorString(takeString(error));
        emit errorOccurred(QProcess::FailedToStart);
        return;
    }
    for (int i = 0; i < 3; ++i) sandbox->pipes[i].fd = handles[i];
    for (auto &pipe : sandbox->pipes) {
        if (!pipe.configure()) {
            kill();
            setErrorString(tr("无法初始化沙盒管道。"));
            emit errorOccurred(QProcess::FailedToStart);
            return;
        }
    }
    timer.start(15);
    emit started();
}
QProcess::ProcessState GameProcess::state() const {
    if (!sandbox) return normal.state();
    return timer.isActive() ? QProcess::Running : QProcess::NotRunning;
}
qint64 GameProcess::processId() const { return sandbox ? sandbox->pid : normal.processId(); }
void GameProcess::kill() { if (sandbox) zml_sb_kill(sandbox->handle); else normal.kill(); }
void GameProcess::terminate() { if (sandbox) kill(); else normal.terminate(); }
void GameProcess::closeWriteChannel() { if (sandbox) closing = true; else normal.closeWriteChannel(); }
QByteArray GameProcess::readAllStandardError() {
    return sandbox ? std::exchange(err, {}) : normal.readAllStandardError();
}
QByteArray GameProcess::readAllStandardOutput() {
    return sandbox ? std::exchange(out, {}) : normal.readAllStandardOutput();
}
qint64 GameProcess::bytesAvailable() const { return sandbox ? out.size() : normal.bytesAvailable(); }
qint64 GameProcess::readData(char *dest, qint64 max) {
    if (!sandbox) return normal.read(dest, max);
    auto n = std::min<qint64>(max, out.size());
    if (n) std::memcpy(dest, out.constData(), n);
    out.remove(0, n);
    return n;
}
qint64 GameProcess::writeData(const char *src, qint64 size) {
    if (!sandbox) return normal.write(src, size);
    if (closing || sandbox->pipes[0].fd == -1 || pending.size() + size > 32 * 1024 * 1024) return -1;
    pending.append(src, size);
    return size;
}
void GameProcess::poll() {
    QPointer guard(this);
    auto &pipes = sandbox->pipes;
    auto &input = pipes[0];
    if (input.fd != -1 && !pending.isEmpty()) {
#ifdef Q_OS_WIN
        DWORD n = 0;
        if (!WriteFile(reinterpret_cast<HANDLE>(input.fd), pending.constData(), pending.size(), &n, nullptr))
            input.reset();
#else
        const auto n = ::write(input.fd, pending.constData(), pending.size());
        if (n < 0 && errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK) input.reset();
#endif
        if (n > 0) pending.remove(0, n);
    }
    if (closing && pending.isEmpty()) input.reset();
    int code = -1;
    const bool exited = zml_sb_poll(sandbox->handle, &code);
    pipes[1].drain(out);
    pipes[2].drain(normal.processChannelMode() == QProcess::MergedChannels ? out : err);
    if (!out.isEmpty()) emit readyReadStandardOutput();
    if (!guard) return;
    if (!err.isEmpty()) emit readyReadStandardError();
    if (!guard || !exited) return;
    timer.stop();
    for (auto &pipe : pipes) pipe.reset();
    emit finished(code, code < 0 ? QProcess::CrashExit : QProcess::NormalExit);
}
#endif
