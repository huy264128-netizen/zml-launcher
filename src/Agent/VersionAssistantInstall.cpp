#include "Download/DownloadManager.hpp"
#include "InstallVersion/ManagedInstall.hpp"
#include "VersionAssistantInternal_p.hpp"
#include <QThread>
#include <QTimer>
#include <QtConcurrentRun>
#include <algorithm>

namespace zml::agent::detail::versions {
namespace {
QJsonObject failed(QJsonObject reason) {
  reason["status"] = "failed";
  reason["completed"] = true;
  return reason;
}

// 状态由同一下载服务持有。只存本实例最近一次的计数和脱敏回执，
// 不保存 URL、凭据、任务指针、审批权或可重放请求。
class Report final : public QObject {
public:
  explicit Report(const Scope &scope, const QString &action)
      : QObject(scope.downloads), id(scope.ref("report")),
        data{{"action", action}, {"status", "running"}, {"stage", "checking"}} {
  }
  QString id;
  QJsonObject data;
  void complete(const QJsonObject &result) {
    data = result;
    QTimer::singleShot(15 * 60 * 1000, this, &QObject::deleteLater);
  }
  static Report *latest(const Scope &scope) {
    if (!scope.downloads)
      return nullptr;
    const auto key = scope.ref("report");
    const auto &items = scope.downloads->children();
    for (auto it = items.crbegin(); it != items.crend(); ++it)
      if (auto *item = dynamic_cast<Report *>(*it); item && item->id == key)
        return item;
    return nullptr;
  }
};

bool available(const Scope &scope) {
  if (!scope.valid() || !QCoreApplication::instance() ||
      QThread::currentThread() != QCoreApplication::instance()->thread())
    return false;
  for (const auto &directory : std::as_const(scope.context->minecraftDirs)) {
    if (directory.dotMinecraftDirectory.absolutePath() !=
        scope.root.absolutePath())
      continue;
    for (const auto &item : directory.instances)
      if (item.directory.absolutePath() == scope.folder.path &&
          item.versionAsInstance == scope.asVersion &&
          item.name() == scope.name && item.selectedJvm == scope.selectedJvm &&
          item.useGraalVM == scope.native &&
          bool(item.usingVersion) == bool(scope.current) &&
          (!scope.current || item.usingVersion->directory.absolutePath() ==
                                 scope.current->directory.absolutePath()) &&
          sameSpec(scope.required, item.requiredVersion))
        return true;
  }
  return false;
}

bool unchanged(const Plan &plan) {
  auto snapshot = readSettings(*plan.scope);
  return snapshot && snapshot->directory == plan.before.directory &&
         snapshot->stamp == plan.before.stamp;
}

bool approvedVersion(const Plan &plan) {
  if (!plan.dependency)
    return true;
  auto entry = inspectVersion(*plan.scope, plan.dependency->version);
  return entry && entry->stamp == plan.dependency->stamp;
}

class Operation final : public QObject {
public:
  Operation(QObject *owner, Plan request, std::stop_token stop,
            ToolCompletion complete)
      : QObject(owner), plan(std::move(request)), scope(*plan.scope),
        token(stop), done(std::move(complete)), root(*scope.context),
        onStop(stop, [this] {
          QMetaObject::invokeMethod(
              this, [this] { interrupt(); }, Qt::QueuedConnection);
        }) {}

  ~Operation() override {
    // GameInstaller 在其子任务持有 Version 引用期间先析构，随后才释放值快照。
    delete installer;
    delete javaInstaller;
    if (done && report)
      report->complete(interrupted());
  }

