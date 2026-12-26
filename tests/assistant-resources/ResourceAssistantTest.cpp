#include "../curseforge-updates/Scene.hpp"
#include "CloudStorage/InstanceSync.hpp"
#include "GameInstance/InstanceLifecycle.hpp"
#include "GameRunner/RunSessionManager.hpp"
#include "ModLibrary/InstanceModManager.hpp"
#include "ResourceAssistant_p.hpp"
#include <QFile>
#include <QtTest>
#include <filesystem>

using namespace zml::agent;
namespace lc = zml::lifecycle;
namespace res = zml::agent::detail::resources;

// 测试目录没有运行服务、同步配置或账号。误用这些入口直接使测试失败。
std::expected<RunSessionManager::Reservation, QString>
RunSessionManager::reserve(const QDir &, const QDir &) {
  qFatal("Unexpected game service");
}
namespace zml::storage {
InstanceSync::Result<std::optional<SyncBinding>>
InstanceSync::binding(const QDir &) {
  qFatal("Unexpected storage service");
}
} // namespace zml::storage

namespace {
using Object = QJsonObject;
using Array = QJsonArray;
using Scene = cfTest::Scene;

QMap<QString, ToolSpec>
toolsFor(fixture::Fixture &f, bool downloads = true,
         ModChangeGuards guards = {},
         std::function<void(DownloadTaskPtr)> taskAdded = {},
         DownloadManager *manager = nullptr) {
  InstanceTarget t;
  t.directory = f.t.instance.absolutePath();
  t.name = f.t.instance.dirName();
  t.minecraft = f.t.spec.minecraftVersion;
  t.identity = f.t.directoryId =
      directoryIdentity(QFileInfo(t.directory).filesystemFilePath()).value();
  detail::attachInventory(t, f.t.library());
  t.resourceExtensions =
      res::tools(f.t,
                 {manager     ? manager
                  : downloads ? &f.downloads
                              : nullptr,
                  std::move(taskAdded), std::move(guards)},
                 [snapshot = f.t](res::Guard guard) {
                   return InstanceResources(
                       snapshot.instance, snapshot.library(), std::move(guard));
                 });
  QMap<QString, ToolSpec> tools;
  for (const auto &tool : instanceTools(t)) {
    if (tools.contains(tool.name))
      qFatal("Duplicate tool");
    tools.insert(tool.name, tool);
  }
  return tools;
}

Object applyReview(const ToolReview &plan, std::stop_token token = {}) {
  QEventLoop owner;
  Object result;
  int completions = 0;
  plan.apply(&owner, token, [&](Object value) {
    ++completions;
    result = std::move(value);
  });
  if (!QTest::qWaitFor([&] { return !result.isEmpty(); }, 12000))
    qFatal("Resource review timed out");
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  if (completions != 1)
    qFatal("Repeated completion");
  return result;
}

Object first(const Object &list, const QString &key = "items") {
  const auto rows = list[key].toArray();
  return rows.isEmpty() ? Object{} : rows.first().toObject();
}
Object remote(const QString &kind = "resources") {
  return {{"source", "curseforge"},
          {"kind", kind},
          {"projectId", "81"},
          {"releaseId", "93"}};
}
Object install(Object args = remote()) {
  args["action"] = "install";
  return args;
}
QByteArray pack() {
  return fixture::zip({{"pack.mcmeta", R"({"pack":{"pack_format":34}})"},
                       {"assets/test/file.txt", "synthetic-content"}});
}
QByteArray shader() {
  return fixture::zip({{"shaders/example.vsh", "fixture shader"}});
}
QByteArray datapack() {
  return fixture::zip({{"pack.mcmeta", R"({"pack":{"pack_format":34}})"},
                       {"data/demo/fixture.txt", "demo"}});
}
QByteArray world() {
  return fixture::zip(
      {{"level.dat", "fixture-level"}, {"region/r.0.0.mca", "world-data"}});
}
QString inbox(const QString &name) { return "zml/assistant-imports/" + name; }
QString refFor(const ToolSpec &preview, const QString &name) {
  const auto reply = preview.invoke({{"action", "inbox"}});
  for (const auto &entry : reply["items"].toArray()) {
    const auto item = entry.toObject();
    if (item["name"] == name)
      return item["archiveRef"].toString();
  }
  return {};
}
QString forWorld(const ToolSpec &list, const QString &name) {
  return first(list.invoke({{"kind", "worlds"}, {"query", name}}))["worldRef"]
      .toString();
}

struct Mirror {
  fixture::Api api;
  Object entry;
  explicit Mirror(fixture::Fixture &f) {
    f.add("demo", 1, "bright.zip", {}, pack());
    if (!api.start(f))
      qFatal("Could not start loopback catalog");
    entry = QJsonDocument::fromJson(api.replies["/project/demo/version"])
                .array()
                .first()
                .toObject();
    entry["loaders"] = Array{"minecraft"};
    api.replies["/search"] =
        QJsonDocument(Object{{"hits", Array{Object{{"project_id", "demo"},
                                                   {"title", "Demo"}}}},
                             {"total_hits", 1}})
            .toJson();
    update();
  }
  void update() {
    api.replies["/version/demo1"] = QJsonDocument(entry).toJson();
    api.replies["/project/demo/version"] = QJsonDocument(Array{entry}).toJson();
  }
  Object exact(const QString &kind = "resources") const {
    return {{"kind", kind}, {"projectId", "demo"}, {"releaseId", "demo1"}};
  }
};
} // namespace

class ResourceAssistantTest final : public QObject {
  Q_OBJECT
private slots:
  void toolContract();
  void catalogDependencies();
  void catalogValidation();
  void distributionAndVersion();
  void installGuards();
  void stagedDownload();
  void cancelBackend();
  void remoteKinds();
  void dependencyDrift();
  void packManifests();
  void localImports();
  void worldBoundaries();
  void archiveScope();
  void migrationPreview();
  void scopeAndIdentity();
};

