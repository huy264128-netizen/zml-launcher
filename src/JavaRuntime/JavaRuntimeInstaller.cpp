#include "JavaPackage_p.hpp"
#include "AppContext/JvmScanner.hpp"
#include "Download/DownloadManager.hpp"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFutureWatcher>
#include <QLockFile>
#include <QTemporaryDir>
#include <QTimer>
#include <QtConcurrentRun>

namespace zml::java {
namespace {
struct Plan {
    Package package;
    std::optional<Installation> existing;
};

Result<Plan> inspectManifest(const QDir &workspace, const QDir &root, const Target &target,
                             const Cancellation &cancelled) {
    const QFileInfo info(workspace.filePath("temurin.json"));
    QFile input(info.filePath());
    if (!info.isFile() || info.isSymLink() || info.size() > manifestLimit || !input.open(QIODevice::ReadOnly))
        return std::unexpected(QCoreApplication::translate("JavaRuntime", "无法读取 Java 清单，或清单过大。"));
    auto package = parseManifest(input.read(manifestLimit + 1), target);
    if (!package) return std::unexpected(package.error());
    auto existing = checkInstalled(root, *package, cancelled);
    if (!existing) return std::unexpected(existing.error());
    if (*existing) {
        auto result = publish(root, *package, **existing, cancelled);
        if (!result) return std::unexpected(result.error());
    }
    return Plan{std::move(*package), std::move(*existing)};
}

Result<void> registerRuntime(AppContext &context, const QDir &home) {
    const auto runtime = JvmScanner::inspect(home);
    if (!runtime) return std::unexpected(QCoreApplication::translate("JavaRuntime", "新安装的 Java 已不可用。"));
    auto list = context.jvmList;
    JvmScanner::merge(list, {*runtime});
    // 同一个 JAVA_VERSION 的不同 build 在 release 中可能无法区分。新校验的版本排在前面。
    for (qsizetype i = 0; i < list.size(); ++i) {
        if (list.at(i).path == runtime->path) {
            list.move(i, 0);
            break;
        }
    }
    const QFileInfo config(context.javaConfig);
    if (config.isSymLink() || config.isJunction())
        return std::unexpected(QCoreApplication::translate("JavaRuntime", "Java 列表配置不能使用链接。"));
    ArrayConfigManager<jvmInfo> manager(context.javaConfig, list);
    ConfigWriteBatch batch;
    if (auto staged = manager.stage(batch); !staged) return staged;
    if (auto saved = batch.commit(); !saved) return saved;
    context.jvmList = std::move(list);
    return {};
}
} // namespace

// 任务由 DownloadManager 持有。即便对话框已关闭，也不能提前销毁 aria2 正在写入的目录。
class InstallJob final : public QObject {
  Q_DECLARE_TR_FUNCTIONS(zml::java::InstallJob)
public:
    explicit InstallJob(JavaRuntimeInstaller &installer)
        : QObject(&installer.downloads), owner(&installer), manager(&installer.downloads) {
        timer.setInterval(400);
        connect(&timer, &QTimer::timeout, this, [this] {
            const auto current = task;
            if (!current || !manager) return;
            const QPointer<InstallJob> guard(this);
            manager->refreshTask(current);
            if (guard && task == current) inspect();
        });
        connect(manager, &DownloadManager::taskChanged, this, [this](const DownloadTaskPtr &changed) {
            if (task && task == changed) inspect();
        });
        connect(manager, &QObject::destroyed, this, [this] {
            abort(tr("下载服务已关闭，无法继续安装 Java。"));
        });
    }

    ~InstallJob() override { *cancelled = true; }

    void start(int minimum) {
        if (!owner) return;
        if (owner->approveRegistration && !owner->approveRegistration()) {
            abort(tr("Java 安装目标或配置已变化，请重新确认。"));
            return;
        }
        const auto selected = targetFor(owner->context, minimum);
        if (!selected) { abort(selected.error()); return; }
        target = *selected;
        root = runtimeRoot(owner->context);
        const QFileInfo info(root.absolutePath());
        if (info.isSymLink() || info.isJunction() || !root.mkpath(".") || root.canonicalPath().isEmpty()) {
            abort(tr("无法创建 Java 运行时目录，或该路径是链接。"));
            return;
        }
        root = QDir(root.canonicalPath());
        lock = std::make_unique<QLockFile>(root.filePath(target.key() + ".lock"));
        lock->setStaleLockTime(0);
        if (!lock->tryLock()) { abort(tr("此版本 Java 正在安装或安装目录不可写。")); return; }
        staging = std::make_shared<QTemporaryDir>(root.filePath(".download-XXXXXX"));
        if (!staging->isValid()) { abort(tr("无法创建 Java 下载暂存目录。")); return; }
        fetch(target.manifestUrl(), "temurin.json");
    }

    void abort(const QString &message = {}) {
        *cancelled = true;
        const auto receiver = detach();
        const auto current = task;
        if (manager && current) manager->cancelTask(current);
        if (receiver && !message.isEmpty()) emit receiver->failed(message);
    }

private:
    QPointer<JavaRuntimeInstaller> owner;
    QPointer<DownloadManager> manager;
    std::unique_ptr<QLockFile> lock;
    std::shared_ptr<QTemporaryDir> staging;
    Cancellation cancelled = std::make_shared<std::atomic_bool>(false);
    QDir root;
    Target target;
    std::optional<Package> package;
    DownloadTaskPtr task;
    QTimer timer;
    QElapsedTimer activity;
    qint64 lastBytes = -1;
    bool worker = false;

