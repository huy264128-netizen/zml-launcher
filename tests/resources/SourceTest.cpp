#include "Download/MirrorSources.hpp"
#include "MockApi.hpp"
#include "ModSource/CurseForgeSource.hpp"
#include "ModSource/ModrinthSource.hpp"
#include <QtTest>

namespace {
template <class T> T await(QFuture<T> future) {
  if (!QTest::qWaitFor([&] { return future.isFinished(); }, 4000))
    qFatal("Fixture did not finish");
  return future.result();
}
} // namespace

class SourceTest : public QObject {
  Q_OBJECT
  MockApi api;
  QJsonObject project, file;
  const ModRef ref{"curseforge", "81", "93"};

private slots:
  void initTestCase() {
    QVERIFY(api.listen(QHostAddress::LocalHost));
    CurseForgeSource::setFixturePort(api.serverPort());
  }
  void init() {
    api.status = 200;
    api.received.clear();
    QVERIFY(CurseForgeSource::setSessionKey("mock-token"));
    project = MockApi::project();
    file = MockApi::file();
    api.respond = [this](const MockApi::Request &req) {
      return MockApi::curse(req, project, file);
    };
  }

  void mirrorQueries() {
    using namespace zml::sources;
    auto reset = qScopeGuard([] {
      Routes::setEnabled(Platform::CurseForge, {"official"});
      Routes::setEnabled(Platform::Modrinth, {"official"});
      ModrinthSource::setFixturePort(0);
    });
    ModrinthSource::setFixturePort(api.serverPort());
    ModrinthSource modrinth;
    CurseForgeSource curse;
    api.respond = [this](MockApi::Request req) {
      const auto path = req.url.path();
      api.status = path.startsWith("/modrinth/") ? 404
                   : path.startsWith("/v1/") ? 503 : 200;
      if (path.startsWith("/curseforge/")) {
        req.url.setPath(path.mid(11));
        return MockApi::curse(req, project, file);
      }
      return QJsonDocument(QJsonObject{{"hits", QJsonArray{}}});
    };
    QVERIFY(Routes::setEnabled(Platform::Modrinth, {"mcim", "official"}));
    QVERIFY(await(modrinth.search({"a+b", {}, {}})));
    QCOMPARE(api.received.size(), 2);
    QCOMPARE(api.received.first().url.path(), "/modrinth/v2/search");
    QCOMPARE(api.received.last().url.path(), "/v2/search");
    QCOMPARE(api.received.first().url.query(), api.received.last().url.query());
    QVERIFY(!api.received.first().keyMatches && !api.received.last().keyMatches);
    QVERIFY(Routes::setEnabled(Platform::Modrinth, {"mcim"}));
    QVERIFY(!await(modrinth.search({})));
    QCOMPARE(api.received.size(), 3);
    api.received.clear();
    QVERIFY(Routes::setEnabled(Platform::CurseForge, {"official", "mcim"}));
    QVERIFY(await(curse.search({})));
    QCOMPARE(api.received.size(), 2);
    QVERIFY(api.received.first().keyMatches);
    QVERIFY(!api.received.last().keyMatches);
    QCOMPARE(api.received.last().url.path(), "/curseforge/v1/mods/search");
    QVERIFY(await(curse.pinnedFiles({ref})));
    QCOMPARE(api.received.size(), 6);
    for (int i : {2, 4}) {
      QCOMPARE(api.received.at(i + 1).method, "POST");
      QVERIFY(!api.received.at(i + 1).keyMatches);
      QCOMPARE(api.received.at(i).body, api.received.at(i + 1).body);
    }
    QVERIFY(CurseForgeSource::setSessionKey({}));
    QVERIFY(CurseForgeSource::available());
    QVERIFY(await(curse.search({})));
    QCOMPARE(api.received.size(), 7);
    QCOMPARE(api.received.last().url.path(), "/curseforge/v1/mods/search");
    QVERIFY(CurseForgeSource::setSessionKey("mock-token"));
    api.respond = [this](const MockApi::Request &) {
      api.status = 403;
      return QJsonDocument{};
    };
    QVERIFY(!await(curse.search({})));
    QCOMPARE(api.received.size(), 8);
    QVERIFY(api.received.last().keyMatches);
  }