void ResourceAssistantTest::toolContract() {
  using enum InstanceApproval;
  fixture::Fixture f;
  auto tools = toolsFor(f, false);
  for (const auto &name :
       {"list_resources", "resource_catalog", "manage_resource",
        "archive_preview", "backup_world"}) {
    QVERIFY2(tools.contains(name), name);
    const auto schema = tools[name].schema();
    QVERIFY(!schema.isEmpty());
    QCOMPARE(schema["additionalProperties"], false);
    const auto fields = schema["properties"].toObject();
    for (const auto &forbidden :
         {"path", "url", "directory", "destination", "credentials", "command",
          "force", "overwrite"})
      QVERIFY(!fields.contains(forbidden));
  }
  const auto manage = tools["manage_resource"];
  const auto fields = manage.schema()["properties"].toObject();
  QVERIFY(!fields.contains("source"));
  QVERIFY(!fields["action"].toObject()["enum"].toArray().contains("install"));
  QVERIFY(!manage.preview(install()));
  QVERIFY(!manage.preview({{"kind", "worlds"}, {"action", "delete"}}));
  QVERIFY(!manage.preview(
      {{"kind", "resources"}, {"action", "import"}, {"path", "fixture.zip"}}));
  QVERIFY(!tools["archive_preview"].prepare);
  QVERIFY(!tools["resource_catalog"].prepare);
  QVERIFY(!tools["backup_world"].run);
  QCOMPARE(queryApproval("manage_resource", install()), CurseForgeOnline);
  QCOMPARE(queryApproval("resource_catalog", {}), Online);
  QCOMPARE(queryApproval("archive_preview", {}), ResourcePreview);
  QCOMPARE(queryApproval("backup_world", {}), ResourcePreview);
  QCOMPARE(queryApproval("manage_resource", {{"action", "import"}}),
           ResourcePreview);
  QCOMPARE(changeApproval("manage_resource", install()), InstallResources);
  QCOMPARE(changeApproval("manage_resource", {{"action", "disable"}}),
           ChangeResources);
  QCOMPARE(changeApproval("backup_world", {}), BackupWorld);
  QVERIFY(!changeApproval("resource_catalog", {}));
  QVERIFY(!changeApproval("archive_preview", {}));
  const auto catalog = tools["resource_catalog"];
  const auto sources = catalog.schema()["properties"]
                           .toObject()["source"]
                           .toObject()["enum"]
                           .toArray();
  QVERIFY(sources.contains("modrinth") && !sources.contains("curseforge"));
  QVERIFY(catalog.invoke(remote()).contains("error"));
  std::stop_source cancelled;
  cancelled.request_stop();
  QVERIFY(tools["archive_preview"]
              .invoke({{"action", "inbox"}}, cancelled.get_token())
              .contains("error"));
  QVERIFY(!tools["backup_world"].preview({{"worldRef", "fake"}},
                                         cancelled.get_token()));
  QVERIFY(f.downloads.requests.isEmpty());
}

void ResourceAssistantTest::catalogDependencies() {
  fixture::Fixture f;
  f.add("iris", 1, "iris.jar");
  QVERIFY(f.install("iris"));
  Mirror mirror(f);
  auto dep = [](const QString &project, const QString &id,
                const QString &relation) {
    return Object{{"project_id", project},
                  {"version_id", id},
                  {"dependency_type", relation}};
  };
  Array rows{dep("iris", "iris1", "required"),
             dep("iris", "iris2", "required"),
             dep("unknown", "other", "required"),
             dep("iris", "iris1", "incompatible"),
             dep("extra", "extra1", "optional"),
             dep("inside", "inside1", "embedded")};
  for (int i = 0; i < 13; ++i)
    rows.append(dep("extra" + QString::number(i), "extra1", "optional"));
  mirror.entry["dependencies"] = rows;
  mirror.update();
  auto tools = toolsFor(f);
  const auto catalog = tools["resource_catalog"];
  const auto found = catalog.invoke({{"kind", "resources"}, {"query", "Demo"}});
  QCOMPARE(first(found, "projects")["projectId"].toString(), "demo");
  const auto search =
      QUrl::fromPercentEncoding(mirror.api.queries.first().toUtf8());
  QVERIFY(search.contains("project_type:resourcepack") &&
          search.contains("versions:1.21"));
  const auto versions =
      catalog.invoke({{"kind", "resources"}, {"projectId", "demo"}});
  QCOMPARE(first(versions, "releases")["releaseId"].toString(), "demo1");
  auto args = mirror.exact();
  const auto detail = catalog.invoke(args);
  QVERIFY2(!detail.contains("error"),
           qPrintable(QJsonDocument(detail).toJson()));
  const auto release = detail["release"].toObject();
  QVERIFY(release["compatible"].toBool() && release["downloadable"].toBool());
  const auto deps = release["dependencies"].toObject();
  QVERIFY(deps["known"].toBool() && deps["modIndexCurrent"].toBool());
  QCOMPARE(deps["total"].toInt(), 19);
  QCOMPARE(deps["required"].toInt(), 3);
  QCOMPARE(deps["unverifiedRequired"].toInt(), 2);
  QCOMPARE(deps["enabledConflicts"].toInt(), 1);
  QCOMPARE(deps["nextOffset"].toInt(), 16);
  QCOMPARE(deps["items"].toArray().size(), 16);
  QCOMPARE(first(deps)["indexedMod"].toString(), "enabled");
  QCOMPARE(deps["items"].toArray().at(1).toObject()["indexedMod"].toString(),
           "otherRelease");
  QCOMPARE(deps["items"].toArray().at(2).toObject()["indexedMod"].toString(),
           "unverified");
  args["offset"] = 16;
  const auto more =
      catalog.invoke(args)["release"].toObject()["dependencies"].toObject();
  QCOMPARE(more["items"].toArray().size(), 3);
  QVERIFY(!more.contains("nextOffset"));
  const auto body = QJsonDocument(detail).toJson();
  QVERIFY(!body.contains("https://") && !body.contains("synthetic-content") &&
          !body.contains("iris.jar"));
  const auto plan = tools["manage_resource"].preview(install(mirror.exact()));
  QVERIFY(plan);
  QVERIFY(plan->details.contains("bright.zip") &&
          !plan->details.contains("https://"));
  // 升级来源改变了依赖说明，旧审批不能继续。
  mirror.entry["dependencies"] = Array{};
  mirror.update();
  QCOMPARE(applyReview(*plan)["status"].toString(), "failed");
  QVERIFY(f.downloads.requests.isEmpty());
  QVERIFY(!f.t.instance.exists("resourcepacks/bright.zip"));
  QVERIFY(f.t.instance.exists("mods/iris.jar"));
  InstanceModManager installed(f.t.instance, f.t.library(), f.t.index,
                               "fabric");
  const auto records = f.t.index.records();
  QCOMPARE(records.size(), 1);
  QVERIFY(installed.setEnabled(records.first(), false));
  mirror.entry["dependencies"] = rows;
  mirror.update();
  const auto disabled = catalog.invoke(mirror.exact())["release"]
                            .toObject()["dependencies"]
                            .toObject();
  QCOMPARE(first(disabled)["indexedMod"].toString(), "disabled");
  QCOMPARE(disabled["unverifiedRequired"].toInt(), 3);
  QCOMPARE(disabled["enabledConflicts"].toInt(), 0);
  mirror.entry.remove("dependencies");
  mirror.update();
  const auto missing = catalog.invoke(mirror.exact())["release"]
                           .toObject()["dependencies"]
                           .toObject();
  QVERIFY(missing.contains("known") && !missing["known"].toBool());
  QVERIFY(!missing.contains("required"));
}