  void begin() {
    if (token.stop_requested() || !available(scope))
      return finish(failed(stale()));
    if (scope.downloads && scope.downloads->thread() != thread())
      return finish(failed(unavailable()));
    held = scope.folder.reserveFiles();
    if (!held)
      return finish(failed(error(QCoreApplication::translate(
          "Agent", "实例正在运行、备份、同步或被占用，请结束后再试。"))));
    // 启动租约会在首次保存前安全创建版本实例的 zml 目录。
    if (scope.asVersion && !plan.before.directory) {
      const auto created =
          directoryIdentity(QFileInfo(QDir(scope.folder.path).filePath("zml"))
                                .filesystemFilePath());
      if (!created)
        return finish(failed(stale()));
      plan.before.directory = *created;
    }
    if (scope.downloads) {
      if (auto *last = Report::latest(scope))
        last->deleteLater();
      report = new Report(scope, plan.action);
      connect(scope.downloads, &QObject::destroyed, this,
              [this] { finish(failed(unavailable())); });
    }
    for (const auto &entry : std::as_const(scope.context->minecraftDirs))
      if (entry.dotMinecraftDirectory.absolutePath() ==
          scope.root.absolutePath()) {
        root = entry;
        break;
      }
    // 依赖哈希校验可能耗时；保留当前实例租约，工作线程只读值快照。
    (void)QtConcurrent::run([plan = plan, token = token] {
      if (token.stop_requested() || !unchanged(plan) || !approvedVersion(plan))
        return false;
      if (plan.action == "repair") {
        auto check = repairPlan(*plan.scope, *plan.dependency, token);
        check.remove("previewOnly");
        return check == plan.summary;
      }
      return true;
    }).then(this, [this](bool valid) {
      if (!done)
        return;
      if (!valid || !canCommit())
        return finish(failed(stale()));
      if (plan.runtime)
        installJava();
      else if (plan.install || plan.action == "repair")
        installGame();
      else if (plan.action == "switch")
        associate(plan.dependency->version);
      else
        save({});
    });
  }

private:
  Plan plan;
  const Scope &scope;
  std::stop_token token;
  ToolCompletion done;
  DotMinecraft root;
  std::shared_ptr<const void> held;
  QPointer<Report> report;
  GameInstaller *installer = nullptr;
  java::JavaRuntimeInstaller *javaInstaller = nullptr;
  std::stop_callback<std::function<void()>> onStop;

  bool canCommit() const {
    return done && !token.stop_requested() && available(scope) &&
           unchanged(plan);
  }

  QJsonObject interrupted() const {
    return {{"kind", "version"},
            {"action", plan.action},
            {"status", "interrupted"},
            {"completed", false},
            {"error",
             QCoreApplication::translate(
                 "Agent",
                 "操作已中断，已提交的缓存可能保留，请重新检查实例状态。")}};
  }

  void interrupt() {
    if (!done)
      return;
    auto result = interrupted();
    if (installer) {
      result["cacheMayRemain"] = true;
      delete std::exchange(installer, nullptr);
    }
    if (javaInstaller)
      javaInstaller->cancel();
    finish(std::move(result));
  }

  void progress(const QString &stage, qint64 completed = 0, qint64 total = 0,
                const QString &unit = {}) {
    if (!report || !done)
      return;
    auto &data = report->data;
    data["stage"] = stage;
    data["completedUnits"] = completed;
    data["totalUnits"] = total;
    data["unit"] = unit;
  }

  void finish(QJsonObject result) {
    if (!done)
      return;
    const auto notify = std::exchange(done, {});
    const auto callback = scope.refresh;
    const auto path = scope.root.absolutePath();
    const bool ok = result["status"] == "applied";
    result["action"] = plan.action;
    result["kind"] = "version";
    if (!ok && (installer || javaInstaller))
      result["cacheMayRemain"] = true;
    if (report)
      report->complete(result);
    held.reset();
    const auto stop = token;
    auto *context = scope.context;
    deleteLater();
    if (ok || result["associationWritten"].toBool()) {
      if (callback)
        callback(path, {});
      else
        for (auto &directory : context->minecraftDirs)
          if (directory.dotMinecraftDirectory.absolutePath() == path) {
            zml::instances::refreshInstances(directory);
            break;
          }
    }
    if (!stop.stop_requested())
      notify(std::move(result));
  }

  void success() {
    auto result = plan.summary;
    result["status"] = "applied";
    result["changed"] = true;
    result["completed"] = true;
    finish(std::move(result));
  }

  void save(const QString &home) {
    if (!canCommit() || !approvedVersion(plan) ||
        !saveSettings(plan, home, token))
      return finish(failed(stale()));
    success();
  }

  bool mayRegisterJava() const {
    if (!canCommit() || !approvedVersion(plan) ||
        javaListStamp(scope) != plan.javaList)
      return false;
    auto &context = *scope.context;
    const auto selected = java::targetFor(context, plan.runtime->major);
    return selected && selected->key() == plan.runtime->key() &&
           context.launcherProfileDir.absolutePath() ==
               scope.profile.absolutePath() &&
           context.javaConfig == scope.profile.filePath("java.json");
  }

