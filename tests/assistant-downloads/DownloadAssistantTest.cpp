#include "Agent/DownloadAssistant_p.hpp"
#include "AppContext/AppContext.hpp"
#include "Download/AriaManager.hpp"
#include "Download/InstanceTaskObserver_p.hpp"
#include "Download/MirrorRanker.hpp"
#include "File/HardLink.hpp"
#include "InstallVersion/ManagedInstall.hpp"
#include "download/Fixtures.hpp"
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QScopeGuard>
#include <QSemaphore>
#include <QTemporaryDir>
#include <QThreadPool>
#include <QTranslator>
#include <QtConcurrentRun>
#include <QtTest>
#include <limits>

using namespace zml::agent;
namespace {
namespace st = zml::storage;
namespace dl = zml::downloads;
using State = DownloadTask::State;
using Category = DownloadTask::Category;

bool put(const QString &path, const QByteArray &value) {
  QFile file(path);
  return QDir().mkpath(QFileInfo(file).absolutePath()) &&
         file.open(QIODevice::WriteOnly) && file.write(value) == value.size() &&
         file.flush();
}
QByteArray read(const QString &path) {
  QFile file(path);
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}
QString hash(const QByteArray &value) {
  return QString::fromLatin1(
      QCryptographicHash::hash(value, QCryptographicHash::Sha256).toHex());
}

InstanceTarget forGame(const QDir &game) {
  InstanceTarget target;
  target.directory = game.absolutePath();
  target.name = game.dirName();
  target.identity = directoryIdentity(game.filesystemAbsolutePath()).value();
  return target;
}
QJsonObject invoke(const ToolSpec &spec, const QJsonObject &args = {},
                   std::stop_token token = {}) {
  QObject owner;
  QJsonObject result;
  spec.invokeAsync(&owner, args, token,
                   [&](QJsonObject value) { result = std::move(value); });
  if (result.isEmpty() &&
      !QTest::qWaitFor([&] { return !result.isEmpty(); }, 10000))
    qFatal("Unexpected query timeout");
  return result;
}

QJsonObject applyPlan(const ToolReview &review, std::stop_token token = {}) {
  QObject owner;
  QJsonObject result;
  review.apply(&owner, token,
               [&](QJsonObject value) { result = std::move(value); });
  return result;
}

QJsonObject command(const QString &ref, const QString &action = "pause") {
  return {{"taskRef", ref}, {"action", action}};
}
QJsonObject first(const QJsonObject &result) {
  const auto items = result["items"].toArray();
  return items.isEmpty() ? QJsonObject{} : items.first().toObject();
}
QString taskRef(const QJsonObject &result) {
  return first(result)["taskRef"].toString();
}
bool privateData(const QJsonObject &result) {
  const auto wire = QJsonDocument(result).toJson();
  return wire.contains("PRIVATE") || wire.contains("invalid.test") ||
         wire.contains("https://") || wire.contains("http://") ||
         wire.contains(".jar") || wire.contains(".zip") ||
         wire.contains("127.0.0.1") || wire.contains(".modlib") ||
         wire.contains(QDir::tempPath().toUtf8());
}

// 模拟翻译只在界面线程可用，确保同一审批的文案来自同一份翻译。
class UiTranslator final : public QTranslator {
public:
  mutable std::atomic_bool offThread{false};
  bool isEmpty() const override { return false; }
  QString translate(const char *context, const char *source,
                    const char * = nullptr, int = -1) const override {
    if (qstrcmp(context, "Agent") && qstrcmp(context, "DownloadTaskWidget"))
      return {};
    if (QThread::currentThread() != thread()) {
      offThread.store(true);
      return {};
    }
    return QStringLiteral("[UI]") + QString::fromUtf8(source);
  }
};

struct Fixture {
  QTemporaryDir temp;
  QDir root{temp.filePath("game")}, game{root.filePath("instances/Solo")},
      other{root.filePath("instances/Other")};
  FakeDownloads manager;
  int reads = 0;
  std::atomic_int reservations{0};
  detail::StorageInput input{{}, 1, true};
  QMap<QString, ToolSpec> tools;
  Fixture() {
    if (!temp.isValid() || !root.mkpath("zml") ||
        !put(game.filePath("zml/config.json"),
             R"({"minecraftVersion":"1.21"})") ||
        !put(other.filePath("zml/config.json"),
             R"({"minecraftVersion":"1.20"})"))
      qFatal("Cannot create temporary game");
    input.request.roots = {root.absolutePath()};
    input.request.readReferences =
        [](const QString &) -> st::Result<st::References> {
      return st::References{};
    };
    input.request.reserve =
        [this](const QStringList &) -> st::Result<st::Request::Lease> {
      ++reservations;
      return std::unexpected(QStringLiteral("PRIVATE_LEASE_ERROR"));
    };
    tools = forManager(manager, game);
  }

  QMap<QString, ToolSpec> forManager(DownloadManager &downloads,
                                     const QDir &instance) {
    auto target = forGame(instance);
    target.downloadExtensions = detail::downloadTools(target, downloads);
    target.downloadExtensions.append(detail::storagePreview(target, [this] {
      ++reads;
      return input;
    }));
    QMap<QString, ToolSpec> result;
    for (const auto &item : instanceTools(target))
      result.insert(item.name, item);
    return result;
  }
  DownloadTaskPtr task(Category category = Category::Resource,
                       bool observe = true) {
    const auto task = manager.downloadFor(
        category,
        {"https://PRIVATE_HOST.invalid.test/"
         "PRIVATE_NAME?credential=PRIVATE_SIGNED#PRIVATE_FRAGMENT"},
        temp.path(), "PRIVATE_NAME.zip", "PRIVATE_DISPLAY");
    if (observe)
      dl::forInstance(manager, game)(task);
    return task;
  }
  QString library(const QString &stem) const {
    return root.filePath(".modlib/modrinth--" + hash(stem.toUtf8()) +
                         "--PRIVATE_" + stem + ".jar");
  }
  QJsonObject list(const QJsonObject &args = {}) {
    return invoke(tools["download_tasks"], args);
  }
  QJsonObject storage(const QJsonObject &args = {}) {
    return invoke(tools["storage_preview"], args);
  }
  auto preview(const QString &ref, const QString &action = "pause") {
    return tools["control_download"].preview(command(ref, action));
  }
};
} // namespace