void ResourceAssistantTest::catalogValidation() {
  fixture::Fixture f;
  Mirror mirror(f);
  auto tools = toolsFor(f);
  const auto query = tools["resource_catalog"];
  const auto manage = tools["manage_resource"];
  for (const auto &args : QList<Object>{
           {{"kind", "shaders"}, {"query", "/local/demo"}},
           {{"kind", "resources"}, {"query", "demo"}, {"projectId", "demo"}},
           {{"kind", "resources"}, {"query", "demo"}, {"releaseId", "demo1"}},
           {{"kind", "resources"}, {"query", "demo"}, {"cursor", "01"}},
           {{"kind", "worlds"}, {"query", "Demo"}},
           {{"kind", "datapacks"}, {"query", "demo"}, {"worldRef", "World"}},
           {{"kind", "resources"}, {"projectId", "demo/1"}},
           {{"kind", "resources"}, {"projectId", "demo"}, {"offset", 2}}})
    QVERIFY(query.invoke(args).contains("error"));
  QVERIFY(mirror.api.queries.isEmpty());
  const auto datapack = mirror.exact("datapacks");
  const auto noLoader = query.invoke(datapack)["release"].toObject();
  QVERIFY(noLoader.contains("compatible") && !noLoader["compatible"].toBool());
  mirror.entry["loaders"] = Array{"datapack"};
  mirror.update();
  QVERIFY(query.invoke(datapack)["release"].toObject()["compatible"].toBool());
  QVERIFY(!manage.preview(install(datapack))); // 还未选择启用世界。
  mirror.entry["game_versions"] = Array{"1.20.4"};
  mirror.update();
  const auto mismatch = query.invoke(mirror.exact())["release"].toObject();
  QVERIFY(mismatch.contains("compatible") && !mismatch["compatible"].toBool());
  QVERIFY(!manage.preview(install(mirror.exact())));
  mirror.entry["game_versions"] = Array{"1.21"};
  auto a = first(mirror.entry, "files");
  auto b = a;
  b["filename"] = "second.zip";
  b["primary"] = false;
  mirror.entry["files"] = Array{a, b};
  mirror.update();
  const auto release = query.invoke(mirror.exact())["release"].toObject();
  QCOMPARE(release["fileCount"].toInt(), 2);
  const auto ref = first(release, "files")["fileRef"].toString();
  QCOMPARE(ref.size(), 24);
  auto args = install(mirror.exact());
  QVERIFY(!manage.preview(args));
  args["fileRef"] = QString(24, '0');
  QVERIFY(!manage.preview(args));
  args["fileRef"] = ref;
  const auto selected = manage.preview(args);
  QVERIFY(selected);
  QVERIFY(selected->details.contains("bright.zip"));
  a["hashes"] = Object{};
  mirror.entry["files"] = Array{a};
  mirror.update();
  QVERIFY(!manage.preview(args));
  QVERIFY(!manage.preview(install(mirror.exact())));
  QVERIFY(f.downloads.requests.isEmpty());
}

void ResourceAssistantTest::distributionAndVersion() {
  Scene f;
  f.addFile(81, 93, "bright.zip", {}, 12, pack());
  auto tools = toolsFor(f);
  const auto manage = tools["manage_resource"];
  const auto query = tools["resource_catalog"];
  const auto same = install();
  QVERIFY(!manage.preview(install(remote("shaders")))); // 实际项目不是光影。
  f.files[93]["gameVersions"] = Array{"1.20.4", "Fabric"};
  QVERIFY(!manage.preview(same));
  f.files[93]["gameVersions"] = Array{"1.21"};
  auto plan = manage.preview(same);
  QVERIFY(plan);
  f.mods[81]["allowModDistribution"] = false;
  QCOMPARE(applyReview(*plan)["status"].toString(), "failed");
  QVERIFY(!manage.preview(same));
  QVERIFY(f.downloads.requests.isEmpty());
  f.mods[81]["allowModDistribution"] = true;
  plan = manage.preview(same);
  QVERIFY(plan);
  const auto before = f.api.received.size();
  QVERIFY(CurseForgeSource::setSessionKey({}));
  QCOMPARE(applyReview(*plan)["status"].toString(), "failed");
  QVERIFY(query.invoke(remote()).contains("error"));
  QCOMPARE(f.api.received.size(), before);
  QVERIFY(f.downloads.requests.isEmpty());
  QVERIFY(!f.t.instance.exists("resourcepacks/bright.zip"));
}

void ResourceAssistantTest::installGuards() {
  Scene f;
  const auto payload = pack();
  f.addFile(81, 93, "bright.zip", {}, 12, payload);
  int checks = 0, tasks = 0;
  bool allow = false, held = false;
  ModChangeGuards guards;
  guards.install = [&](const QDir &dir, const InstanceModLock::Ptr &lock,
                       const std::shared_ptr<std::atomic_bool> &cancel)
      -> std::expected<void, QString> {
    ++checks;
    held = lock && lock->covers(dir) && dir == f.t.instance &&
           !InstanceModLock::acquire(dir) && !cancel->load();
    if (!allow)
      return std::unexpected(QStringLiteral("synthetic guard failure"));
    return {};
  };
  auto tools = toolsFor(f, true, guards, [&](const DownloadTaskPtr &task) {
    ++tasks;
    QCOMPARE(task->category(), DownloadTask::Category::Resource);
  });
  const auto manage = tools["manage_resource"];
  auto review = manage.preview(install());
  QVERIFY(review);
  QVERIFY(f.downloads.requests.isEmpty());
  QCOMPARE(checks, 0);
  {
    const auto lock = InstanceModLock::acquire(f.t.instance);
    QVERIFY(lock);
    QCOMPARE(applyReview(*review)["status"].toString(), "failed");
    QCOMPARE(checks, 0);
  }
  review = manage.preview(install());
  QVERIFY(review);
  QCOMPARE(applyReview(*review)["status"].toString(), "failed");
  QVERIFY(held && f.downloads.requests.isEmpty());
  QCOMPARE(checks, 1);
  allow = true;
  review = manage.preview(install());
  QVERIFY(review);
  const auto applied = applyReview(*review);
  QCOMPARE(applied["status"].toString(), "applied");
  QVERIFY(!applied["gameSelectionChanged"].toBool());
  QCOMPARE(tasks, 1);
  QCOMPARE(checks, 2);
  QCOMPARE(f.downloads.requests, QStringList{f.url(93)});
  QVERIFY(!f.downloads.wrongThread);
  QCOMPARE(f.read("resourcepacks/bright.zip"), payload);
  QVERIFY(!f.peer.exists("resourcepacks/bright.zip"));
  QVERIFY(!manage.preview(install()));
  QCOMPARE(applyReview(*review)["status"].toString(), "failed");
  QCOMPARE(tasks, 1);
  QVERIFY(InstanceModLock::acquire(f.t.instance));

  // 同内容的缓存也必须重新确认分发授权。
  const auto other = QDir(f.peer.absolutePath());
  f.t.instance = other;
  f.t.index = {};
  f.t.index.initialize(other);
  f.t.index.ready().waitForFinished();
  const auto peerManage = toolsFor(f)["manage_resource"];
  review = peerManage.preview(install());
  QVERIFY(review);
  f.mods[81]["allowModDistribution"] = false;
  QCOMPARE(applyReview(*review)["status"].toString(), "failed");
  QVERIFY(!other.exists("resourcepacks/bright.zip"));
  f.mods[81]["allowModDistribution"] = true;
  review = peerManage.preview(install());
  QVERIFY(review);
  QCOMPARE(applyReview(*review)["status"].toString(), "applied");
  QCOMPARE(f.downloads.requests.size(), 1);
  QCOMPARE(fixture::read(other.filePath("resourcepacks/bright.zip")), payload);
}