    QPointer<JavaRuntimeInstaller> detach() {
        const auto receiver = owner;
        owner.clear();
        if (receiver) receiver->job.clear();
        if (!worker) {
            lock.reset();
            if (!task) deleteLater();
        }
        return receiver;
    }

    void finish(const Installation &installation) {
        if (!owner) return;
        if (owner->approveRegistration && !owner->approveRegistration()) {
            abort(tr("Java 安装目标或配置已变化，请重新确认。"));
            return;
        }
        const auto path = installation.home.absolutePath();
        if (auto result = registerRuntime(owner->context, installation.home); !result) {
            abort(tr("已安装至 %1，但无法登记到 Java 列表。可重试或手动添加该目录。\n%2")
                  .arg(QDir::toNativeSeparators(path), result.error()));
            return;
        }
        if (const auto receiver = detach()) emit receiver->installed(path, installation.reused);
    }

    template<class Work, class Done>
    void background(Work work, Done done) {
        if (!owner) return;
        using T = std::invoke_result_t<Work>;
        worker = true;
        auto *watcher = new QFutureWatcher<T>(this);
        connect(watcher, &QFutureWatcher<T>::finished, this,
                [this, watcher, done = std::move(done)]() mutable {
            worker = false;
            watcher->deleteLater();
            if (!owner) { detach(); return; }
            auto result = watcher->result();
            if (!result) { abort(result.error()); return; }
            done(std::move(*result));
        });
        // 工作线程只持有值快照、取消标志和目录租约。
        watcher->setFuture(QtConcurrent::run([lease = staging, work = std::move(work)] { return work(); }));
    }

    void fetch(const QString &url, const QString &name) {
        if (!owner || !manager) return;
        lastBytes = -1;
        activity.start();
        const QPointer<InstallJob> guard(this);
        worker = true; // taskAdded 中可能同步调用 cancel()，登记结束前不能释放暂存目录。
        const auto current = manager->downloadFor(DownloadTask::Category::Java, {url}, staging->path(), name);
        if (!guard) return;
        worker = false;
        task = current;
        if (!task) { abort(tr("无法创建 Java 下载任务。")); return; }
        timer.start();
        if (owner) emit owner->taskAdded(current);
        else if (manager) manager->cancelTask(current);
        if (guard && task == current) inspect();
    }

    void inspect() {
        using State = DownloadTask::State;
        const auto state = task->state();
        if (state != State::Complete && state != State::Removed && state != State::Failed) {
            if (!owner) return;
            const auto completed = task->completedBytes();
            if (completed != lastBytes || task->excludesStallTimeout()) {
                lastBytes = completed;
                activity.restart();
            }
            const qint64 limit = package ? package->size : manifestLimit;
            if (completed > limit || task->totalBytes() > limit) {
                abort(tr("Java 下载超过预期大小，已放弃安装。"));
                return;
            }
            if (activity.hasExpired(120000)) { abort(tr("Java 下载长时间没有进度，请检查网络并重试。")); return; }
            emit owner->progress(package ? tr("正在下载 Temurin %1…").arg(package->javaVersion)
                                         : tr("正在获取 Adoptium 清单…"),
                                 completed, package ? package->size : task->totalBytes());
            return;
        }
        timer.stop();
        task.clear();
        if (!owner) { detach(); return; }
        if (state == State::Removed) { abort(tr("已取消 Java 下载。")); return; }
        if (state != State::Complete) {
            abort(package ? tr("Java 安装包下载失败，请检查 GitHub 连接后重试。")
                          : tr("获取 Java 清单失败，请检查 Adoptium 连接和下载服务后重试。"));
            return;
        }
        const QDir workspace(staging->path());
        if (!package) {
            emit owner->progress(tr("正在检查清单和已有 Java 文件…"), 0, 0);
            background([workspace, root = root, target = target, cancelled = cancelled] {
                return inspectManifest(workspace, root, target, cancelled);
            }, [this](Plan plan) {
                if (plan.existing) { finish(*plan.existing); return; }
                package = std::move(plan.package);
                fetch(package->url, target.os == "windows" ? "runtime.zip" : "runtime.tar.gz");
            });
        } else {
            emit owner->progress(tr("正在校验 SHA-256、解压并检查 Java 安装…"), 0, 0);
            background([workspace, root = root, package = *package, cancelled = cancelled]() -> Result<Installation> {
                auto installation = unpack(workspace, package, cancelled);
                if (!installation) return std::unexpected(installation.error());
                if (auto saved = publish(root, package, *installation, cancelled); !saved)
                    return std::unexpected(saved.error());
                return installation;
            }, [this](const Installation &installation) { finish(installation); });
        }
    }
};

JavaRuntimeInstaller::JavaRuntimeInstaller(AppContext &context, DownloadManager &downloads, QObject *parent)
    : QObject(parent), context(context), downloads(downloads) {}

JavaRuntimeInstaller::~JavaRuntimeInstaller() { cancel(); }

void JavaRuntimeInstaller::install(int minimum) {
    if (busy()) return;
    job = new InstallJob(*this);
    QTimer::singleShot(0, job, [current = job, minimum] { if (current) current->start(minimum); });
}

void JavaRuntimeInstaller::cancel() {
    if (job) job->abort();
}
} // namespace zml::java
