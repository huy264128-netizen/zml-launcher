#include "Main/JniHostCli.hpp"

#include "Account/OAuth.hpp"
#include "AppContext/AppContext.hpp"
#include "GameRunner/RunSessionManager.hpp"
#include "../GameRunner/PrimeRun_p.hpp"

#include <QCoreApplication>
#include <QLockFile>
#include <QTimer>
#include <algorithm>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <optional>
#include <utility>
#ifdef Q_OS_WIN
#include <QStringDecoder>
#include <io.h>
#include <windows.h>
#endif

namespace {
constexpr char usage[] =
    "zml --launch --instance <实例名称> [--root <已登记的游戏根目录>]\n"
    "使用实例的版本、Java 和微软账号，在当前 ZML 进程中通过 JNI 启动游戏。\n"
    "未绑定账号时使用全局默认账号，或唯一已登录的账号。\n"
    "首次登录请在 ZML 的「账户中心」中完成。\n";

void output(std::FILE *stream, QByteArrayView bytes) {
#ifdef Q_OS_WIN
    // GUI 子系统没有默认控制台。重定向的管道仍写 UTF-8，控制台直接写宽字符。
    const auto handle = GetStdHandle(stream == stdout ? STD_OUTPUT_HANDLE : STD_ERROR_HANDLE);
    DWORD mode;
    if (GetConsoleMode(handle, &mode)) {
        static QStringDecoder logDecoder(QStringDecoder::Utf8);
        const QString text = stream == stdout ? QString(logDecoder.decode(bytes)) : QString::fromUtf8(bytes);
        WriteConsoleW(handle, text.utf16(), DWORD(text.size()), nullptr, nullptr);
        return;
    }
    if (_fileno(stream) < 0) return;
#endif
    std::fwrite(bytes.data(), 1, bytes.size(), stream);
    std::fflush(stream);
}

void message(const QString &text) {
    output(stderr, text.toUtf8() + '\n');
}

volatile std::sig_atomic_t interrupted = 0;

void interrupt(int signal) {
    interrupted = signal;
}

struct Options {
    QString instance, root;
};

std::optional<Options> parse(const QStringList &args) {
    Options result;
    for (qsizetype i = 0; i < args.size(); i += 2) {
        if (i + 1 == args.size() || args[i + 1].trimmed().isEmpty() || args[i + 1].startsWith("--"))
            return {};
        if (args[i] == "--instance" && result.instance.isEmpty()) result.instance = args[i + 1];
        else if (args[i] == "--root" && result.root.isEmpty()) result.root = args[i + 1];
        else return {};
    }
    if (result.instance.isEmpty()) return {};
    return result;
}

class Launch final : public QObject {
    AppContext context;
    RunSessionManager sessions;
    MinecraftAuthSession &auth;
    QLockFile refreshLock{context.launcherProfileDir.filePath("jni-host-refresh.lock")};
    QUuid runId;
    qsizetype account = -1;
    bool saving = false;
    QTimer stopTimer;

    static void fail(const QString &error) {
        message(error);
        QCoreApplication::exit(1);
    }

    void start(const Options &options) {
        const auto &roots = std::as_const(context.minecraftDirs);
        if (roots.isEmpty()) return fail("请先在 ZML 中登记游戏目录并配置实例。");
        auto path = options.root.isEmpty() ? context.settings.defaultDirectory : options.root;
        if (path.isEmpty() && roots.size() == 1) path = roots.first().dotMinecraftDirectory.absolutePath();
        if (path.isEmpty()) return fail("请用 --root 指定已在 ZML 登记的游戏根目录。");
        const auto root = QDir(path).canonicalPath();
        auto directory = std::find_if(roots.begin(), roots.end(), [&](const DotMinecraft &entry) {
            return !root.isEmpty() && entry.dotMinecraftDirectory.canonicalPath() == root;
        });
        if (directory == roots.end()) return fail("游戏根目录不存在或未在 ZML 登记。");
        const auto &instances = directory->instances;
        const auto target = std::find_if(instances.begin(), instances.end(), [&](const Instance &entry) {
            return entry.name() == options.instance;
        });
        if (target == instances.end()) return fail("在所选游戏目录中找不到该实例，请检查 --instance 和 --root。");

        if (target->useSandbox) return fail("--launch 不支持沙盒，请从图形界面启动此实例。");
        const auto &profiles = std::as_const(context.OnlineProfiles);
        const auto id = target->selectedOnlineAccount.isEmpty() ? context.settings.defaultAccount
                                                               : target->selectedOnlineAccount;
        if (profiles.isEmpty()) return fail("请先在 ZML「账户中心」中登录微软账号。");
        if (id.isEmpty() && profiles.size() != 1)
            return fail("有多个微软账号，请在 ZML 中为此实例选择账号或设置默认账号。");
        for (qsizetype i = 0; i < profiles.size(); ++i) {
            if (id.isEmpty() || profiles[i].uuid.toString(QUuid::Id128).compare(id, Qt::CaseInsensitive) == 0) {
                account = i;
                break;
            }
        }
        if (account < 0 || profiles[account].uuid.isNull() || profiles[account].refreshToken.isEmpty())
            return fail("原启动账号不可用，请在 ZML 中重新登录或选择账号。");

        // 仅对本次快照强制 JNI，保留目录和实例在 GUI 中的启动偏好。
        auto host = *directory;
        auto instance = *target;
        host.launchMode = "jni";
        instance.useGraalVM = false;
#ifdef Q_OS_LINUX
        // 此进程只承载一次游戏，直接给将要加载的图形库设置 PRIME 环境。
        if (instance.usePrimeRun) {
            zml::applyPrimeEnvironment([](const char *name, const char *value) { qputenv(name, value); });
        }
#endif
        const auto result = sessions.start(host, instance, profiles[account]);
        if (!result) fail(result.error());
    }