void ResourceAssistantTest::stagedDownload() {
  for (const auto &mode : QStringList{"cancel", "changed", "occupied",
                                      "revoked", "corrupt", "wrongType"}) {
    Scene f;
    std::stop_source stop;
    f.addFile(81, 93, "bright.zip", {}, 12,
              mode == "wrongType" ? shader() : pack());
    const auto manage = toolsFor(f)["manage_resource"];
    auto review = manage.preview(install());
    QVERIFY2(review, qPrintable(mode));
    bool held = false;
    f.downloads.pause = true;
    QEventLoop owner;
    Object value;
    review->apply(&owner, stop.get_token(),
                  [&](Object result) { value = std::move(result); });
    QTRY_VERIFY_WITH_TIMEOUT(f.downloads.paused, 12000);
    held = !InstanceModLock::acquire(f.t.instance);
    QVERIFY(held);
    QVERIFY(value.isEmpty() &&
            !f.t.instance.exists("resourcepacks/bright.zip"));
    QVERIFY(!f.downloads.wrongThread);
    if (mode == "cancel")
      stop.request_stop();
    if (mode == "changed")
      QVERIFY(fixture::write(f.path("zml/config.json"),
                             R"({"minecraftVersion":"1.20.4"})"));
    if (mode == "occupied")
      QVERIFY(fixture::write(f.path("resourcepacks/Bright.zip"), "user-file"));
    if (mode == "revoked")
      QVERIFY(CurseForgeSource::setSessionKey({}));
    if (mode == "corrupt")
      f.downloads.payloads[f.url(93)] = "broken";
    f.downloads.finishPaused();
    QTRY_VERIFY_WITH_TIMEOUT(!value.isEmpty(), 12000);
    QCOMPARE(value["status"].toString(), "failed");
    QVERIFY(!f.t.instance.exists("resourcepacks/bright.zip"));
    if (mode == "occupied")
      QCOMPARE(f.read("resourcepacks/Bright.zip"), "user-file");
    QVERIFY(InstanceModLock::acquire(f.t.instance));
    QVERIFY(!QJsonDocument(value).toJson().contains(f.temp.path().toUtf8()));
    QVERIFY(!QJsonDocument(value).toJson().contains("forgecdn"));
  }
}

void ResourceAssistantTest::cancelBackend() {
  // 这次替身支持终止传输。取消只经下载管理器线程发出，最终状态仍由管理器确认。
  class Cancellable final : public DownloadManager {
  public:
    DownloadTaskPtr current;
    int cancellations = 0;
    bool wrongThread = false;
    DownloadTaskPtr download(QStringList urls, QString dir,
                             QString name) override {
      current = DownloadTaskPtr::create(urls, dir, name);
      return current;
    }
    void refreshTask(const DownloadTaskPtr &) override {}
    bool supports(Action action) const override {
      return action == Action::Cancel;
    }
    bool perform(const DownloadTaskPtr &task, Action action) override {
      if (action != Action::Cancel || task != current)
        return false;
      wrongThread = QThread::currentThread() != thread();
      ++cancellations;
      QTimer::singleShot(0, this, [this, task] {
        updateTask(task, DownloadTask::State::Removed, 0, 0);
      });
      return true;
    }
  } downloads;
  Scene f;
  f.addFile(81, 93, "bright.zip", {}, 12, pack());
  const auto manage = toolsFor(f, true, {}, {}, &downloads)["manage_resource"];
  const auto review = manage.preview(install());
  QVERIFY(review);
  QEventLoop owner;
  Object result;
  std::stop_source stop;
  review->apply(&owner, stop.get_token(),
                [&](Object value) { result = std::move(value); });
  QTRY_VERIFY_WITH_TIMEOUT(downloads.current, 10000);
  QVERIFY(!InstanceModLock::acquire(f.t.instance));
  QVERIFY(cfTest::worker([stop]() { return stop.request_stop(); }));
  QTRY_VERIFY_WITH_TIMEOUT(!result.isEmpty(), 10000);
  QCOMPARE(downloads.cancellations, 1);
  QVERIFY(!downloads.wrongThread);
  QCOMPARE(result["status"].toString(), "failed");
  QCOMPARE(downloads.current->state(), DownloadTask::State::Removed);
  QVERIFY(InstanceModLock::acquire(f.t.instance));
  QVERIFY(!f.t.instance.exists("resourcepacks/bright.zip"));
}

void ResourceAssistantTest::remoteKinds() {
  Scene f;
  f.addFile(8, 81, "Sky.zip", {}, 6552, shader());
  f.addFile(9, 91, "Biome.zip", {}, 6945, datapack());
  f.addFile(10, 101, "Atlas.zip", {}, 17, world());
  QVERIFY(fixture::write(f.path("saves/Other/level.dat"), "other"));
  auto tools = toolsFor(f);
  const auto manage = tools["manage_resource"];
  const auto list = tools["list_resources"];
  const auto catalog = tools["resource_catalog"];
  QString ref;
  for (const auto &kind : QStringList{"worlds", "shaders", "datapacks"}) {
    const int project = kind == "worlds" ? 10 : kind == "shaders" ? 8 : 9;
    const int id = project * 10 + 1;
    Object args{{"kind", kind},
                {"source", "curseforge"},
                {"projectId", QString::number(project)},
                {"releaseId", QString::number(id)}};
    const auto release = catalog.invoke(args)["release"].toObject();
    QVERIFY(release["compatible"].toBool() && release["downloadable"].toBool());
    QCOMPARE(release["requiresShaderLoader"].toBool(), kind == "shaders");
    QVERIFY(!release["zipContentsVerified"].toBool());
    args["action"] = "install";
    if (kind == "worlds") {
      QVERIFY(!manage.preview(args));
      args["newName"] = "Other";
      QVERIFY(!manage.preview(args));
      args["newName"] = "Installed";
    }
    if (kind == "datapacks") {
      QVERIFY(!manage.preview(args));
      args["worldRef"] = ref;
    }
    const auto plan = manage.preview(args);
    QVERIFY2(plan, qPrintable(kind));
    QVERIFY(!plan->details.contains("forgecdn") &&
            !plan->details.contains("mock-token"));
    const auto value = applyReview(*plan);
    QCOMPARE(value["status"].toString(), "applied");
    if (kind == "worlds") {
      ref = forWorld(list, "Installed");
      QCOMPARE(ref.size(), 24);
      QCOMPARE(f.read("saves/Installed/level.dat"), "fixture-level");
    } else if (kind == "shaders") {
      QCOMPARE(f.read("shaderpacks/Sky.zip"), shader());
    } else {
      QCOMPARE(f.read("saves/Installed/datapacks/Biome.zip"), datapack());
      QVERIFY(!f.t.instance.exists("saves/Other/datapacks/Biome.zip"));
    }
  }
  QCOMPARE(f.downloads.requests.size(), 3);
  QCOMPARE(f.read("saves/Other/level.dat"), "other");
  QVERIFY(!f.t.instance.exists("options.txt"));
}