class DownloadAssistantTest final : public QObject {
  Q_OBJECT
private slots:
  void contract() {
    Fixture f;
    Agent agent({Protocol::Responses, QUrl("http://127.0.0.1:1/v1"), "local"});
    for (auto name :
         {"download_tasks", "control_download", "storage_preview"}) {
      QVERIFY(f.tools.contains(name));
      const auto &tool = f.tools[name];
      QVERIFY(tool.install(agent));
      QCOMPARE(tool.schema()["additionalProperties"].toBool(true), false);
      if (name != QString("control_download")) {
        QVERIFY(tool.gate && tool.gate({}));
        QVERIFY(!tool.prepare && !tool.run && tool.query);
      }
    }
    QCOMPARE(queryApproval("download_tasks", {}),
             InstanceApproval::DownloadRead);
    QCOMPARE(queryApproval("storage_preview", {}),
             InstanceApproval::StorageRead);
    QCOMPARE(changeApproval("control_download", command("", "pause")),
             InstanceApproval::PauseDownload);
    QCOMPARE(changeApproval("control_download", command("", "resume")),
             InstanceApproval::ResumeDownload);
    QCOMPARE(changeApproval("control_download", command("", "retry")),
             InstanceApproval::ResumeDownload);
    const auto &control = f.tools["control_download"];
    QVERIFY(control.prepare && !control.query && !control.run);
    for (auto name : {"url", "path", "directory", "id", "gid", "command",
                      "force", "selection"}) {
      const QJsonObject args{{name, "PRIVATE"}};
      QVERIFY(f.list(args).contains("error"));
      QVERIFY(f.storage(args).contains("error"));
      auto change = command("d00000000000000000000000");
      change.insert(name, "PRIVATE");
      QVERIFY(!control.preview(change));
    }
    QVERIFY(f.list({{"offset", -1}}).contains("error"));
    QVERIFY(f.list({{"category", "launcherUpdate"}}).contains("error"));
    QVERIFY(f.storage({{"action", "delete"}}).contains("error"));
    QVERIFY(f.storage({{"kind", "localSync"}}).contains("error"));
    QCOMPARE(f.reads, 0);
    for (auto action : {"cancel", "start", "remove", "clear", "delete",
                        "reclaim", "upload", "resume"})
      QVERIFY(!control.preview(command("d00000000000000000000000", action)));
    QVERIFY(!f.tools["storage_preview"].preview({}));
    QVERIFY(!f.tools.contains("storage_reclaim"));
    QVERIFY(f.manager.tasks().isEmpty());
    auto unknown = forGame(f.game);
    unknown.identity.reset();
    QVERIFY(detail::downloadTools(unknown, f.manager).isEmpty());
  }

  void ownership() {
    Fixture f;
    int previous = 0;
    auto bind = dl::forInstance(f.manager, f.game, [&](DownloadTaskPtr item) {
      if (item)
        ++previous;
    });
    auto task = f.task(Category::Mod, false);
    bind(task);
    bind(task);
    QCOMPARE(previous, 2);
    const auto other = f.task(Category::Resource, false);
    dl::forInstance(f.manager, f.other)(other);
    f.task(Category::LauncherUpdate);
    f.task(Category::Manifest);
    f.task(Category::Other);
    f.task(Category::ModUpdate, false);
    auto unscoped = f.manager.downloadFor(
        Category::Game, {"https://invalid.test/game"}, f.game.path(), "Solo");
    QVERIFY(unscoped);
    const auto visible = f.list();
    QCOMPARE(visible["total"].toInt(), 1);
    QCOMPARE(first(visible)["category"].toString(), "mod");
    const auto ref = taskRef(visible);
    QCOMPARE(ref.size(), 24);
    auto others = f.forManager(f.manager, f.other);
    const auto second = invoke(others["download_tasks"]);
    QCOMPARE(second["total"].toInt(), 1);
    QVERIFY(taskRef(second) != ref);
    QVERIFY(!others["control_download"].preview(command(ref)));
    QVERIFY(!f.preview(taskRef(second)));
    QVERIFY(f.list({{"taskRef", taskRef(second)}}).contains("error"));
    const auto plan = f.preview(ref);
    QVERIFY(plan);
    dl::forInstance(f.manager, f.other)(task);
    bind(task);
    QCOMPARE(f.list()["total"].toInt(), 0);
    QCOMPARE(invoke(others["download_tasks"])["total"].toInt(), 1);
    QCOMPARE(applyPlan(*plan)["status"].toString(), "failed");
    QCOMPARE(task->state(), State::Waiting);
    QVERIFY(!privateData(visible));
  }