  void access() {
    CurseForgeSource source;
    QVERIFY(CurseForgeSource::setSessionKey({}));
    QVERIFY(!CurseForgeSource::setSessionKey("bad\r\nheader"));
    const auto absent = await(source.search({}));
    QVERIFY(!absent);
    QCOMPARE(absent.error().code, ModSourceError::Code::AccessDenied);
    QVERIFY(api.received.isEmpty());
    QVERIFY(CurseForgeSource::setSessionKey("mock-token"));
    CurseForgeSource::setFixturePort(0);
    auto isolated = await(source.search({}));
    CurseForgeSource::setFixturePort(api.serverPort());
    QVERIFY(!isolated &&
            isolated.error().code == ModSourceError::Code::Network);
    QVERIFY(api.received.isEmpty());
    for (int status : {401, 403, 404, 429, 302, 500}) {
      api.status = status;
      const auto result = await(source.search({}));
      QVERIFY(!result);
      QCOMPARE(result.error().code,
               status == 429   ? ModSourceError::Code::RateLimited
               : status == 404 ? ModSourceError::Code::NotFound
               : status == 401 || status == 403
                   ? ModSourceError::Code::AccessDenied
                   : ModSourceError::Code::Network);
      QVERIFY(!result.error().message.contains("mock-token"));
    }
    QCOMPARE(api.received.size(), 6);
    for (const auto &request : api.received) {
      QCOMPARE(request.url.path(), "/v1/mods/search");
      QVERIFY(request.keyMatches);
      QVERIFY(!request.url.toString().contains("mock-token"));
    }
  }
  void query() {
    CurseForgeSource source;
    const QList<QPair<ResourceKind, int>> kinds{
        {ResourceKind::Mod, 6},
        {ResourceKind::Modpack, 4471},
        {ResourceKind::ResourcePack, 12},
        {ResourceKind::ShaderPack, 6552},
        {ResourceKind::DataPack, 6945},
        {ResourceKind::World, 17}};
    for (const auto &[kind, id] : kinds) {
      project["classId"] = id;
      const ModFilter filter{"1.21.1", "quilt", kind};
      auto result = await(source.search({"a+b", filter, {}}));
      QVERIFY2(result, qPrintable(result ? "" : result.error().message));
      QCOMPARE(result->projects.size(), 1);
      QCOMPARE(result->projects.first().kind, kind);
      QCOMPARE(result->nextCursor, "1");
      QUrlQuery params(api.received.last().url);
      QCOMPARE(params.queryItemValue("classId").toInt(), id);
      QCOMPARE(params.queryItemValue("searchFilter", QUrl::FullyDecoded),
               "a+b");
      QCOMPARE(params.queryItemValue("gameId"), "432");
      QCOMPARE(params.queryItemValue("gameVersion"), "1.21.1");
      QCOMPARE(params.queryItemValue("modLoaderType").toInt(),
               kind == ResourceKind::Mod || kind == ResourceKind::Modpack ? 5 : 0);
      auto info =
          await(source.getModInfo({result->projects.first().ref, filter, "1"}));
      QVERIFY(info);
      QCOMPARE(info->nextCursor, "2");
      QCOMPARE(info->releases.size(), 1);
      QCOMPARE(QUrlQuery(api.received.last().url).queryItemValue("index"), "1");
    }
    const auto count = api.received.size();
    QVERIFY(!await(source.search({{}, {}, "10000"})));
    QVERIFY(!await(source.getModInfo({{"curseforge", "../81", {}}, {}, {}})));
    QVERIFY(!await(source.getModInfo({ref, {"1.21.1", "quilt"}, {}})));
    QCOMPARE(api.received.size(), count);
  }
  void dependenciesAndPins() {
    CurseForgeSource source;
    QJsonArray dependencies;
    for (int i = 1; i <= 6; ++i)
      dependencies.append(QJsonObject{{"modId", i}, {"relationType", i}});
    file["dependencies"] = dependencies;
    auto exact = await(source.getModInfo({ref, {}, {}}));
    QVERIFY(exact);
    const auto &release = exact->releases.first();
    QCOMPARE(release.releaseId, "93");
    QCOMPARE(release.loaders, QStringList{"quilt"});
    QCOMPARE(release.minecraftVersions, QStringList{"1.21.1"});
    QCOMPARE(release.files.first().urls.size(), 1);
    QCOMPARE(release.files.first().hashes.value("sha1").size(), 40);
    using K = ModDependency::Kind;
    const QList<K> expected{K::Embedded, K::Optional,     K::Required,
                            K::Unknown,  K::Incompatible, K::Embedded};
    QVERIFY(release.dependencies);
    QCOMPARE(release.dependencies->size(), expected.size());
    for (int i = 0; i < expected.size(); ++i) {
      QCOMPARE(release.dependencies->at(i).kind, expected.at(i));
      QCOMPARE(release.dependencies->at(i).target->sourceId, "curseforge");
    }
    auto batch = await(source.pinnedFiles({ref}));
    QVERIFY(batch);
    QCOMPARE(batch->first().project.ref.projectId, "81");
    QCOMPARE(api.received.at(2).method, "POST");
    QCOMPARE(api.received.at(2).body["fileIds"].toArray(), QJsonArray{93});
    QCOMPARE(api.received.at(3).body["modIds"].toArray(), QJsonArray{81});
    QVERIFY(await(source.getModInfo({{"curseforge", {}, "93"}, {}, {}})));
    QVERIFY(!await(source.pinnedFiles({ref, ref})));
    file["modId"] = 82;
    QVERIFY(!await(source.pinnedFiles({ref})));
    QVERIFY(!await(source.getModInfo({ref, {}, {}})));
    file["modId"] = 81;
    file["id"] = 94;
    QVERIFY(!await(source.getModInfo({ref, {}, {}})));
  }
  void restrictions() {
    CurseForgeSource source;
    project["allowModDistribution"] = false;
    QVERIFY(!await(source.getModInfo({ref, {}, {}})));
    QCOMPARE(api.received.size(), 1);
    QVERIFY(!await(source.pinnedFiles({ref})));
    project["allowModDistribution"] = true;
    for (const auto &url :
         {QString(), QString("http://mediafilez.forgecdn.net/file"),
          QString("https://forged-forgecdn.net/file"),
          QString("https://user@edge.forgecdn.net/file")}) {
      file["downloadUrl"] = url;
      auto info = await(source.getModInfo({ref, {}, {}}));
      QVERIFY(info);
      QVERIFY(info->releases.first().files.first().urls.isEmpty());
    }
    for (const QString key :
         {"isAvailable", "isServerPack", "isEarlyAccessContent", "hashes"}) {
      file = MockApi::file();
      file[key] = key != "isAvailable";
      auto info = await(source.getModInfo({ref, {}, {}}));
      QVERIFY(info);
      QVERIFY(info->releases.first().files.first().urls.isEmpty());
    }
  }
  void distributionMetadata() {
    CurseForgeSource source;
    for (const int status : {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 19, 98}) {
      file["fileStatus"] = status;
      auto info = await(source.getModInfo({ref, {}, {}}));
      QVERIFY(info);
      QCOMPARE(!info->releases.first().files.first().urls.isEmpty(),
               status == 4 || status == 10);
    }
    file = MockApi::file();
    project.remove("allowModDistribution");
    QVERIFY(!await(source.pinnedFiles({ref})));
    project["allowModDistribution"] = QJsonValue::Null;
    QVERIFY(await(source.pinnedFiles({ref})));
    project["isAvailable"] = false;
    QVERIFY(!await(source.pinnedFiles({ref})));
    project = MockApi::project();
    file["isEarlyAccessContent"] = "unknown";
    auto info = await(source.getModInfo({ref, {}, {}}));
    QVERIFY(info && info->releases.first().files.first().urls.isEmpty());
    file = MockApi::file();
    QJsonArray hashes = file["hashes"].toArray();
    hashes.append(QJsonObject{{"algo", 1}, {"value", QString(40, '0')}});
    file["hashes"] = hashes;
    QVERIFY(!await(source.getModInfo({ref, {}, {}})));
    QVERIFY(!await(source.pinnedFiles({ref})));
  }