void ResourceAssistantTest::dependencyDrift() {
  fixture::Fixture f;
  f.add("iris", 1, "iris.jar");
  QVERIFY(f.install("iris"));
  Mirror mirror(f);
  mirror.entry["dependencies"] = Array{Object{{"project_id", "iris"},
                                              {"version_id", "iris1"},
                                              {"dependency_type", "required"}}};
  mirror.update();
  const auto manage = toolsFor(f)["manage_resource"];
  const auto plan = manage.preview(install(mirror.exact()));
  QVERIFY(plan);
  f.downloads.pause = true;
  QEventLoop owner;
  Object result;
  plan->apply(&owner, {}, [&](Object reply) { result = std::move(reply); });
  QTRY_VERIFY_WITH_TIMEOUT(f.downloads.paused, 10000);
  QVERIFY(QFile::rename(f.t.instance.filePath("mods/iris.jar"),
                        f.t.instance.filePath("mods/iris.previous")));
  f.downloads.finishPaused();
  QTRY_VERIFY_WITH_TIMEOUT(!result.isEmpty(), 10000);
  QCOMPARE(result["status"].toString(), "failed");
  QVERIFY(f.t.instance.exists("mods/iris.previous"));
  QVERIFY(!f.t.instance.exists("resourcepacks/bright.zip"));
}

void ResourceAssistantTest::packManifests() {
  Scene f;
  const auto cf = cfTest::manifest(
      "pinned", Array{cfTest::pin(17, 19), cfTest::pin(21, 23, false)});
  const auto zip =
      f.archive(cf, {{"config/demo.toml", "fixture-content"},
                     {"saves/Bundled/level.dat", "world-content"}});
  QVERIFY(fixture::write(f.path(inbox("Demo.zip")), fixture::read(zip)));
  const auto mr = f.pack(1, {{"config/demo.toml", "inline"}},
                         {{"resourcepacks/Bright.zip", pack()}});
  QVERIFY(fixture::write(f.path(inbox("Palette.mrpack")), mr));
  auto conflict = cf;
  conflict["files"] = Array{cfTest::pin(17, 19), cfTest::pin(17, 19)};
  QVERIFY(fixture::write(
      f.path(inbox("Bad.zip")),
      fixture::zip({{"manifest.json", QJsonDocument(conflict).toJson()}})));
  const auto preview = toolsFor(f)["archive_preview"];
  const auto filtered =
      preview.invoke({{"action", "inbox"}, {"query", "demo"}});
  QCOMPARE(filtered["total"].toInt(), 1);
  Object args{{"action", "import_pack"},
              {"newName", "Future"},
              {"archiveRef", first(filtered)["archiveRef"]}};
  const auto packInfo = preview.invoke(args);
  QCOMPARE(packInfo["source"].toString(), "curseforge");
  QCOMPARE(packInfo["versions"].toObject()["fabricVersion"].toString(), "0.16");
  QCOMPARE(packInfo["optionalFiles"].toInt(), 1);
  QCOMPARE(packInfo["overrideFiles"].toInt(), 2);
  QCOMPARE(packInfo["packSaveFiles"].toInt(), 1);
  QVERIFY(packInfo["requiredLookups"].toBool() &&
          packInfo["unresolvedFiles"].toBool());
  QVERIFY(!packInfo["distributionVerified"].toBool() &&
          !packInfo["wouldCopySaves"].toBool());
  QVERIFY(!QJsonDocument(packInfo).toJson().contains("fixture-content"));
  args["archiveRef"] = refFor(preview, "Palette.mrpack");
  const auto modrinth = preview.invoke(args);
  QCOMPARE(modrinth["source"].toString(), "modrinth");
  QCOMPARE(modrinth["declaredDownloads"].toInt(), 1);
  QCOMPARE(modrinth["declaredBytes"].toInteger(), pack().size());
  QCOMPARE(modrinth["overrideFiles"].toInt(), 1);
  QVERIFY(!QJsonDocument(modrinth).toJson().contains("cdn.modrinth"));
  args["newName"] = "peer";
  QVERIFY(preview.invoke(args).contains("error"));
  args["newName"] = "Future";
  args["archiveRef"] = refFor(preview, "Bad.zip");
  QVERIFY(preview.invoke(args).contains("error"));
  QVERIFY(!f.t.root.exists("instances/Future"));
  QVERIFY(f.api.received.isEmpty() && f.downloads.requests.isEmpty());
}