    void saveRefresh(const MicrosoftOnlineProfile &profile) {
        const auto &original = context.OnlineProfiles.at(account);
        if (profile.uuid != original.uuid || !profile.launchAccount()) {
            sessions.failRefresh(runId, "刷新后的账号不匹配或登录已过期。");
            return;
        }
        // 网络验证期间 GUI 可能已经增删账号或轮换凭据。重新读取后按 UUID 合并，
        // 避免旧列表覆盖其他账号。文件消失时读操作保留当前列表，因此先清空。
        const auto previousToken = original.refreshToken;
        saving = true;
        context.OnlineProfiles.clear();
        if (!context.reloadOnlineProfiles()) {
            sessions.failRefresh(runId, "无法重新读取微软账号。");
            return;
        }
        context.whenOnlineProfilesReady([this, previousToken, profile](bool ok, const QString &) {
            const auto persisted = context.OnlineProfiles;
            const auto it = std::find_if(persisted.begin(), persisted.end(), [&](const auto &item) {
                return item.uuid == profile.uuid;
            });
            if (!ok || it == persisted.end() || it->refreshToken != previousToken) {
                sessions.failRefresh(runId, "验证期间账号已更改或无法读取，请重新启动。");
                return;
            }
            account = it - persisted.begin();
            context.OnlineProfiles[account] = profile;
            context.saveOnlineProfiles([this](bool saved, const QString &) {
                saving = false;
                refreshLock.unlock();
                if (!saved) sessions.failRefresh(runId, "无法将登录信息保存到系统钥匙串，请检查钥匙串和配置目录。");
                else if (interrupted) sessions.stopAll();
                else sessions.resumeAfterRefresh(runId, context.OnlineProfiles.at(account));
            }, persisted);
        });
    }

public:
    Launch(DownloadManager &downloads, MinecraftAuthSession &session)
        : sessions(context, downloads), auth(session) {
        refreshLock.setStaleLockTime(0);
        connect(&sessions, &RunSessionManager::refreshRequired, this, [this](QUuid id, QUuid uuid) {
            runId = id;
            const auto &profile = context.OnlineProfiles.at(account);
            if (uuid != profile.uuid || !refreshLock.tryLock(0)) {
                sessions.failRefresh(id, "无法刷新原账号，请检查账号或等待另一个 CLI 完成认证。");
                return;
            }
            auth.refresh(profile);
        });
        connect(&auth, &MinecraftAuthSession::failed, this, [this](const QString &error) {
            sessions.failRefresh(runId, error);
        });
        connect(&auth, &MinecraftAuthSession::authenticated, this, &Launch::saveRefresh);
        auto &controller = sessions.firstView().controller();
        // --launch 只运行一次，让 Steam 等调用方跟踪的 PID 就是游戏宿主 PID。
        // GUI 自行管理会话，无需维持这种 PID 关系。每次使用独立宿主才能重复创建 JVM。
        controller.useCurrentProcessForJni();
        connect(&controller, &OfflineLaunchController::sendLog, this,
                [](const QByteArray &data) { output(stdout, data); });
        connect(&sessions, &RunSessionManager::sessionChanged, this,
                [last = QString{}](RunSession *entry) mutable {
            if (entry->status() != last && entry->error().isEmpty()) message(entry->status());
            last = entry->status();
        });
        connect(&sessions, &RunSessionManager::sessionFinished, this, [this](QUuid id, int code) {
            if (const auto *entry = sessions.find(id); entry && !entry->error().isEmpty())
                message(entry->error());
            QCoreApplication::exit(code == -1 ? 1 : code);
        });
        connect(&stopTimer, &QTimer::timeout, this, [this] {
            if (!interrupted || saving) return;
            if (sessions.activeCount()) sessions.stopAll();
            else QCoreApplication::exit(1);
        });
    }

    void begin(const Options &options) {
        stopTimer.start(100);
        context.whenOnlineProfilesReady([this, options](bool ok, const QString &) {
            if (!ok) return fail("读取微软账号失败，请检查系统钥匙串和游戏账号配置。");
            if (!interrupted) start(options);
        });
    }
};
}

bool JniHostCli::requested(int argc, char **argv) {
    return argc >= 2 && std::strcmp(argv[1], "--launch") == 0;
}

int JniHostCli::run(QCoreApplication &app, DownloadManager &downloads, MinecraftAuthSession &auth) {
#ifdef Q_OS_WIN
    if (_fileno(stdout) < 0 || _fileno(stderr) < 0) AttachConsole(ATTACH_PARENT_PROCESS);
#endif
    const auto args = app.arguments().mid(2);
    if (args.size() == 1 && (args.first() == "-h" || args.first() == "--help")) {
        output(stdout, usage);
        return 0;
    }
    const auto options = parse(args);
    if (!options) {
        output(stderr, usage);
        return 2;
    }
    QCoreApplication::setApplicationName("ZML Launcher");
    std::signal(SIGINT, interrupt);
    std::signal(SIGTERM, interrupt);
    Launch launch(downloads, auth);
    QTimer::singleShot(0, &launch, [&] { launch.begin(*options); });
    const int code = app.exec();
    return interrupted ? 128 + interrupted : code;
}
