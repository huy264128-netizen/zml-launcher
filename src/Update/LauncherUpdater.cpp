#include "Update/LauncherUpdater.hpp"
#include "Download/DownloadManager.hpp"
#include "IO/LimitedHttp.hpp"
#include "ReleasePackage_p.hpp"
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFutureWatcher>
#include <QPointer>
#include <QTemporaryDir>
#include <QTimer>
#include <QtConcurrentRun>
#include <utility>

#ifndef ZML_RELEASE_VERSION
#define ZML_RELEASE_VERSION "0.0.0"
#endif

namespace {
bool terminal(const DownloadTaskPtr &task) {
    using State = DownloadTask::State;
    return task->state() == State::Failed || task->state() == State::Removed || task->state() == State::Complete;
}
}

LauncherUpdater::LauncherUpdater(DownloadManager &downloads, QObject *parent)
    : QObject(parent), downloads(downloads) {
#ifndef ZML_UPDATE_TESTS
    target = QCoreApplication::applicationFilePath();
#endif
    connect(&downloads, &DownloadManager::taskChanged, this, &LauncherUpdater::inspect);
}

LauncherUpdater::~LauncherUpdater() {
    zml::http::cancel(reply, this);
    if (auto active = std::exchange(transfer, {})) downloads.cancelTask(active);
}

QString LauncherUpdater::installedVersion() {
    return QStringLiteral(ZML_RELEASE_VERSION);
}

QString LauncherUpdater::repository() {
    return QStringLiteral("huy264128-netizen/zml-launcher");
}

QString LauncherUpdater::packageName() {
    const auto arch = QSysInfo::buildCpuArchitecture();
#ifdef Q_OS_WIN
    if (arch == "x86_64") return "zml-windows-x64.zip";
#else
    if (arch == "x86_64") return "zml-linux-x64.zip";
    if (arch == "arm64") return "zml-linux-arm64.zip";
#endif
    return {};
}

#ifdef ZML_UPDATE_TESTS
void LauncherUpdater::useLoopback(quint16 port, QString testTarget) {
    testPort = port;
    target = std::move(testTarget);
}
#endif

void LauncherUpdater::setState(State value, const QString &message) {
    phase = value;
    status = message;
    emit stateChanged();
}

void LauncherUpdater::check() {
    if (phase != State::Idle && phase != State::Current && phase != State::Error && phase != State::Available)
        return;
    latest = {};
    percent = -1;
    const auto path = "/repos/" + repository() + "/releases/latest";
#ifdef ZML_UPDATE_TESTS
    if (!testPort) return setState(State::Error, QStringLiteral("请先配置本地模拟服务。"));
    const auto url = QUrl(QString("http://127.0.0.1:%1").arg(testPort) + path);
#else
    const auto url = QUrl("https://api.github.com" + path);
#endif
    auto request = zml::http::request(url);
    request.setRawHeader("Accept", "application/vnd.github+json");
    reply = network.get(request);
    zml::http::receive(reply, this, 1024 * 1024, [this](const auto &response) {
        reply = nullptr;
        if (response.status == 404)
            return setState(State::Error, tr("项目暂无可访问的稳定发行版。"));
        if (response.status == 403 || response.status == 429)
            return setState(State::Error, tr("GitHub 拒绝了检查请求或已达到访问限额，请稍后重试。"));
        if (!response.ok() || response.status != 200)
            return setState(State::Error, tr("无法获取 GitHub 发行信息，请检查网络和证书后重试。"));
        auto parsed = zml::updates::parseLatest(response.body);
        if (!parsed) return setState(State::Error, parsed.error());
        if (!*parsed) return setState(State::Current, tr("未发现比当前版本更新的稳定版。"));
        latest = **parsed;
        setState(State::Available, tr("可下载稳定版 %1。下载后仍需确认安装。").arg(latest.version));
    });
    setState(State::Checking, tr("正在检查 GitHub Releases…"));
}