void ResourceAssistantTest::localImports() {
  fixture::Fixture f;
  auto game = f.t.instance;
  auto tools = toolsFor(f, false);
  const auto manage = tools["manage_resource"];
  const auto preview = tools["archive_preview"];
  const auto list = tools["list_resources"];
  const auto put = [&](const QString &name, const QByteArray &bytes) {
    return fixture::write(game.filePath(inbox(name)), bytes);
  };
  QVERIFY(put("Map.zip", world()) && put("Data.zip", datapack()) &&
          put("Resource.zip", pack()) && put("Shader.zip", shader()));
  QVERIFY(put("invalid.zip", QByteArray("invalid")));
  QVERIFY(put("not-allowed.jar", "fake"));
  QCOMPARE(preview.invoke({{"action", "inbox"}})["total"].toInt(), 5);
  QVERIFY(!manage.preview({{"action", "import"},
                           {"kind", "resources"},
                           {"archiveRef", refFor(preview, "invalid.zip")}}));
  QVERIFY(!manage.preview({{"action", "import"},
                           {"kind", "resources"},
                           {"archiveRef", refFor(preview, "Data.zip")}}));
  QString worldRef;
  for (const auto &kind :
       QStringList{"worlds", "resources", "shaders", "datapacks"}) {
    const bool isWorld = kind == "worlds", isData = kind == "datapacks";
    const QString name = isWorld             ? "Map.zip"
                         : isData            ? "Data.zip"
                         : kind == "shaders" ? "Shader.zip"
                                             : "Resource.zip";
    const QString path = isWorld  ? "saves/New World/level.dat"
                         : isData ? "saves/New World/datapacks/Data.zip"
                         : kind == "shaders" ? "shaderpacks/Shader.zip"
                                             : "resourcepacks/Resource.zip";
    const auto bytes = isWorld ? QByteArray("fixture-level")
                               : fixture::read(game.filePath(inbox(name)));
    Object query{{"kind", kind}};
    Object args{{"kind", kind},
                {"action", "import"},
                {"archiveRef", refFor(preview, name)}};
    if (isWorld) {
      QVERIFY(!manage.preview(args));
      args["newName"] = "../elsewhere";
      QVERIFY(!manage.preview(args));
      args["newName"] = "New World";
    }
    if (isData) {
      QVERIFY(!manage.preview(args));
      QVERIFY(list.invoke(query).contains("error"));
      QVERIFY(worldRef.size() == 24);
      query["worldRef"] = worldRef;
      args["worldRef"] = worldRef;
    }
    auto review = manage.preview(args);
    QVERIFY2(review, qPrintable(kind));
    QVERIFY(!game.exists(path));
    QCOMPARE(applyReview(*review)["status"].toString(), "applied");
    QCOMPARE(fixture::read(game.filePath(path)), bytes);
    QVERIFY(!manage.preview(args)); // 永不覆盖已有资源。
    auto item = first(list.invoke(query));
    const auto ref = item["resourceRef"].toString();
    QCOMPARE(ref.size(), 24);
    Object toggle = query;
    toggle["resourceRef"] = ref;
    toggle["action"] = "enable";
    const auto unchanged = manage.preview(toggle);
    QVERIFY(!unchanged && unchanged.error()["status"] == "unchanged");
    toggle["action"] = "disable";
    review = manage.preview(toggle);
    QVERIFY(review);
    QCOMPARE(applyReview(*review)["status"].toString(), "applied");
    QVERIFY(!game.exists(path));
    QVERIFY(!manage.preview(toggle));
    auto filtered = query;
    filtered["state"] = "disabled";
    item = first(list.invoke(filtered));
    QVERIFY(item.contains("enabled") && !item["enabled"].toBool() &&
            !item.contains("worldRef"));
    QVERIFY(item["resourceRef"].toString() != ref);
    toggle["resourceRef"] = item["resourceRef"];
    toggle["action"] = "enable";
    review = manage.preview(toggle);
    QVERIFY(review);
    QCOMPARE(applyReview(*review)["status"].toString(), "applied");
    QCOMPARE(fixture::read(game.filePath(path)), bytes);
    if (isWorld)
      worldRef = forWorld(list, "New World");
  }
  QVERIFY(f.downloads.requests.isEmpty());
  QVERIFY(!game.exists("options.txt") && !f.peer.exists("saves/New World"));
  const auto cache = game.filePath("zml/map-archives/New World/Map.zip");
  QCOMPARE(fixture::read(cache),
           fixture::read(game.filePath(inbox("Map.zip"))));
  QVERIFY(game.rename("saves/New World", "saves/Renamed"));
  const auto cached =
      first(list.invoke({{"kind", "worlds"}, {"query", "New World"}}));
  QVERIFY(cached["cacheOnly"].toBool() && !cached.contains("resourceRef") &&
          !cached.contains("worldRef"));
  QVERIFY(!manage.preview({{"kind", "worlds"},
                           {"action", "import"},
                           {"newName", "New World"},
                           {"archiveRef", refFor(preview, "Map.zip")}}));
  QVERIFY(game.exists("saves/Renamed/level.dat"));
}

void ResourceAssistantTest::worldBoundaries() {
  fixture::Fixture f;
  auto game = f.t.instance;
  const auto put = [&](const QString &name, const QByteArray &bytes) {
    return fixture::write(game.filePath(name), bytes);
  };
  QVERIFY(put("saves/One/level.dat", "initial"));
  QVERIFY(put("saves/One/region/r.0.0.mca", "chunks"));
  QVERIFY(put("saves/One/datapacks/demo.zip", datapack()));
  QVERIFY(put("saves/One/credentials.json", "excluded-fixture"));
  QVERIFY(put("saves/Two/level.dat", "other"));
  QVERIFY(put("zml/disabled-resources/saves/Three/level.dat", "disabled"));
  QVERIFY(put("screenshots/image.png", "picture"));
  auto tools = toolsFor(f);
  const auto list = tools["list_resources"];
  const auto world = forWorld(list, "One");
  QCOMPARE(world.size(), 24);
  QVERIFY(forWorld(list, "Three").isEmpty());
  const auto preview = tools["archive_preview"];
  const auto backup = tools["backup_world"];
  const Object args{{"worldRef", world}};
  const Object history{{"action", "world_history"}, {"worldRef", world}};
  const auto summary =
      preview.invoke({{"action", "export_world"}, {"worldRef", world}});
  QVERIFY(summary["singleWorld"].toBool() && !summary["screenshots"].toBool());
  QCOMPARE(summary["files"].toInt(), 3);
  QVERIFY(summary["hasExclusions"].toBool());
  const auto initial = backup.preview(args);
  QVERIFY(initial && initial->details.contains("One") &&
          !initial->details.contains("Two"));
  QCOMPARE(preview.invoke(history)["total"].toInt(), 0);
  QVERIFY(put("saves/One/region/r.0.0.mca", "edited"));
  QCOMPARE(applyReview(*initial)["status"].toString(), "failed");
  QCOMPARE(preview.invoke(history)["total"].toInt(), 0);
  auto reviewed = backup.preview(args);
  QVERIFY(reviewed);
  {
    const auto held = InstanceModLock::acquire(game);
    QVERIFY(held && !backup.preview(args));
    QCOMPARE(applyReview(*reviewed)["status"].toString(), "failed");
  }
  std::stop_source stop;
  stop.request_stop();
  QCOMPARE(applyReview(*reviewed, stop.get_token())["status"].toString(),
           "failed");
  QCOMPARE(preview.invoke(history)["total"].toInt(), 0);
  reviewed = backup.preview(args);
  QVERIFY(reviewed);
  const auto result = applyReview(*reviewed);
  QCOMPARE(result["status"].toString(), "applied");
  QCOMPARE(result["scope"].toString(), "oneWorld");
  QCOMPARE(result["files"].toInt(), 3);
  QVERIFY(result["hasExclusions"].toBool() && !result["worldChanged"].toBool());
  QVERIFY(lc::createWorldSnapshot(game, "Two", "synthetic other"));
  const auto rows = preview.invoke(history);
  QCOMPARE(rows["total"].toInt(), 1);
  QCOMPARE(first(rows)["ref"], result["ref"]);
  QCOMPARE(first(rows)["files"].toInt(), 3);
  const auto snapshots = lc::snapshots(game);
  QVERIFY(snapshots && snapshots->size() == 2);
  for (const auto &item : *snapshots) {
    if (item.world != "One")
      continue;
    const auto manifest =
        fixture::read(QDir(item.path).filePath("zml-instance.json"));
    QVERIFY(manifest.contains("datapacks/demo.zip") &&
            manifest.contains("region/r.0.0.mca"));
    QVERIFY(!manifest.contains("credentials.json") &&
            !manifest.contains("image.png") && !manifest.contains("Two"));
  }
  QCOMPARE(fixture::read(game.filePath("saves/One/level.dat")), "initial");
  QCOMPARE(fixture::read(game.filePath("saves/Two/level.dat")), "other");
  QVERIFY(game.rename("saves/One/level.dat", "saves/One/previous.dat"));
  QVERIFY(put("saves/One/level.dat", "replaced"));
  QVERIFY(!backup.preview(args));
  QVERIFY(preview.invoke(history).contains("error"));
  QVERIFY(!tools["manage_resource"].preview(
      {{"action", "remove"}, {"kind", "worlds"}, {"worldRef", world}}));
  QVERIFY(game.exists("saves/One/previous.dat"));
}