  void batches() {
    CurseForgeSource source;
    QList<ModRef> refs;
    QJsonArray files;
    for (int i = 0; i < 50; ++i) {
      auto entry = file;
      entry["id"] = 93 + i;
      files.prepend(entry);
      refs.append({"curseforge", "81", QString::number(93 + i)});
    }
    QJsonArray projects{project};
    api.respond = [&](const MockApi::Request &req) {
      return QJsonDocument(QJsonObject{
          {"data", req.url.path() == "/v1/mods/files" ? files : projects}});
    };
    auto result = await(source.pinnedFiles(refs));
    QVERIFY(result && result->size() == 50);
    QCOMPARE(result->first().releases.first().releaseId, "93");
    QCOMPARE(result->last().releases.first().releaseId, "142");
    QCOMPARE(api.received.last().body["modIds"].toArray(), QJsonArray{81});
    auto tooMany = refs;
    tooMany.append({"curseforge", "81", "143"});
    QVERIFY(!await(source.pinnedFiles(tooMany)));
    QCOMPARE(api.received.size(), 2);
    auto extra = project;
    extra["id"] = 82;
    projects.append(extra);
    QVERIFY(!await(source.pinnedFiles(refs)));
    projects = {project, project};
    QVERIFY(!await(source.pinnedFiles(refs)));
    projects = {project};
    files.removeFirst();
    QVERIFY(!await(source.pinnedFiles(refs)));
    files.append(file);
    QVERIFY(!await(source.pinnedFiles(refs)));
  }