  void installJava() {
    if (!scope.downloads || !scope.bindJava)
      return finish(failed(unavailable()));
    if (!mayRegisterJava())
      return finish(failed(stale()));
    javaInstaller =
        new java::JavaRuntimeInstaller(*scope.context, *scope.downloads, this);
    scope.bindJava(*javaInstaller, [this] { return mayRegisterJava(); });
    connect(javaInstaller, &java::JavaRuntimeInstaller::progress, this,
            [this](const QString &, qint64 current, qint64 total) {
              progress("java", current, total, "bytes");
            });
    connect(javaInstaller, &java::JavaRuntimeInstaller::installed, this,
            [this](const QString &home, bool reused) {
              plan.summary["reused"] = reused;
              plan.summary["registered"] = true;
              save(home);
            });
    connect(javaInstaller, &java::JavaRuntimeInstaller::failed, this, [this] {
      finish(failed(error(QCoreApplication::translate(
          "Agent", "Java 下载、校验或登记失败，未切换实例。请检查下载中心和 "
                   "Java 设置。"))));
    });
    if (scope.taskAdded)
      connect(javaInstaller, &java::JavaRuntimeInstaller::taskAdded, this,
              scope.taskAdded);
    progress("java");
    javaInstaller->install(plan.runtime->major);
  }

  // 启动器按扫描顺序选择第一份匹配规格的托管版本。审批期间另一个
  // 窗口补装了同一规格时，不新建第二份，也不允许关联到不同目录。
  bool conflicts(const VersionSpec &spec,
                 const Version *chosen = nullptr) const {
    for (const auto &directory : std::as_const(scope.context->minecraftDirs)) {
      if (directory.dotMinecraftDirectory.absolutePath() !=
          scope.root.absolutePath())
        continue;
      for (const auto &entry : directory.versions)
        if (entry.canUseForIndependentInstance() && sameSpec(entry.spec, spec))
          return !chosen || chosen->directory.absolutePath() !=
                                entry.directory.absolutePath();
    }
    return false;
  }

  void associate(const Version &version) {
    if (!canCommit() || scope.asVersion ||
        !version.canUseForIndependentInstance() ||
        conflicts(version.spec, &version))
      return finish(failed(stale()));
    // storeInstance 在自身事务里取得安装、生命周期、云同步锁。
    // 交还启动租约后重新持有同一实例的模组锁，并重新核对预览。
    held.reset();
    auto lock = InstanceModLock::acquire(QDir(scope.folder.path));
    auto checked = inspectVersion(scope, version);
    if (!lock || !checked || !canCommit() ||
        (plan.dependency && plan.dependency->stamp != checked->stamp))
      return finish(failed(stale()));
    auto required = version.spec;
    required.managed = false;
    const bool saved = root.storeInstance(scope.name, required, false, version,
                                          false, {}, {}, *lock)
                           .has_value();
    lock->reset();
    if (!saved)
      return finish(failed(error(QCoreApplication::translate(
          "Agent", "未能保存版本关联，请检查游戏目录占用状态。已下载的托管版本"
                   "可能保留。"))));
    for (const auto &item : std::as_const(root.instances))
      if (item.directory.absolutePath() == scope.folder.path &&
          item.usingVersion &&
          item.usingVersion->directory.absolutePath() ==
              version.directory.absolutePath() &&
          sameSpec(item.requiredVersion, version.spec)) {
        plan.summary["requiredMajor"] = version.requiredJavaMajorVersion();
        plan.summary["verifiedDependencies"] = plan.install.has_value();
        plan.summary["javaSelectionChanged"] = false;
        return success();
      }
    auto failure = failed(stale());
    failure["associationWritten"] = true;
    finish(std::move(failure));
  }

  void verify(const Version &installed, bool repair) {
    progress("verifying");
    const auto source = plan.scope;
    const bool preserve = repair && plan.summary["localClientMismatch"].toBool();
    (void)QtConcurrent::run([source, installed, preserve, token = token] {
      const auto version = inspectVersion(*source, installed);
      if (!version || token.stop_requested())
        return false;
      auto cancel = std::make_shared<std::atomic_bool>(false);
      std::stop_callback stop(token, [cancel] { *cancel = true; });
      auto result = GameInstaller::checkInstallation(source->root,
                                                     version->version, cancel);
      return result && !result->repairCandidates() &&
             result->localClientMismatch == preserve;
    }).then(this, [this, installed, repair, preserve](bool valid) {
      if (!valid || !canCommit())
        return finish(failed(stale()));
      if (!repair)
        return associate(installed);
      plan.summary = {
          {"invalidBefore", plan.summary["missingOrInvalid"].toInteger()},
          {"missingOrInvalid", int(preserve)},
          {"localClientMismatch", preserve},
          {"dependenciesVerified", true},
          {"verified", !preserve}};
      success();
    });
  }