void ResourceAssistantTest::archiveScope() {
  fixture::Fixture f;
  auto game = f.t.instance;
  const auto put = [&](const QString &name, const QByteArray &bytes) {
    return fixture::write(game.filePath(name), bytes);
  };
  QVERIFY(put("saves/Enabled/level.dat", "world"));
  QVERIFY(put("zml/disabled-resources/saves/Disabled/level.dat", "saved"));
  QVERIFY(put("screenshots/image.png", "picture"));
  QVERIFY(put("options.txt", "volume"));
  QVERIFY(put("config/options.toml", "synthetic_content"));
  QVERIFY(put("config/credentials.json", "excluded-fixture"));
  QVERIFY(put("zml/sync.json", "excluded-fixture"));
  QVERIFY(put("zml/jvmArgs.json", "[]"));
  QVERIFY(put("resourcepacks/demo.zip", pack()));
  const auto preview = toolsFor(f)["archive_preview"];
  for (const auto &action : QStringList{"export_backup", "export_zml",
                                        "export_prism", "export_mrpack"}) {
    const auto value = preview.invoke({{"action", action}});
    QVERIFY2(!value.contains("error"), qPrintable(action));
    const bool full = action == "export_backup";
    for (const auto &key :
         {"enabledWorlds", "disabledWorlds", "screenshots", "gameOptions"})
      QVERIFY(value.contains(key) && value[key].toBool() == full);
    for (const auto &key : {"online", "changed", "accounts", "jvmSettings",
                            "cloudBinding", "encrypted"})
      QVERIFY(value.contains(key) && !value[key].toBool());
    const auto json = QJsonDocument(value).toJson();
    QVERIFY(!json.contains("excluded-fixture") &&
            !json.contains("synthetic_content") &&
            !json.contains(f.temp.path().toUtf8()) &&
            !json.contains("https://"));
    if (action == "export_mrpack") {
      QVERIFY(!value["includesModBinaries"].toBool() &&
              !value["distributionVerified"].toBool());
      QCOMPARE(value["selectedConfigurations"].toInt(), 0);
      continue;
    }
    const auto kind = full                       ? lc::ArchiveKind::Backup
                      : action == "export_prism" ? lc::ArchiveKind::Prism
                                                 : lc::ArchiveKind::Export;
    const auto name = action + ".zip";
    const auto path = f.temp.filePath(name);
    QVERIFY(lc::writeArchive(game, path, kind));
    QVERIFY(put(inbox(name), fixture::read(path)));
    const auto ref = refFor(preview, name);
    QCOMPARE(ref.size(), 24);
    const Object args{{"action", "import_instance"},
                      {"newName", "Future"},
                      {"archiveRef", ref}};
    const auto imported = preview.invoke(args);
    QVERIFY2(imported["createsTarget"].toBool(), qPrintable(action));
    QCOMPARE(imported["saveFiles"].toInt(), int(full));
    QCOMPARE(imported["disabledSaveFiles"].toInt(), int(full));
    QCOMPARE(imported["screenshots"].toInt(), int(full));
    QCOMPARE(imported["removed"].toInt(), 0);
    QCOMPARE(imported["replaced"].toInt(), 0);
    QVERIFY(imported["generatesInstanceConfig"].toBool());
    QCOMPARE(imported["added"].toInt(), value["files"].toInt() + 1);
    QCOMPARE(imported["files"].toInt(), value["files"].toInt());
    QCOMPARE(imported["bytes"].toInteger(), value["bytes"].toInteger());
    QVERIFY(!f.t.root.exists("instances/Future"));
    auto forbidden = args;
    forbidden["newName"] = "peer";
    QVERIFY(preview.invoke(forbidden).contains("error"));
  }
  const auto path = f.temp.filePath("one.zip");
  QVERIFY(lc::exportWorld(game, "Enabled", path));
  QVERIFY(put(inbox("one.zip"), fixture::read(path)));
  Object args{{"action", "import_world"},
              {"archiveRef", refFor(preview, "one.zip")},
              {"newName", "Future"}};
  const auto imported = preview.invoke(args);
  QVERIFY(imported["createsTarget"].toBool() &&
          !imported["worldCompatibilityVerified"].toBool());
  QCOMPARE(imported["saveFiles"].toInt(), 1);
  for (const auto &name : {"Enabled", "Disabled", "../outside", "."}) {
    args["newName"] = name;
    QVERIFY(preview.invoke(args).contains("error"));
  }
  QVERIFY(!game.exists("saves/Future"));
  QVERIFY(f.downloads.requests.isEmpty());
}