  void managedInstall() {
    Fixture f;
    AppContext context;
    DotMinecraft root(context);
    root.dotMinecraftDirectory = f.root;
    root.configPath = f.root.filePath("zml");
    for (const auto &directory : {f.game, f.other}) {
      Instance instance(context);
      instance.directory = instance.instanceDirectory = directory;
      instance.minecraftDirectory = f.root;
      instance.requiredVersion.minecraftVersion = "1.21";
      root.instances.append(instance);
    }
    context.minecraftDirs.append(root);
    const auto targets = instanceTargets(context, {&f.manager, {}, {}});
    QCOMPARE(targets.size(), 2);
    const auto query = [](const InstanceTarget &target) {
      for (const auto &tool : instanceTools(target))
        if (tool.name == "download_tasks")
          return invoke(tool);
      return QJsonObject{};
    };
    QObject owner;
    GameInstaller installer(f.manager, nullptr, false);
    installer.completedManifests.set();
    installer.release = {{"1.21",
                          "release",
                          QUrl("https://fixture.invalid.test/PRIVATE.json"),
                          {},
                          {}}};
    auto *job = new ManagedInstall(
        installer, root, root.instances.first().requiredVersion, &owner);
    auto notify = dl::forInstance(f.manager, f.game);
    connect(job, &ManagedInstall::taskAdded, job, notify);
    QSignalSpy forwarded(job, &ManagedInstall::taskAdded);
    QSignalSpy failed(job, &ManagedInstall::failed);

    // 其他版本和清单阶段的下载不能挂到此实例。安装任务由 GameInstaller
    // 自行登记。
    const auto unrelated = f.task(Category::Game, false);
    emit installer.installationTaskAdded("[Managed]1.21", unrelated);
    QCOMPARE(forwarded.size(), 0);
    job->start();
    QTRY_COMPARE_WITH_TIMEOUT(forwarded.size(), 1, 5000);
    emit installer.installationTaskAdded("[Managed]1.20", unrelated);
    QCOMPARE(forwarded.size(), 1);
    const auto own = query(targets.first());
    QVERIFY(!privateData(own));
    QCOMPARE(own["total"].toInt(-1), 1);
    QCOMPARE(first(own)["category"].toString(), "game");
    QCOMPARE(query(targets.last())["total"].toInt(-1), 0);
    const auto task = forwarded.first().first().value<DownloadTaskPtr>();
    QVERIFY(task && task != unrelated);
    QVERIFY(f.root.exists("zml/install.lock"));
    const auto plan = f.preview(taskRef(own));
    QVERIFY(plan);
    QCOMPARE(applyPlan(*plan)["status"].toString(), "submitted");
    QCOMPARE(task->state(), State::Paused);
    QCOMPARE(unrelated->state(), State::Waiting);
    QVERIFY(f.root.exists("zml/install.lock"));
    QVERIFY(!f.storage()["estimateAvailable"].toBool(true));
    QVERIFY(f.manager.cancelTask(task));
    QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 1, 5000);
    QTRY_VERIFY(!f.root.exists("zml/install.lock"));
    QVERIFY(f.manager.cancelTask(unrelated));
    QVERIFY(!f.root.exists("versions/[Managed]1.21/[Managed]1.21.json"));
  }

  void pagination() {
    Fixture f;
    const QList<State> phases{State::Waiting,  State::Active, State::Paused,
                              State::Complete, State::Failed, State::Removed,
                              State::Retryable};
    for (int i = 0; i < 28; ++i) {
      auto task = f.task(i % 2 ? Category::Mod : Category::Java);
      f.manager.updateTask(task, phases.at(i % 7), i, i == 22 ? 0 : 30, {}, 7);
    }
    auto result = f.list();
    QCOMPARE(result["total"].toInt(), 28);
    QCOMPARE(result["matches"].toInt(), 28);
    QCOMPARE(result["items"].toArray().size(), 16);
    QCOMPARE(result["nextOffset"].toInt(), 16);
    QCOMPARE(first(result)["receivedBytes"].toInteger(), 27);
    QSet<QString> seen;
    for (const auto &item : result["items"].toArray())
      seen.insert(item.toObject()["taskRef"].toString());
    const auto more = f.list({{"offset", 16}});
    QCOMPARE(more["items"].toArray().size(), 12);
    QVERIFY(!more.contains("nextOffset"));
    for (const auto &item : more["items"].toArray())
      seen.insert(item.toObject()["taskRef"].toString());
    QCOMPARE(seen.size(), 28);
    QCOMPARE(result["byState"].toObject().size(), 7);
    QCOMPARE(
        f.list({{"category", "mod"}, {"state", "waiting"}})["matches"].toInt(),
        2);
    const auto active = first(f.list({{"state", "active"}}));
    QCOMPARE(active["receivedBytes"].toInt(), 22);
    QCOMPARE(active["sizeKnown"].toBool(true), false);
    QCOMPARE(active["bytesPerSecond"].toInt(), 7);
    QVERIFY(!active.contains("percent"));
    QCOMPARE(active["allowedActions"].toArray(), QJsonArray{"pause"});
    const auto ref = active["taskRef"].toString();
    QCOMPARE(first(f.list({{"taskRef", ref}})), active);
    QVERIFY(f.list({{"taskRef", ref}, {"offset", 0}}).contains("error"));
    QVERIFY(f.list({{"taskRef", ""}}).contains("error"));
    QCOMPARE(first(f.list({{"state", "complete"}}))["percent"].toInt(), 100);
    QVERIFY(first(f.list({{"state", "retryable"}}))["allowedActions"]
                .toArray()
                .isEmpty());
    auto tail = f.task();
    f.manager.updateTask(tail, State::Active,
                         std::numeric_limits<qint64>::max(), 1);
    QCOMPARE(first(f.list())["percent"].toInt(), 99);
    QCOMPARE(f.manager.polls, 0);
    QVERIFY(QJsonDocument(result).toJson().size() < 24 * 1024);
  }

  void errorPrivacy() {
    Fixture f;
    const auto task = f.task();
    f.manager.updateTask(
        task, State::Failed, 4, 20,
        "PRIVATE_ERROR https://invalid.test/PRIVATE?token=PRIVATE\n" +
            f.game.path());
    const auto result = f.list();
    QVERIFY(!privateData(result));
    QCOMPARE(first(result)["errorKind"].toString(), "transferFailed");
    QVERIFY(!f.preview(taskRef(result), "retry"));
    for (const auto &[code, kind] : QMap<int, QString>{{2, "timeout"},
                                                       {3, "notFound"},
                                                       {9, "diskFull"},
                                                       {17, "fileAccess"},
                                                       {24, "authentication"},
                                                       {32, "checksum"}}
                                        .asKeyValueRange()) {
      auto failed = f.task();
      f.manager.updateTask(
          failed, State::Failed, 0, 0,
          QObject::tr("%1（aria2 错误 %2）").arg("PRIVATE").arg(code));
      const auto row = first(f.list());
      QCOMPARE(row["errorKind"].toString(), kind);
      QVERIFY(!privateData(row));
    }
    auto warning = f.task();
    f.manager.updateTask(warning, State::Active, 4, 20,
                         QString(2048, 'x') + "PRIVATE");
    QCOMPARE(first(f.list())["errorKind"].toString(), "backendWarning");
    auto cancelled = f.task();
    f.manager.updateTask(cancelled, State::Removed, 0, 0, "PRIVATE");
    QCOMPARE(first(f.list())["errorKind"].toString(), "cancelled");
    QVERIFY(!privateData(f.list()));
  }

  void approval() {
    UiTranslator language;
    QVERIFY(QCoreApplication::installTranslator(&language));
    Fixture f;
    const auto task = f.task();
    f.manager.updateTask(task, State::Active, 200, 1000, {}, 60);
    const auto result = f.list(), row = first(result);
    const auto ref = taskRef(result);
    QCOMPARE(row["percent"].toInt(), 20);
    QVERIFY(!f.preview(ref, "resume"));
    QVERIFY(!f.preview(ref, "retry"));
    const auto review =
        QtConcurrent::run([tool = f.tools["control_download"], ref] {
          return tool.preview(command(ref));
        }).result();
    QVERIFY(review && review->apply);
    QVERIFY(!language.offThread.load());
    QCOMPARE(review->title, QStringLiteral("[UI]暂停此下载"));
    QVERIFY(review->details.startsWith("[UI][UI]资源下载"));
    QVERIFY(review->details.contains(ref));
    QVERIFY(review->details.contains("200 / 1000"));
    QVERIFY(!privateData({{"details", review->details},
                          {"title", review->title},
                          {"confirm", review->confirm}}));
    QCOMPARE(task->state(), State::Active);
    QVERIFY(!f.manager.reserveStorageIfIdle());
    f.manager.updateTask(task, State::Active, 480, 1000);
    const auto pause = applyPlan(*review);
    QCOMPARE(pause["kind"].toString(), "download");
    QCOMPARE(pause["status"].toString(), "submitted");
    QVERIFY(pause["requestSubmitted"].toBool());
    QVERIFY(!pause["completed"].toBool(true));
    QCOMPARE(task->state(), State::Paused);
    QVERIFY(!f.manager.reserveStorageIfIdle());
    QCOMPARE(applyPlan(*review)["status"].toString(), "failed");
    QVERIFY(!f.preview(ref, "resume"));
    const auto next = f.list({{"taskRef", ref}});
    QCOMPARE(taskRef(next), ref);
    QCOMPARE(first(next)["allowedActions"].toArray(), QJsonArray{"resume"});
    QVERIFY(!f.preview(ref, "pause"));
    auto resume = f.preview(ref, "resume");
    QVERIFY(resume);
    QCOMPARE(applyPlan(*resume)["status"].toString(), "submitted");
    QCOMPARE(task->state(), State::Active);
    f.manager.updateTask(task, State::Failed, 480, 1000);
    QVERIFY(first(f.list())["allowedActions"].toArray().isEmpty());
    QVERIFY(!f.preview(ref, "retry"));
    QVERIFY(f.manager.reserveStorageIfIdle());
    QCOMPARE(f.manager.tasks().size(), 1);
    QCOMPARE(f.manager.polls, 0);
    QVERIFY(!privateData(pause));
  }

  void reviewDrift() {
    Fixture f;
    auto task = f.task();
    f.manager.updateTask(task, State::Active, 20, 30);
    const auto ref = taskRef(f.list());
    auto plan = f.preview(ref);
    QVERIFY(plan);
    f.manager.updateTask(task, State::Paused, 20, 30);
    f.manager.updateTask(task, State::Active, 20, 30);
    QCOMPARE(applyPlan(*plan)["status"].toString(), "failed");
    QVERIFY(!f.preview(ref));
    plan = f.preview(taskRef(f.list()));
    QVERIFY(plan);
    f.manager.controls = false;
    QCOMPARE(applyPlan(*plan)["status"].toString(), "failed");
    QVERIFY(first(f.list())["allowedActions"].toArray().isEmpty());
    f.manager.controls = true;
    plan = f.preview(taskRef(f.list()));
    QVERIFY(plan);
    f.manager.reject = true;
    const auto failure = applyPlan(*plan);
    QCOMPARE(failure["status"].toString(), "failed");
    QVERIFY(!failure["changed"].toBool(true));
    QVERIFY(!privateData(failure));
    f.manager.reject = false;
    QCOMPARE(applyPlan(*plan)["status"].toString(), "failed");
    plan = f.preview(taskRef(f.list()));
    QVERIFY(plan);
    std::stop_source stop;
    stop.request_stop();
    QVERIFY(applyPlan(*plan, stop.get_token()).contains("error"));
    QVERIFY(
        !f.tools["control_download"].preview(command(ref), stop.get_token()));
    QCOMPARE(task->state(), State::Active);
    f.manager.updateTask(task, State::Complete, 30, 30);
    f.manager.clearFinished();
    QVERIFY(f.list({{"taskRef", ref}}).contains("error"));
    QCOMPARE(applyPlan(*plan)["status"].toString(), "failed");
    QCOMPARE(f.list()["total"].toInt(), 0);
  }

  void staleIdentity() {
    Fixture f;
    auto task = f.task();
    const auto ref = taskRef(f.list());
    const auto review = f.preview(ref);
    const auto pending = dl::forInstance(f.manager, f.game);
    QVERIFY(review);
    QVERIFY(QDir().rename(f.game.path(), f.temp.filePath("retired")));
    QVERIFY(put(f.game.filePath("zml/config.json"),
                R"({"minecraftVersion":"1.21"})"));
    pending(f.task(Category::Mod, false));
    QVERIFY(f.list().contains("error"));
    QVERIFY(f.storage().contains("error"));
    QCOMPARE(f.reads, 0);
    QVERIFY(!f.preview(ref));
    QCOMPARE(applyPlan(*review)["status"].toString(), "failed");
    QCOMPARE(task->state(), State::Waiting);
    auto next = f.forManager(f.manager, f.game);
    QCOMPARE(invoke(next["download_tasks"])["total"].toInt(), 0);
    QVERIFY(!next["control_download"].preview(command(ref)));
    auto legacy = QDir(f.root.filePath("versions/Legacy"));
    QVERIFY(legacy.mkpath("."));
    auto old = f.forManager(f.manager, legacy);
    dl::forInstance(f.manager, legacy)(f.task(Category::Game, false));
    QCOMPARE(invoke(old["download_tasks"])["total"].toInt(), 1);
    auto untrusted = QDir(f.root.filePath("arbitrary/Folder"));
    QVERIFY(untrusted.mkpath("."));
    QVERIFY(detail::downloadTools(forGame(untrusted), f.manager).isEmpty());
#ifdef Q_OS_UNIX
    const auto alias = f.temp.filePath("alias");
    QVERIFY(QFile::link(f.root.path(), alias));
    QVERIFY(detail::downloadTools(forGame(QDir(alias + "/instances/Solo")),
                                  f.manager)
                .isEmpty());
#endif
  }

  void managerLifetime() {
    Fixture f;
    auto service = std::make_unique<FakeDownloads>();
    auto old = f.forManager(*service, f.game);
    auto bind = dl::forInstance(*service, f.game);
    auto original =
        service->downloadFor(Category::Resource, {}, f.temp.path(), "PRIVATE");
    bind(original);
    const auto ref = taskRef(invoke(old["download_tasks"]));
    const auto plan = old["control_download"].preview(command(ref));
    QVERIFY(plan);
    bool blocked = false;
    connect(service.get(), &QObject::destroyed, this, [&] {
      blocked = invoke(old["download_tasks"]).contains("error") &&
                applyPlan(*plan)["status"].toString() == "failed";
    });
    service.reset();
    QVERIFY(blocked);
    QVERIFY(invoke(old["download_tasks"]).contains("error"));
    QVERIFY(!old["control_download"].preview(command(ref)));
    QCOMPARE(applyPlan(*plan)["status"].toString(), "failed");
    auto current = f.task();
    QCOMPARE(current->id(), original->id());
    bind(current);
    const auto fresh = taskRef(f.list());
    QVERIFY(fresh != ref);
    QVERIFY(!f.preview(ref));
    const auto now = f.preview(fresh);
    QVERIFY(now);
    auto owner = std::make_unique<QObject>();
    bool callback = false;
    connect(&f.manager, &DownloadManager::taskChanged, this,
            [&] { owner.reset(); });
    now->apply(owner.get(), {}, [&](QJsonObject) { callback = true; });
    QVERIFY(!owner);
    QVERIFY(!callback);
    QCOMPARE(current->state(), State::Paused);
  }

  void affinity() {
    Fixture f;
    auto task = f.task();
    const auto review = f.preview(taskRef(f.list()));
    QVERIFY(review);
    auto results =
        QtConcurrent::run([plan = *review, query = f.tools["download_tasks"],
                           audit = f.tools["storage_preview"]] {
          return QList<QJsonObject>{invoke(query), invoke(audit),
                                    applyPlan(plan)};
        }).result();
    for (const auto &result : results)
      QVERIFY(result.contains("error"));
    QCOMPARE(f.reads, 0);
    QCOMPARE(task->state(), State::Waiting);
    QCOMPARE(applyPlan(*review)["status"].toString(), "submitted");
  }

  void storageUsage() {
    Fixture f;
    std::atomic_int refs{0};
    const auto current = f.root.path();
    const auto main = QThread::currentThread();
    f.input.request.readReferences =
        [current, main,
         &refs](const QString &path) -> st::Result<st::References> {
      if (main == QThread::currentThread() || path != current)
        return std::unexpected(QString("PRIVATE_UNEXPECTED_SCOPE"));
      ++refs;
      return st::References{};
    };
    for (int i = 1; i <= 18; ++i)
      QVERIFY(put(f.library(QString::number(i)), QByteArray(i, 'x')));
    const auto id = hash("sample");
    const auto snapshot =
        f.root.filePath("zml/snapshots/objects/" + id.first(2) + "/" + id);
    const auto part =
        f.root.filePath("zml/downloads/" + QString(32, 'b') + "/payload.part");
    const auto history = f.game.filePath("zml/cloud-sync/PRIVATE/metadata");
    const auto version = f.root.filePath("versions/PRIVATE_Managed/");
    QVERIFY(put(snapshot, "sample"));
    QVERIFY(put(part, "unfinished"));
    QVERIFY(put(history, "PRIVATE"));
    QVERIFY(put(version + "zml/version.json",
                R"({"managed":true,"minecraftVersion":"1.12.2"})"));
    QVERIFY(put(version + "PRIVATE_Managed.json",
                R"({"id":"1.12.2","mainClass":"mock.Client"})"));
    const auto data = f.storage();
    QVERIFY(!privateData(data));
    QCOMPARE(data["scope"].toString(), "instanceGameRoot");
    QVERIFY(data["previewOnly"].toBool());
    QVERIFY(!data["changed"].toBool(true));
    QVERIFY(!data["busy"].toBool(true));
    QCOMPARE(data["warningCount"].toInt(), 0);
    QVERIFY(data["estimateAvailable"].toBool());
    QCOMPARE(f.reads, 2);
    QCOMPARE(refs.load(), 2);
    QCOMPARE(f.reservations.load(), 0);
    const auto usage = data["usage"].toObject();
    QVERIFY(usage["allocatedBytes"].toInteger() > 0);
    QCOMPARE(usage["uniqueFiles"], usage["paths"]);
    QCOMPARE(usage["logicalBytes"], usage["pathBytes"]);
    const auto groups = data["byKind"].toObject();
    const auto mods = groups["library"].toObject();
    QCOMPARE(mods["entries"].toInt(), 18);
    QCOMPARE(mods["candidates"].toObject()["items"].toInt(), 18);
    QCOMPARE(mods["entryLogicalBytes"].toInt(), 171);
    QCOMPARE(
        groups["snapshot"].toObject()["candidates"].toObject()["items"].toInt(),
        1);
    QCOMPARE(groups["managedVersion"]
                 .toObject()["candidates"]
                 .toObject()["items"]
                 .toInt(),
             1);
    QCOMPARE(groups["localSync"].toObject()["reportOnly"].toInt(), 1);
    QCOMPARE(groups["temporaryDownload"].toObject()["uncertain"].toInt(), 1);
    QCOMPARE(data["candidates"].toObject()["items"].toInt(), 20);
    QCOMPARE(data["matches"].toInt(), 20);
    QCOMPARE(data["items"].toArray().size(), 16);
    QCOMPARE(data["nextOffset"].toInt(), 16);
    const auto page = f.storage({{"kind", "library"}, {"offset", 16}});
    QCOMPARE(page["candidates"], data["candidates"]);
    QCOMPARE(page["matches"].toInt(), 18);
    QCOMPARE(page["items"].toArray().size(), 2);
    QCOMPARE(first(page)["kind"].toString(), "library");
    QVERIFY(!page.contains("nextOffset"));
    QVERIFY(QJsonDocument(data).toJson().size() < 24 * 1024);
    QCOMPARE(read(f.library("1")), "x");
    QCOMPARE(read(snapshot), "sample");
    QCOMPARE(read(history), "PRIVATE");
    QCOMPARE(read(part), "unfinished");
    f.input.request.readReferences =
        [part](const QString &) -> st::Result<st::References> {
      st::References refs;
      refs.releasedDownloads.insert(part, hash("unfinished").toLatin1());
      return refs;
    };
    const auto released = f.storage({{"kind", "temporaryDownload"}});
    QCOMPARE(released["matches"].toInt(), 1);
    QCOMPARE(first(released)["logicalBytes"].toInt(), 10);
    QVERIFY(put(part + ".aria2", "PRIVATE"));
    QCOMPARE(f.storage({{"kind", "temporaryDownload"}})["matches"].toInt(), 0);
    QCOMPARE(f.reservations.load(), 0);
    QCOMPARE(read(part), "unfinished");
  }

  void storageLinks() {
    Fixture f;
    const auto link = f.library("link"), index = f.library("index"),
               other = f.library("other"), retained = f.library("retained"),
               free = f.library("free"), part = f.library("part");
    const auto dest = f.other.filePath("mods/PRIVATE.jar");
    for (const auto &path : {link, index, other, retained, free, part})
      QVERIFY(put(path, "1234567890"));
    QVERIFY(put(part + ".aria2", "resume"));
    QVERIFY(QDir().mkpath(QFileInfo(dest).path()));
    QVERIFY(createHardLink(QFileInfo(link).filesystemFilePath(),
                           QFileInfo(dest).filesystemFilePath()));
    const auto record =
        QJsonObject{{"fileName", "other.jar"},
                    {"enabled", false},
                    {"libraryEntry", QFileInfo(index).fileName()}};
    QVERIFY(put(f.other.filePath("zml/mods.json"),
                QJsonDocument(QJsonArray{record}).toJson()));
    f.input.request.readReferences =
        [other, retained](const QString &) -> st::Result<st::References> {
      st::References refs;
      refs.libraryEntries << QFileInfo(other).fileName();
      refs.retainedPaths << ".modlib/" + QFileInfo(retained).fileName();
      return refs;
    };
    const auto data = f.storage();
    QVERIFY(!privateData(data));
    QVERIFY(data["estimateAvailable"].toBool());
    const auto usage = data["usage"].toObject();
    QCOMPARE(usage["paths"].toInt() - usage["uniqueFiles"].toInt(), 1);
    QCOMPARE(usage["pathBytes"].toInt() - usage["logicalBytes"].toInt(), 10);
    QVERIFY(usage["hardLinkSavingsBytes"].toInteger() > 0);
    const auto mods = data["byKind"].toObject()["library"].toObject();
    QCOMPARE(mods["referenced"].toInt(), 4);
    QCOMPARE(mods["uncertain"].toInt(), 1);
    QCOMPARE(mods["candidates"].toObject()["items"].toInt(), 1);
    QCOMPARE(data["matches"].toInt(), 1);
    QCOMPARE(first(data)["logicalBytes"].toInt(), 10);
    QCOMPARE(hardLinkCount(QFileInfo(link).filesystemFilePath()).value(), 2u);
    QCOMPARE(read(free), "1234567890");
    QCOMPARE(f.reservations.load(), 0);
  }

  void storageRestrictions() {
    Fixture f;
    QVERIFY(put(f.library("keep"), "valuable"));
    const auto guarded = [](const QJsonObject &result) {
      return !privateData(result) &&
             !result["estimateAvailable"].toBool(true) &&
             result["candidates"].toObject()["items"].toInt(-1) == 0 &&
             result["items"].toArray().isEmpty() &&
             !result["changed"].toBool(true);
    };
    const auto metadata = f.root.filePath("zml"),
               parked = f.temp.filePath("parked");
    QVERIFY(QDir().rename(metadata, parked));
    QVERIFY(guarded(f.storage()));
    QVERIFY(QDir().rename(parked, metadata));
    f.input.idle = false;
    const auto busy = f.storage();
    QVERIFY(busy["busy"].toBool());
    QVERIFY(guarded(busy));
    f.input.idle = true;
    const auto reserve = f.input.request.reserve;
    f.input.request.reserve = {};
    QVERIFY(guarded(f.storage()));
    f.input.request.reserve = reserve;
    {
      const auto lock = InstanceModLock::acquire(f.game);
      QVERIFY(lock);
      const auto data = f.storage();
      QVERIFY(guarded(data));
      QVERIFY(data["warningCount"].toInt() > 0);
      QVERIFY(!InstanceModLock::acquire(f.game));
    }
    QCOMPARE(f.storage()["matches"].toInt(), 1);
#ifdef Q_OS_UNIX
    const auto external = f.temp.filePath("PRIVATE_OUTSIDE");
    QVERIFY(put(external, "PRIVATE"));
    QVERIFY(QFile::link(external, f.library("symlink")));
    const auto unsafe = f.storage();
    QVERIFY(!privateData(unsafe));
    QVERIFY(guarded(unsafe) || unsafe.contains("error"));
    QCOMPARE(read(external), "PRIVATE");
#endif
    QCOMPARE(f.reservations.load(), 0);
    QCOMPARE(read(f.library("keep")), "valuable");
  }

  void storageScope() {
    Fixture f;
    const auto root = f.root.absolutePath();
    const auto other = f.temp.filePath("PRIVATE_OTHER");
    QVERIFY(put(f.library("keep"), "local"));
    QVERIFY(
        put(other + "/.modlib/" + QFileInfo(f.library("elsewhere")).fileName(),
            "external"));
    const auto work = f.temp.filePath("zml-install-Abc123");
    QVERIFY(put(work + "/requests/0/PRIVATE.jar", "external"));
    f.input.request.installerWorkspaces.insert(work, root);
    std::atomic_int refs{0};
    f.input.request.readReferences =
        [root, &refs](const QString &current) -> st::Result<st::References> {
      ++refs;
      if (root != current)
        return std::unexpected(QStringLiteral("PRIVATE_OUTSIDE"));
      return st::References{};
    };
    for (const auto &roots : QList<QStringList>{{},
                                                {other},
                                                {root, f.game.path()},
                                                {root, f.temp.path()},
                                                {root, root + "/nested/.."},
                                                {root, "relative"},
                                                {root, root.toUpper()}}) {
      f.input.request.roots = roots;
      const auto data = f.storage();
      QVERIFY(data.contains("error"));
      QVERIFY(!privateData(data));
    }
    QCOMPARE(refs.load(), 0);
    f.input.request.roots = {root, other, f.temp.filePath("offline")};
    const auto result = f.storage();
    QVERIFY(!privateData(result));
    QCOMPARE(result["matches"].toInt(), 1);
    QCOMPARE(result["byKind"]
                 .toObject()["temporaryDownload"]
                 .toObject()["entries"]
                 .toInt(),
             0);
    QCOMPARE(first(result)["logicalBytes"].toInt(), 5);
    QCOMPARE(refs.load(), 2);
    f.input.request.readReferences = {};
    QVERIFY(f.storage().contains("error"));
  }

  void storageCancellation() {
    Fixture f;
    auto query = f.tools["storage_preview"];
    std::stop_source stopped;
    stopped.request_stop();
    QVERIFY(invoke(query, {}, stopped.get_token()).contains("error"));
    QCOMPARE(f.reads, 0);
    for (bool destroy : {false, true}) {
      QSemaphore entered, proceed;
      std::stop_source stop;
      auto owner = std::make_unique<QObject>();
      bool completed = false;
      std::atomic_int readCount{0};
      f.input.request.readReferences =
          [&](const QString &) -> st::Result<st::References> {
        if (++readCount == 1) {
          entered.release();
          if (!proceed.tryAcquire(1, 5000))
            return std::unexpected(QStringLiteral("PRIVATE_TIMEOUT"));
        }
        return st::References{};
      };
      query.invokeAsync(owner.get(), {}, stop.get_token(),
                        [&](QJsonObject) { completed = true; });
      const bool running = entered.tryAcquire(1, 5000);
      if (destroy)
        owner.reset();
      else
        stop.request_stop();
      proceed.release();
      QVERIFY(QThreadPool::globalInstance()->waitForDone(10000));
      QCoreApplication::processEvents();
      QVERIFY(running);
      QVERIFY(!completed);
      QCOMPARE(readCount.load(), 1);
    }
    QCOMPARE(f.reservations.load(), 0);
  }

  void storageDrift() {
    UiTranslator language;
    QVERIFY(QCoreApplication::installTranslator(&language));
    Fixture f;
    auto &query = f.tools["storage_preview"];
    for (int i = 0; i < 3; ++i) {
      QObject owner;
      QJsonObject result;
      query.invokeAsync(&owner, {}, {},
                        [&](QJsonObject data) { result = std::move(data); });
      if (i == 0)
        ++f.input.revision;
      else if (i == 1)
        f.input.idle = false;
      else
        f.input.request.roots << f.temp.filePath("PRIVATE_ROOT");
      QTRY_VERIFY_WITH_TIMEOUT(!result.isEmpty(), 5000);
      QVERIFY(result.contains("error"));
      QVERIFY(!privateData(result));
    }
    std::atomic_int calls{0};
    f.input.request.readReferences =
        [&calls](const QString &) -> st::Result<st::References> {
      st::References refs;
      if (++calls > 1)
        refs.retainedPaths << "PRIVATE_DRIFT";
      return refs;
    };
    QVERIFY(f.storage().contains("error"));
    QCOMPARE(calls.load(), 2);
    f.input.request.readReferences =
        [](const QString &) -> st::Result<st::References> {
      return std::unexpected(QString("PRIVATE_FAILURE"));
    };
    const auto unavailable = f.storage();
    QVERIFY(unavailable["error"].toString().startsWith("[UI]"));
    QVERIFY(!privateData(unavailable));
    f.input.request.readReferences =
        [](const QString &) -> st::Result<st::References> {
      throw std::runtime_error("PRIVATE_FAILURE");
    };
    const auto exception = f.storage();
    QVERIFY(exception.contains("error"));
    QVERIFY(!privateData(exception));
    auto absent =
        detail::storagePreview(forGame(f.game), [] { return std::nullopt; });
    QVERIFY(invoke(absent).contains("error"));
    int n = 0;
    auto throws = detail::storagePreview(
        forGame(f.game), [&]() -> std::optional<detail::StorageInput> {
          if (++n != 2)
            throw std::runtime_error("PRIVATE");
          return f.input;
        });
    QVERIFY(invoke(throws).contains("error"));
    QVERIFY(invoke(throws).contains("error"));
    QCOMPARE(n, 3);
    QVERIFY(!language.offThread.load());
  }

  void mirrorLoopback() {
    if (AriaInstaller::executablePath().isEmpty())
      QSKIP("Requires preinstalled aria2c");
    using namespace zml::sources;
    struct Routing : DownloadManager {
      using DownloadManager::routeFiles;
    };
    constexpr auto service = Platform::Minecraft;
    const auto original = Routes::enabled(service);
    const auto restore = qScopeGuard([&] {
      MirrorRanker::probeFixture = {};
      Routes::setEnabled(service, original);
    });
    QStringList probes;
    MirrorRanker::probeFixture = [&](const QString &host, QObject *owner, auto done) {
      probes << host;
      const int ms = host == bmclHost ? 1 : 30;
      QTimer::singleShot(ms, owner, [done, ms] { done(ms); });
    };
    QVERIFY(Routes::setEnabled(service, {"official", "bmclapi"}));
    MirrorRanker ranker;
    ranker.start();
    QVERIFY(probes.isEmpty());
    QTRY_COMPARE(Routes::enabled(service), QStringList({"bmclapi", "official"}));
    const auto file = QStringLiteral("https://piston-meta.mojang.com/mc/game/synthetic.json");
    const auto mirror = QStringLiteral("https://bmclapi2.bangbang93.com/mc/game/synthetic.json");
    const auto ranked = Routing::routeFiles(Category::Game, {file});
    QCOMPARE(ranked, QStringList({mirror, file}));

    // Retain the production URI order. Only loopback addresses reach aria2c.
    Fixture f;
    HttpFixture fast, slow;
    QVERIFY(fast.listen(QHostAddress::LocalHost) && slow.listen(QHostAddress::LocalHost));
    QStringList attempts;
    connect(&fast, &QTcpServer::newConnection, this, [&] { attempts << "mirror"; });
    connect(&slow, &QTcpServer::newConnection, this, [&] { attempts << "origin"; });
    const auto local = [&](const QStringList &urls) {
      QStringList result;
      for (const auto &url : urls)
        result << (url == mirror ? fast.url("missing") : slow.url("slow-origin"));
      return result;
    };
    AriaManager manager;
    auto tools = f.forManager(manager, f.game);
    auto task = manager.downloadFor(Category::Game, local(ranked), f.temp.path(),
                                    "version.json");
    QVERIFY(task);
    dl::forInstance(manager, f.game)(task);
    QTRY_COMPARE_WITH_TIMEOUT(task->state(), State::Complete, 15000);
    QVERIFY(attempts.size() >= 2 && attempts.first() == "mirror");
    QVERIFY(fast.requests["missing"] > 0 && slow.requests["slow-origin"] > 0);
    QCOMPARE(read(f.temp.filePath("version.json")), slow.slow);
    QCOMPARE(task->attempt(), 1);
    QCOMPARE(first(invoke(tools["download_tasks"]))["percent"].toInt(), 100);

    // A disabled origin must stay disabled even when the only mirror returns 404.
    ranker.discard(service);
    QVERIFY(Routes::setEnabled(service, {"bmclapi"}));
    probes.clear();
    ranker.start();
    QCoreApplication::processEvents();
    QVERIFY(!probes.contains("piston-meta.mojang.com"));
    const auto single = Routing::routeFiles(Category::Game, {file});
    QCOMPARE(single, QStringList({mirror}));
    attempts.clear();
    const auto before = slow.requests["slow-origin"];
    auto missing = manager.downloadFor(Category::Game, local(single), f.temp.path(),
                                       "missing.json");
    QVERIFY(missing);
    QTRY_COMPARE_WITH_TIMEOUT(missing->state(), State::Retryable, 15000);
    QVERIFY(attempts.contains("mirror") && !attempts.contains("origin"));
    QCOMPARE(slow.requests["slow-origin"], before);
    QVERIFY(!QFile::exists(f.temp.filePath("missing.json")));
    QVERIFY(manager.cancelTask(missing));
    QTRY_COMPARE(missing->state(), State::Removed);
  }

  void retryLoopback() {
    if (AriaInstaller::executablePath().isEmpty())
      QSKIP("Requires preinstalled aria2c");
    Fixture f;
    HttpFixture server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    AriaManager manager;
    auto tools = f.forManager(manager, f.game);
    auto task = manager.downloadFor(Category::Resource,
                                    {server.url("recover?token=PRIVATE")},
                                    f.temp.path(), "PRIVATE.zip", "PRIVATE");
    QVERIFY(task);
    dl::forInstance(manager, f.game)(task);
    QTRY_COMPARE_WITH_TIMEOUT(task->state(), State::Retryable, 15000);
    QVERIFY(!manager.reserveStorageIfIdle());
    const auto result = invoke(tools["download_tasks"]);
    QVERIFY(!privateData(result));
    const auto row = first(result);
    QCOMPARE(row["state"].toString(), "retryable");
    QCOMPARE(row["errorKind"].toString(), "notFound");
    QVERIFY(row["retrySecondsLeft"].toInt() > 0);
    QCOMPARE(row["allowedActions"].toArray(), QJsonArray{"retry"});
    const auto ref = taskRef(result);
    auto plan = tools["control_download"].preview(command(ref, "retry"));
    QVERIFY(plan);
    QVERIFY(!privateData({{"details", plan->details}}));
    QCOMPARE(task->attempt(), 1);
    server.recovered = true;
    const auto submitted = applyPlan(*plan);
    QCOMPARE(submitted["status"].toString(), "submitted");
    QVERIFY(!submitted["completed"].toBool(true));
    QCOMPARE(task->attempt(), 2);
    QCOMPARE(applyPlan(*plan)["status"].toString(), "failed");
    QTRY_COMPARE_WITH_TIMEOUT(task->state(), State::Complete, 15000);
    QCOMPARE(read(f.temp.filePath("PRIVATE.zip")), server.quick);
    QVERIFY(manager.reserveStorageIfIdle());
    QCOMPARE(manager.tasks().size(), 1);
    const auto final = invoke(tools["download_tasks"], {{"taskRef", ref}});
    QVERIFY(!privateData(final));
    QCOMPARE(first(final)["percent"].toInt(), 100);
    QCOMPARE(first(final)["attempt"].toInt(), 2);
    QCOMPARE(taskRef(final), ref);
    QVERIFY(!first(final).contains("errorKind"));
    QVERIFY(!tools["control_download"].preview(command(ref, "retry")));
    QVERIFY(server.requests["recover"] >= 2);
  }

  void retryTimeout() {
    if (AriaInstaller::executablePath().isEmpty())
      QSKIP("Requires preinstalled aria2c");
    Fixture f;
    HttpFixture server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    AriaManager manager;
    auto tools = f.forManager(manager, f.game);
    auto task = manager.downloadFor(Category::Mod, {server.url("missing")},
                                    f.temp.path(), "PRIVATE.jar");
    QVERIFY(task);
    dl::forInstance(manager, f.game)(task);
    QTRY_COMPARE_WITH_TIMEOUT(task->state(), State::Retryable, 15000);
    const auto ref = taskRef(invoke(tools["download_tasks"]));
    const auto plan = tools["control_download"].preview(command(ref, "retry"));
    QVERIFY(plan);
    const int count = server.requests["missing"];
    QTRY_COMPARE_WITH_TIMEOUT(task->state(), State::Failed, 28000);
    const auto denied = applyPlan(*plan);
    QCOMPARE(denied["status"].toString(), "failed");
    QVERIFY(!privateData(denied));
    QCOMPARE(task->attempt(), 1);
    QCOMPARE(manager.tasks().size(), 1);
    QVERIFY(!tools["control_download"].preview(command(ref, "retry")));
    QCOMPARE(server.requests["missing"], count);
    QVERIFY(!QFileInfo::exists(f.temp.filePath("PRIVATE.jar")));
    QVERIFY(manager.reserveStorageIfIdle());
  }
};

QTEST_GUILESS_MAIN(DownloadAssistantTest)
#include "DownloadAssistantTest.moc"