  void modrinthKinds() {
    api.respond = [](const MockApi::Request &request) {
      if (request.url.path().endsWith("/version"))
        return QJsonDocument(QJsonArray{});
      if (request.url.path().endsWith("/search"))
        return QJsonDocument(QJsonObject{
            {"hits", QJsonArray{QJsonObject{{"project_id", "proj"}}}}});
      return QJsonDocument(QJsonObject{{"id", "proj"}});
    };
    ModrinthSource source(
        {"fixture",
         "fixture",
         QUrl(QString("http://127.0.0.1:%1/v2/").arg(api.serverPort())),
         {},
         false});
    const QList<QPair<ResourceKind, QString>> facets{
        {ResourceKind::Modpack, "modpack"},
        {ResourceKind::ResourcePack, "resourcepack"},
        {ResourceKind::ShaderPack, "shader"},
        {ResourceKind::DataPack, "datapack"},
        {ResourceKind::Mod, "mod"}};
    for (const auto &[kind, tag] : facets) {
      const ModFilter filter{"1.21.1", "quilt", kind};
      auto result = await(source.search({{}, filter, {}}));
      QVERIFY(result);
      const auto params = QUrlQuery(api.received.last().url)
                              .queryItemValue("facets", QUrl::FullyDecoded);
      QVERIFY(params.contains("project_type:" + tag));
      const bool byLoader = kind == ResourceKind::Mod || kind == ResourceKind::Modpack;
      QCOMPARE(params.contains("categories:quilt"), byLoader);
      QCOMPARE(result->projects.first().kind, kind);
      QCOMPARE(result->projects.first().projectUrl.path(), "/" + tag + "/proj");
      QVERIFY(
          await(source.getModInfo({result->projects.first().ref, filter, {}})));
      const auto loaders = QUrlQuery(api.received.last().url)
                               .queryItemValue("loaders", QUrl::FullyDecoded);
      QCOMPARE(loaders.contains("quilt"), byLoader);
      QCOMPARE(loaders.contains("datapack"), kind == ResourceKind::DataPack);
    }
    for (const auto &request : api.received)
      QVERIFY(!request.keyMatches);
    QVERIFY(!await(source.search({{}, {{}, {}, ResourceKind::World}, {}})));
  }

  void modpackIdentity() {
    const ModFilter pack{{}, {}, ResourceKind::Modpack};
    CurseForgeSource curse;
    QVERIFY(!await(curse.search({"demo", pack, {}})));
    api.received.clear();
    ModrinthSource source({"fixture", "fixture",
                           QUrl(QString("http://127.0.0.1:%1/v2/").arg(api.serverPort())), {}, false});
    QJsonObject data{{"project_id", "pack"}, {"id", "pack"}, {"project_type", "mod"}};
    api.respond = [&](const MockApi::Request &request) {
      if (request.url.path().endsWith("/search"))
        return QJsonDocument(QJsonObject{{"hits", QJsonArray{data}}});
      return QJsonDocument(data);
    };
    QVERIFY(!await(source.search({"demo", pack, {}})));
    const ModRef project{"modrinth", "pack", {}};
    QVERIFY(!await(source.getModInfo({project, pack, {}})));
    data["project_type"] = "modpack";
    data["id"] = "other";
    QVERIFY(!await(source.getModInfo({project, pack, {}})));
    QCOMPARE(api.received.size(), 3);
  }
};

QTEST_GUILESS_MAIN(SourceTest)
#include "SourceTest.moc"