void ResourceAssistantTest::migrationPreview() {
  fixture::Fixture f;
  auto game = f.t.instance;
  const auto put = [&](const QString &name, const QByteArray &bytes) {
    return fixture::write(game.filePath(name), bytes);
  };
  QVERIFY(put("saves/Enabled/level.dat", "first"));
  QVERIFY(put("zml/disabled-resources/saves/Disabled/level.dat", "second"));
  QVERIFY(put("screenshots/pic.png", "fixture"));
  const auto unchanged = fixture::read(game.filePath("zml/config.json"));
  QVERIFY(put(inbox("fixed.mrpack"),
              f.pack(1, {{"config/demo.toml", "new"}},
                     {{"resourcepacks/fresh.zip", pack()}}, "0.17.1")));
  QVERIFY(put(inbox("floating.mrpack"),
              f.pack(2, {{"config/demo.toml", "test"}}, {}, "latest")));
  const auto preview = toolsFor(f)["archive_preview"];
  Object args{{"action", "migration"},
              {"archiveRef", refFor(preview, "fixed.mrpack")},
              {"newName", "Next"}};
  QVERIFY(preview.invoke(args).contains("error"));
  for (const auto &answer : QStringList{"yes", "no"}) {
    args["copySaves"] = answer;
    const auto value = preview.invoke(args);
    QVERIFY2(value["previewOnly"].toBool(),
             qPrintable(QJsonDocument(value).toJson()));
    QCOMPARE(value["source"].toString(), "modrinth");
    QCOMPARE(value["saveFiles"].toInt(), answer == "yes" ? 2 : 0);
    QCOMPARE(value["includesDisabledWorlds"].toBool(), answer == "yes");
    QVERIFY(value["originalUnchanged"].toBool() &&
            !value["createsSaveBackup"].toBool());
    QVERIFY(!value["worldCompatibilityVerified"].toBool());
    QVERIFY(!value["online"].toBool() && !value["changed"].toBool());
    QVERIFY(value["packDownloadBytes"].toInteger() > 0);
    QVERIFY(!value["versionChanged"].toBool());
    QVERIFY(QJsonDocument(value).toJson().contains("0.17.1"));
    QVERIFY(!QJsonDocument(value).toJson().contains("https://"));
  }
  args["archiveRef"] = refFor(preview, "floating.mrpack");
  QVERIFY(preview.invoke(args).contains("error"));
  const Object index{{"formatVersion", 1},
                     {"game", "minecraft"},
                     {"name", "Demo"},
                     {"versionId", "3"},
                     {"files", Array{}},
                     {"dependencies", Object{{"minecraft", "1.21.1"},
                                             {"fabric-loader", "0.17.1"}}}};
  QVERIFY(
      put(inbox("next.mrpack"),
          fixture::zip({{"modrinth.index.json", QJsonDocument(index).toJson()},
                        {"overrides/config/demo.toml", "new"}})));
  args["archiveRef"] = refFor(preview, "next.mrpack");
  const auto next = preview.invoke(args);
  QVERIFY(next["versionChanged"].toBool() && next["warnings"].toInt() > 0);
  QVERIFY(!f.t.root.exists("instances/Next") && f.downloads.requests.isEmpty());
  QCOMPARE(fixture::read(game.filePath("zml/config.json")), unchanged);
  QCOMPARE(fixture::read(game.filePath("saves/Enabled/level.dat")), "first");
  QCOMPARE(fixture::read(game.filePath(
               "zml/disabled-resources/saves/Disabled/level.dat")),
           "second");
}

void ResourceAssistantTest::scopeAndIdentity() {
  fixture::Fixture f;
  fixture::Fixture other;
  auto game = f.t.instance;
  const auto path = game.filePath(inbox("safe.zip"));
  QVERIFY(fixture::write(path, pack()));
  QVERIFY(fixture::write(f.peer.filePath("payload.zip"), pack()));
  QVERIFY(fixture::write(game.filePath(inbox("private-token.zip")), pack()));
  const auto tools = toolsFor(f);
  const auto preview = tools["archive_preview"];
  const auto list = tools["list_resources"];
  const auto manage = tools["manage_resource"];
#ifndef Q_OS_WIN
  QVERIFY(QFile::link(f.peer.filePath("payload.zip"),
                      game.filePath(inbox("sym.zip"))));
  std::error_code ec;
  std::filesystem::create_hard_link(
      QFileInfo(f.peer, "payload.zip").filesystemFilePath(),
      QFileInfo(game, inbox("hard.zip")).filesystemFilePath(), ec);
  QVERIFY(!ec);
#endif
  const auto files = preview.invoke({{"action", "inbox"}});
  QCOMPARE(files["total"].toInt(), 1);
  const auto ref = refFor(preview, "safe.zip");
  QCOMPARE(ref.size(), 24);
  const Object args{
      {"kind", "resources"}, {"action", "import"}, {"archiveRef", ref}};
  const auto plan = manage.preview(args);
  QVERIFY(plan);
  QVERIFY(fixture::write(other.t.instance.filePath(inbox("safe.zip")), pack()));
  QVERIFY(!toolsFor(other)["manage_resource"].preview(args));
  // 即使保持同一文件身份、大小和修改时间，预览固定的摘要仍能拦住内容替换。
  const auto modified = QFileInfo(path).lastModified();
  QFile changed(path);
  QVERIFY(changed.open(QIODevice::ReadWrite));
  QCOMPARE(changed.write("X", 1), 1);
  QVERIFY(changed.flush());
  QVERIFY(changed.setFileTime(modified, QFileDevice::FileModificationTime));
  changed.close();
  QCOMPARE(refFor(preview, "safe.zip"), ref);
  QCOMPARE(applyReview(*plan)["status"].toString(), "failed");
  QVERIFY(fixture::write(path, pack()));
  auto again = args;
  again["archiveRef"] = refFor(preview, "safe.zip");
  const auto renamed = manage.preview(again);
  QVERIFY(renamed);
  QVERIFY(game.rename(inbox("safe.zip"), inbox("old.zip")));
  QVERIFY(fixture::write(path, shader()));
  QCOMPARE(applyReview(*renamed)["status"].toString(), "failed");
  QVERIFY(!manage.preview(args));
  QVERIFY(!game.exists("resourcepacks/safe.zip"));
  QVERIFY(
      fixture::write(game.filePath("resourcepacks/Folder/pack.mcmeta"), "{}"));
  QVERIFY(fixture::write(game.filePath("resourcepacks/Folder/assets/demo.txt"),
                         "first"));
  const auto row =
      first(list.invoke({{"kind", "resources"}, {"query", "folder"}}));
  QCOMPARE(row["resourceRef"].toString().size(), 24);
  const Object toggle{{"kind", "resources"},
                      {"action", "disable"},
                      {"resourceRef", row["resourceRef"]}};
  auto move = manage.preview(toggle);
  QVERIFY(move);
  QVERIFY(fixture::write(game.filePath("resourcepacks/Folder/assets/demo.txt"),
                         "other"));
  QCOMPARE(applyReview(*move)["status"].toString(), "failed");
  QVERIFY(game.exists("resourcepacks/Folder/assets/demo.txt"));
#ifndef Q_OS_WIN
  QVERIFY(QFile::link(f.peer.filePath("payload.zip"),
                      game.filePath("resourcepacks/Folder/extra.zip")));
  auto linked = toggle;
  linked["resourceRef"] = first(
      list.invoke({{"kind", "resources"}, {"query", "Folder"}}))["resourceRef"];
  QCOMPARE(linked["resourceRef"].toString().size(), 24);
  QVERIFY(!manage.preview(linked));
  QVERIFY(game.rename("zml/assistant-imports", "zml/previous-imports"));
  QVERIFY(QFile::link(f.peer.absolutePath(),
                      game.filePath("zml/assistant-imports")));
  QVERIFY(preview.invoke({{"action", "inbox"}}).contains("error"));
#endif
  auto root = f.t.root;
  QVERIFY(root.rename("instances/demo", "instances/old"));
  QVERIFY(
      fixture::write(game.filePath("zml/config.json"),
                     R"({"minecraftVersion":"1.21","fabricVersion":"0.16"})"));
  QVERIFY(preview.invoke({{"action", "inbox"}}).contains("error"));
  QVERIFY(!manage.preview(toggle));
  QCOMPARE(fixture::read(f.peer.filePath("payload.zip")), pack());
  QVERIFY(!f.peer.exists("resourcepacks"));
}

QTEST_GUILESS_MAIN(ResourceAssistantTest)
#include "ResourceAssistantTest.moc"