  void failure() {
    finish(failed(error(QCoreApplication::translate(
        "Agent", "版本安装或修复未完成。请检查下载中心、清单来源、校验结果和安"
                 "装锁。"))));
  }

  void installGame() {
    if (!scope.downloads || !scope.bind)
      return finish(failed(unavailable()));
    if (plan.install && conflicts(plan.install->spec))
      return finish(failed(stale()));
    installer = new GameInstaller(*scope.downloads, this, false);
    scope.bind(
        *installer,
        [plan = plan, token = token](const Version &version) {
          if (token.stop_requested() || !plan.dependency || !unchanged(plan) ||
              !approvedVersion(plan))
            return false;
          const auto &expected = plan.dependency->version;
          return version.directory.absolutePath() ==
                     expected.directory.absolutePath() &&
                 version.spec == expected.spec &&
                 version.resolvedJson() == expected.resolvedJson();
        },
        [source = plan.scope, token = token](const QUrl &url) {
          return !token.stop_requested() && trustedSource(url) &&
                 source->valid();
        });
    if (scope.taskAdded)
      connect(installer, &GameInstaller::installationTaskAdded, this,
              [added = scope.taskAdded](const QString &,
                                        const DownloadTaskPtr &task) {
                added(task);
              });
    connect(installer, &GameInstaller::installationProgress, this,
            [this](const QString &, qint64 current, qint64 total) {
              progress(plan.install ? "installing" : "repairing", current,
                       total, "files");
            });
    if (!plan.install) {
      connect(installer, &GameInstaller::installationFailed, this,
              [this] { failure(); });
      connect(installer, &GameInstaller::installationFinished, this,
              [this] { verify(plan.dependency->version, true); });
      auto &version = plan.dependency->version;
      installer->installJson(root, version, version.IsManaged);
      return;
    }
    progress("catalog");
    loadCatalog(*installer, plan.install->loader, [this](bool ok) {
      if (!ok || !canCommit() || conflicts(plan.install->spec) ||
          !stillListed(*installer, *plan.install))
        return failure();
      auto *managed =
          new ManagedInstall(*installer, root, plan.install->spec, this);
      connect(managed, &ManagedInstall::failed, this, [this] { failure(); });
      connect(managed, &ManagedInstall::succeeded, this,
              [this](const Version &version) { verify(version, false); });
      progress("installing");
      managed->start();
    });
  }
};
} // namespace

ToolReview review(Plan plan) {
  auto used = std::make_shared<std::atomic_bool>(false);
  return {plan.title, plan.details, plan.confirm,
          [plan = std::move(plan), used](QObject *owner, std::stop_token token,
                                         ToolCompletion done) {
            if (!owner || token.stop_requested() || used->exchange(true) ||
                owner->thread() != QThread::currentThread() ||
                !available(*plan.scope))
              return done(failed(stale()));
            auto *operation =
                new Operation(owner, plan, token, std::move(done));
            operation->begin();
          }};
}

ToolSpec statusTool(Bound scope) {
  return {
      "version_status",
      QCoreApplication::translate("Agent", "查看安装和修复结果"),
      QStringLiteral("本机当前实例最近 15 分钟内的 Java、版本或依赖操作状态。"
                     "running 仅表示处理中，interrupted 表示结果不确定。"),
      QCoreApplication::translate("Agent",
                                  "查看刚才的安装或依赖修复是否完成。"),
      {},
      {},
      {},
      [scope](QObject *, const auto &, auto, ToolCompletion done) {
        if (!scope->valid() || !scope->downloads ||
            scope->downloads->thread() != QThread::currentThread())
          return done(unavailable());
        const auto *latest = Report::latest(*scope);
        done(latest ? latest->data
                    : QJsonObject{{"status", "no_recent_operation"}});
      }};
}
} // namespace zml::agent::detail::versions