void LauncherUpdater::download() {
    if (phase != State::Available) return;
    staging = std::make_shared<QTemporaryDir>(QDir::tempPath() + "/zml-update-XXXXXX");
    if (!staging->isValid())
        return setState(State::Error, tr("无法创建更新暂存目录。"));
    const QPointer<LauncherUpdater> guard(this);
    const QPointer<DownloadManager> service(&downloads);
    const auto lease = staging;
    phase = State::Downloading; // 防止登记过程中重复创建下载。
    const auto current = downloads.downloadFor(DownloadTask::Category::LauncherUpdate,
                                               {latest.url.toString()}, lease->path(), latest.fileName);
    if (!service) return;
    if (!current) {
        if (!guard || staging != lease) return;
        staging.reset();
        return setState(State::Error, tr("无法开始下载启动器更新。请在「下载中心」检查下载服务后重试。"));
    }
    // 取消只是请求。目录租约保留到任务终态，不影响共享后端的其他任务。
    auto *poll = new QTimer(service);
    QElapsedTimer activity;
    activity.start();
    QObject::connect(poll, &QTimer::timeout, poll, [poll, owner = guard, manager = service,
            task = current, lease, activity, last = qint64{-1}]() mutable {
        if (terminal(task)) {
            if (owner) owner->inspect(task);
            poll->deleteLater();
            return;
        }
        if (task->completedBytes() != last || task->excludesStallTimeout()) {
            last = task->completedBytes();
            activity.restart();
        } else if (owner && owner->transfer == task && activity.elapsed() > 180000) {
            owner->transfer.reset();
            owner->staging.reset();
            manager->cancelTask(task);
            if (owner) owner->setState(State::Error, tr("下载长时间没有进度，已放弃此次更新。"));
            return;
        }
        manager->refreshTask(task);
    });
    poll->start(1000);
    if (!guard || staging != lease || phase != State::Downloading) {
        service->cancelTask(current);
        return;
    }
    transfer = current;
    setState(State::Downloading, tr("正在下载更新包…"));
    if (guard && transfer == current) emit taskAdded(current);
    if (guard && transfer == current) inspect(current);
}

void LauncherUpdater::inspect(const DownloadTaskPtr &task) {
    if (!task || task != transfer || phase != State::Downloading) return;
    if (!terminal(task)) {
        percent = int(qBound<qint64>(0, task->completedBytes(), latest.size) * 100 / latest.size);
        emit stateChanged();
        return;
    }
    const auto state = task->state();
    transfer.reset();
    if (state == DownloadTask::State::Complete) return verify();
    staging.reset();
    setState(State::Error, tr("更新包下载失败或已移除。请在下载中心查看任务后重试。"));
}

void LauncherUpdater::verify() {
    using Result = std::expected<zml::updates::Prepared, QString>;
    auto *watcher = new QFutureWatcher<Result>(this);
    connect(watcher, &QFutureWatcher<Result>::finished, this, [this, watcher, lease = staging] {
        watcher->deleteLater();
        if (phase != State::Verifying || lease != staging) return;
        staging.reset();
        const auto result = watcher->result();
        if (!result) return setState(State::Error, result.error());
        executable = result->executable;
        originalHash = result->originalHash;
        setState(State::Ready, tr("SHA-256、包内版本和平台校验通过。确认后安装，重启生效。"));
    });
    watcher->setFuture(QtConcurrent::run([lease = staging, release = latest, path = target] {
        return zml::updates::prepare(release, lease->filePath(release.fileName), path);
    }));
    setState(State::Verifying, tr("正在核对 SHA-256、版本和平台…"));
}

void LauncherUpdater::cancel() {
    if (phase == State::Applying || phase == State::Installed) return;
    zml::http::cancel(reply, this);
    auto active = std::exchange(transfer, {});
    staging.reset();
    executable.clear();
    originalHash.clear();
    latest = {};
    const QPointer<LauncherUpdater> guard(this);
    if (active) downloads.cancelTask(active);
    if (guard) setState(State::Idle, tr("已取消更新。"));
}

void LauncherUpdater::installConfirmed() {
    if (phase != State::Ready || executable.isEmpty() || originalHash.isEmpty()) return;
    using Result = std::expected<QString, QString>;
    auto *watcher = new QFutureWatcher<Result>(this);
    connect(watcher, &QFutureWatcher<Result>::finished, this, [this, watcher] {
        watcher->deleteLater();
        const auto result = watcher->result();
        if (!result) return setState(State::Error, result.error());
        setState(State::Installed, tr("已安装 %1，请退出并重新打开启动器。\n旧版备份保存在 %2")
            .arg(latest.version, QDir::toNativeSeparators(*result)));
    });
    zml::updates::Prepared prepared{std::move(executable), std::move(originalHash)};
    watcher->setFuture(QtConcurrent::run([path = target, prepared = std::move(prepared)] {
        return zml::updates::install(path, prepared);
    }));
    setState(State::Applying, tr("正在备份原程序并安装新版…"));
}
