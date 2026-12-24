#include "Download/DownloadManager.hpp"
#include "InstallVersion/GameInstaller.hpp"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTest>
#include <QXmlStreamWriter>
#include <array>

// 后端只写本地测试数据；不启动 aria2，不链接 Qt Network。
class MemoryDownloads final : public DownloadManager {
public:
  struct Response {
    QByteArray body;
    DownloadTask::State state = DownloadTask::State::Complete;
    bool defer = false;
    bool onRefresh = false;
    bool writeFile = true;
    bool nullTask = false;
  };
  struct Request {
    DownloadTaskPtr task;
    Response response;
  };
  QList<Response> responses;
  QList<Request> requests;
  int refreshes = 0;

  DownloadTaskPtr download(QStringList urls, QString directory, QString name) override {
    if (responses.isEmpty())
      qFatal("Unexpected extra manifest download");
    const auto response = responses.takeFirst();
    auto task = DownloadTaskPtr::create(urls, directory, name);
    requests.append({task, response});
    if (response.nullTask)
      return {};
    if (!response.defer && !response.onRefresh)
      complete(requests.size() - 1);
    return task;
  }

  void refreshTask(const DownloadTaskPtr &task) override {
    ++refreshes;
    for (int i = 0; i < requests.size(); ++i) {
      if (requests[i].task == task && requests[i].response.onRefresh) {
        requests[i].response.onRefresh = false;
        complete(i);
        return;
      }
    }
  }

  void complete(int index) {
    // updateTask 发出信号时槽函数可能添加请求，因此不跨信号保留 QList 引用。
    const auto request = requests.at(index);
    if (request.response.state == DownloadTask::State::Complete && request.response.writeFile) {
      QFile file(QDir(request.task->directory()).filePath(request.task->fileName()));
      if (!file.open(QIODevice::WriteOnly) || file.write(request.response.body) != request.response.body.size())
        qFatal("Cannot write test manifest");
      file.close();
    }
    updateTask(request.task, request.response.state, request.response.body.size(),
               request.response.body.size(), QStringLiteral("test backend failure"));
  }
};

using Versions = QHash<QString, QStringList>;
using Fetch = void (GameInstaller::*)();
using Cache = Versions GameInstaller::*;
struct Loader { Fetch fetch; int type; Cache cache; };
static const std::array loaders{
    Loader{&GameInstaller::fetchForgeManifest, GameInstaller::Forge, &GameInstaller::forge},
    Loader{&GameInstaller::fetchNeoForgeManifest, GameInstaller::NeoForge, &GameInstaller::neoforge},
    Loader{&GameInstaller::fetchFabricManifest, GameInstaller::Fabric, &GameInstaller::fabric},
    Loader{&GameInstaller::fetchOptiFineManifest, GameInstaller::OptiFine, &GameInstaller::optifine},
    Loader{&GameInstaller::fetchLiteLoaderManifest, GameInstaller::LiteLoader, &GameInstaller::liteloader},
    Loader{&GameInstaller::fetchRiftManifest, GameInstaller::Rift, &GameInstaller::rift},
    Loader{&GameInstaller::fetchCleanroomLoaderManifest, GameInstaller::CleanroomLoader, &GameInstaller::cleanroomLoader},
    Loader{&GameInstaller::fetchQuiltManifest, GameInstaller::Quilt, &GameInstaller::quilt}};

static QByteArray maven(const QString &group, const QString &artifact, const QStringList &versions) {
  QByteArray bytes;
  QXmlStreamWriter xml(&bytes);
  xml.writeStartElement("metadata");
  xml.writeTextElement("groupId", group);
  xml.writeTextElement("artifactId", artifact);
  xml.writeStartElement("versioning");
  xml.writeStartElement("versions");
  for (const auto &version : versions)
    xml.writeTextElement("version", version);
  xml.writeEndElement();
  xml.writeEndElement();
  xml.writeEndElement();
  return bytes;
}

static QByteArray vanillaManifest() {
  QJsonArray versions;
  for (const auto &type : {"release", "snapshot", "old_beta", "old_alpha"}) {
    versions.append(QJsonObject{{"id", QString(type) + "-test"}, {"type", type},
                                {"url", "https://example.test/version.json"},
                                {"sha1", QString(40, 'a')},
                                {"releaseTime", "2025-01-01T00:00:00+00:00"}});
  }
  return QJsonDocument(QJsonObject{{"versions", versions}}).toJson();
}

// 单项刷新测试先完成构造函数触发的初始化，再独立验证后续刷新行为。
static bool finishStartup(MemoryDownloads &manager, GameInstaller &installer) {
  manager.responses.append({vanillaManifest()});
  manager.responses.append({"{}"});
  manager.responses.append({maven("net.neoforged", "neoforge", {})});
  manager.responses.append({maven("net.neoforged", "forge", {})});
  manager.responses.append({R"({"intermediary":[],"loader":[]})"});
  manager.responses.append({"[]"});
  manager.responses.append({R"({"versions":{}})"});
  manager.responses.append({"[]"});
  manager.responses.append({maven("com.cleanroommc", "cleanroom", {})});
  manager.responses.append({R"({"game":[],"loader":[]})"});
  if (!QTest::qWaitFor([&] { return installer.completedManifests.all(); }, 2000))
    return false;
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  manager.requests.clear();
  manager.refreshes = 0;
  installer.completedManifests.reset();
  installer.release.clear();
  installer.snapshot.clear();
  installer.old_beta.clear();
  installer.old_alpha.clear();
  for (const auto &loader : loaders)
    (installer.*loader.cache).clear();
  return manager.responses.isEmpty();
}

class ManifestTest : public QObject {
  Q_OBJECT
private slots:
  void completionMaskAndUnifiedReady() {
    MemoryDownloads manager;
    GameInstaller installer(manager);
    QVERIFY(installer.completedManifests.none());
    manager.responses.append({vanillaManifest()});
    manager.responses.append({"{}"});
    manager.responses.append({maven("net.neoforged", "neoforge", {"21.1.1"})});
    manager.responses.append({maven("net.neoforged", "forge", {"1.20.1-47.1.5"})});
    manager.responses.append({R"({"intermediary":[],"loader":[]})"});
    manager.responses.append({"[]"});
    manager.responses.append({R"({"versions":{}})"});
    manager.responses.append({"[]"});
    manager.responses.append({maven("com.cleanroommc", "cleanroom", {})});
    manager.responses.append({R"({"game":[],"loader":[]})"});
    bool stateVisibleInEverySignal = true;
    std::bitset<GameInstaller::ManifestCount> signalled;
    connect(&installer, &GameInstaller::ready, &installer, [&](int type) {
      if (type < 0 || type >= GameInstaller::ManifestCount ||
          !installer.completedManifests.test(type)) {
        stateVisibleInEverySignal = false;
        return;
      }
      signalled.set(type);
    });
    QSignalSpy ready(&installer, &GameInstaller::ready);
    QSignalSpy failed(&installer, &GameInstaller::manifestFetchFailed);
    // 构造函数已经启动九种获取；此处不再手动调用 fetch。
    QVERIFY(manager.requests.isEmpty());
    QVERIFY(installer.completedManifests.none());
    QTRY_COMPARE(ready.count(), int(GameInstaller::ManifestCount));
    QCOMPARE(failed.count(), 0);
    QVERIFY(stateVisibleInEverySignal);
    QVERIFY(signalled.all());
    QVERIFY(installer.completedManifests.all());
    QCOMPARE(manager.requests.size(), 10); // NeoForge 两份固定完整 XML。
  }

  void refreshResetsOnlyItsCompletionBit() {
    MemoryDownloads manager;
    GameInstaller installer(manager);
    QVERIFY(finishStartup(manager, installer));
    manager.responses.append({R"({"1.20.1":["1.20.1-47.1.1"]})"});
    QSignalSpy ready(&installer, &GameInstaller::ready);
    QSignalSpy failed(&installer, &GameInstaller::manifestFetchFailed);
    installer.fetchForgeManifest();
    QTRY_COMPARE(ready.count(), 1);
    const auto previous = installer.forge;
    installer.completedManifests.set(GameInstaller::Fabric);
    manager.responses.append({"", DownloadTask::State::Failed, true});
    installer.fetchForgeManifest();
    installer.fetchForgeManifest();
    QVERIFY(!installer.completedManifests.test(GameInstaller::Forge));
    QVERIFY(installer.completedManifests.test(GameInstaller::Fabric));
    QTRY_COMPARE(manager.requests.size(), 2);
    manager.complete(1);
    QCOMPARE(failed.count(), 1);
    QCOMPARE(ready.count(), 1);
    QCOMPARE(installer.forge, previous);
    QVERIFY(!installer.completedManifests.test(GameInstaller::Forge));
    QVERIFY(installer.completedManifests.test(GameInstaller::Fabric));
    manager.responses.append({"{}"});
    installer.fetchForgeManifest();
    QTRY_COMPARE(ready.count(), 2);
    QVERIFY(installer.completedManifests.test(GameInstaller::Forge));
    QVERIFY(installer.completedManifests.test(GameInstaller::Fabric));
    QVERIFY(installer.forge.isEmpty());
  }

  void vanillaIsAtomic() {
    MemoryDownloads manager;
    GameInstaller installer(manager);
    QVERIFY(finishStartup(manager, installer));
    QSignalSpy ready(&installer, &GameInstaller::ready);
    QSignalSpy failed(&installer, &GameInstaller::manifestFetchFailed);
    manager.responses.append({vanillaManifest()});
    installer.fetchVanillaManifest();
    QCOMPARE(ready.count(), 0); // 即便后端同步完成，也异步通知。
    QTRY_COMPARE(ready.count(), 1);
    QCOMPARE(installer.release.first().id, "release-test");
    QCOMPARE(installer.snapshot.first().id, "snapshot-test");
    QCOMPARE(installer.old_beta.first().id, "old_beta-test");
    QCOMPARE(installer.old_alpha.first().id, "old_alpha-test");
    QCOMPARE(manager.requests.first().task->urls().first(),
             "https://piston-meta.mojang.com/mc/game/version_manifest_v2.json");

    auto document = QJsonDocument::fromJson(vanillaManifest());
    auto versions = document.object().value("versions").toArray();
    auto first = versions.first().toObject();
    first.insert("id", "should-not-commit");
    versions[0] = first;
    versions.append(QJsonObject{{"id", "broken"}});
    manager.responses.append({QJsonDocument(QJsonObject{{"versions", versions}}).toJson()});
    installer.fetchVanillaManifest();
    QTRY_COMPARE(failed.count(), 1);
    QCOMPARE(ready.count(), 1);
    QCOMPARE(installer.release.first().id, "release-test");
    QCOMPARE(installer.old_alpha.first().id, "old_alpha-test");
    QCOMPARE(failed.first().at(0).toString(), "vanilla");
    QVERIFY(!failed.first().at(1).toString().isEmpty());
  }

  void loaderFormats_data() {
    QTest::addColumn<int>("loaderIndex");
    QTest::addColumn<QByteArray>("body");
    QTest::addColumn<Versions>("expected");
    QTest::newRow("forge-all-games") << 0
        << QByteArray(R"({"1.7.10":["1.7.10-10.13.4.1614-1.7.10","1.7.10-10.13.4.1614-1.7.10"],"1.20.1":["1.20.1-47.1.1"],"1.21":[]})")
        << Versions{{"1.7.10", {"10.13.4.1614-1.7.10"}}, {"1.20.1", {"47.1.1"}}, {"1.21", {}}};
    QTest::newRow("neoforge-prefixes") << 1
        << maven("net.neoforged", "neoforge", {"20.2.3-beta", "21.0.1", "21.1.1", "26.1.0.1-beta",
              "26.1.2.125", "26.1.0.0-alpha.4+snapshot-1", "0.25w14craftmine.3-beta"})
        << Versions{{"1.20.1", {"47.1.5", "47.1.82"}}, {"1.20.2", {"20.2.3-beta"}}, {"1.21", {"21.0.1"}},
                    {"1.21.1", {"21.1.1"}}, {"26.1", {"26.1.0.1-beta"}}, {"26.1.2", {"26.1.2.125"}},
                    {"26.1-snapshot-1", {"26.1.0.0-alpha.4+snapshot-1"}},
                    {"25w14craftmine", {"0.25w14craftmine.3-beta"}}};
    QTest::newRow("quilt-game-includes-unmapped") << 7
        << QByteArray(R"({"game":[{"version":"1.20.1"},{"version":"26.1"}],"hashed":[{"version":"1.20.1"}],"loader":[{"version":"0.28.1"},{"version":"0.28.1"}]})")
        << Versions{{"1.20.1", {"0.28.1"}}, {"26.1", {"0.28.1"}}};
    QTest::newRow("fabric-full-database") << 2
        << QByteArray(R"({"intermediary":[{"version":"1.20.1"},{"version":"1.21.1"}],"loader":[{"version":"0.16.10"},{"version":"0.16.9"},{"version":"0.16.10"}]})")
        << Versions{{"1.20.1", {"0.16.10", "0.16.9"}}, {"1.21.1", {"0.16.10", "0.16.9"}}};
    QTest::newRow("optifine-all-games") << 3
        << QByteArray(R"([{"mcversion":"1.20.1","type":"HD_U","patch":"I6"},{"mcversion":"1.20.1","type":"HD_U_I6","patch":"pre1"},{"mcversion":"1.21.1","type":"HD_U","patch":"J1"}])")
        << Versions{{"1.20.1", {"HD_U_I6", "HD_U_I6_pre1"}}, {"1.21.1", {"HD_U_J1"}}};
    QTest::newRow("liteloader-all-games") << 4
        << QByteArray(R"({"versions":{"1.12.2":{"snapshots":{"com.mumfrey:liteloader":{"hash":{"version":"1.12.2-SNAPSHOT"},"latest":{"version":"1.12.2-SNAPSHOT"}}},"artefacts":{"com.mumfrey:liteloader":{"hash":{"version":"1.12.2"}}}},"1.10.2":{"artefacts":{"com.mumfrey:liteloader":{"hash":{"version":"1.10.2"}}}}}})")
        << Versions{{"1.12.2", {"1.12.2", "1.12.2-SNAPSHOT"}}, {"1.10.2", {"1.10.2"}}};
    QTest::newRow("rift") << 5
        << QByteArray(R"([{"tag_name":"v1.0.4-106","draft":false,"assets":[{"name":"Rift-1.0.4-106-dev.jar"},{"name":"Rift-1.0.4-106.jar"}]},{"tag_name":"v1.0.4-105","draft":true,"assets":[{"name":"Rift-1.0.4-105.jar"}]},{"tag_name":"v1.0.4-66","draft":false,"assets":[{"name":"Rift-1.0.4-66-sources.jar"}]}])")
        << Versions{{"1.13.2", {"1.0.4-106"}}};
    QTest::newRow("cleanroom") << 6
        << maven("com.cleanroommc", "cleanroom", {"0.3.16-alpha", "0.3.16-alpha"})
        << Versions{{"1.12.2", {"0.3.16-alpha"}}};
  }

  void loaderFormats() {
    QFETCH(int, loaderIndex);
    QFETCH(QByteArray, body);
    QFETCH(Versions, expected);
    MemoryDownloads manager;
    GameInstaller installer(manager);
    QVERIFY(finishStartup(manager, installer));
    const auto loader = loaders.at(loaderIndex);
    QSignalSpy ready(&installer, &GameInstaller::ready);
    QSignalSpy failed(&installer, &GameInstaller::manifestFetchFailed);
    (installer.*loader.cache) = {{"stale-game", {"old"}}, {"1.20.1", {"old"}}};
    manager.responses.append({body});
    if (loaderIndex == 1)
      manager.responses.append({maven("net.neoforged", "forge", {"1.20.1-47.1.5", "47.1.82"})});
    (installer.*loader.fetch)();
    QCOMPARE(ready.count(), 0);
    QTRY_COMPARE(ready.count(), 1);
    QCOMPARE(failed.count(), 0);
    QCOMPARE(ready.first().first().toInt(), loader.type);
    QVERIFY(installer.completedManifests.test(loader.type));
    QCOMPARE(installer.completedManifests.count(), size_t{1});
    QCOMPARE(installer.*loader.cache, expected);
    const auto requestCount = loaderIndex == 1 ? 2 : 1;
    QCOMPARE(manager.requests.size(), requestCount);
    if (loader.type == GameInstaller::Quilt)
      QCOMPARE(manager.requests.first().task->urls().first(), "https://meta.quiltmc.org/v3/versions");
    // 查询任意游戏版本只访问内存，不再下载清单。
    for (const auto &game : {"1.20.1", "1.21.1", "1.99"})
      (void)(installer.*loader.cache).value(game);
    QCOMPARE(manager.requests.size(), requestCount);
    for (const auto &request : manager.requests) {
      const auto path = request.task->directory();
      QTRY_VERIFY(!QDir(path).exists());
    }
    if (loaderIndex == 1) {
      for (const auto &request : manager.requests)
        QVERIFY(request.task->urls().first().startsWith("https://maven.neoforged.net/"));
    }
  }

  void malformedPreservesCache_data() {
    QTest::addColumn<int>("loaderIndex");
    QTest::addColumn<QByteArray>("body");
    QTest::newRow("forge-one-bad-group") << 0
        << QByteArray(R"({"1.20.1":["1.20.1-47.1.1"],"1.21":["wrong-prefix"]})");
    QTest::newRow("neoforge-unknown-prefix") << 1
        << maven("net.neoforged", "neoforge", {"21.1.1", "unknown"});
    QTest::newRow("quilt-one-bad-game") << 7
        << QByteArray(R"({"game":[{"version":"1.21.1"},{}],"loader":[{"version":"0.28.1"}]})");
    QTest::newRow("fabric-one-bad-game") << 2
        << QByteArray(R"({"intermediary":[{"version":"1.20.1"},{}],"loader":[{"version":"0.16.10"}]})");
    QTest::newRow("optifine-missing-patch") << 3
        << QByteArray(R"([{"mcversion":"1.20.1","type":"HD_U","patch":"I6"},{"mcversion":"1.21.1","type":"HD_U"}])");
    QTest::newRow("liteloader-missing-streams") << 4
        << QByteArray(R"({"versions":{"1.12.2":{}}})");
    QTest::newRow("rift-error-page") << 5 << QByteArray(R"({"message":"API rate limit exceeded"})");
    QTest::newRow("cleanroom-truncated-xml") << 6 << QByteArray("<metadata><groupId>com.cleanroommc</groupId>");
    QTest::newRow("invalid-json") << 0 << QByteArray("<html>error</html>");
  }

  void malformedPreservesCache() {
    QFETCH(int, loaderIndex);
    QFETCH(QByteArray, body);
    MemoryDownloads manager;
    GameInstaller installer(manager);
    QVERIFY(finishStartup(manager, installer));
    const auto loader = loaders.at(loaderIndex);
    QSignalSpy ready(&installer, &GameInstaller::ready);
    QSignalSpy failed(&installer, &GameInstaller::manifestFetchFailed);
    const Versions previous{{"1.20.1", {"keep"}}, {"1.21", {"also-keep"}}};
    installer.*loader.cache = previous;
    manager.responses.append({body});
    if (loaderIndex == 1)
      manager.responses.append({maven("net.neoforged", "forge", {"1.20.1-47.1.5"})});
    (installer.*loader.fetch)();
    QTRY_COMPARE(failed.count(), 1);
    QCOMPARE(ready.count(), 0);
    QCOMPARE(installer.*loader.cache, previous);
    QVERIFY(!installer.completedManifests.test(loader.type));
    QVERIFY(!failed.first().at(1).toString().isEmpty());
    QCOMPARE(manager.requests.size(), loaderIndex == 1 ? 2 : 1);
  }

  void emptyFullManifests_data() {
    QTest::addColumn<int>("loaderIndex");
    QTest::addColumn<QByteArray>("body");
    QTest::newRow("forge") << 0 << QByteArray("{}");
    QTest::newRow("neoforge") << 1 << maven("net.neoforged", "neoforge", {});
    QTest::newRow("quilt") << 7 << QByteArray(R"({"game":[],"loader":[]})");
    QTest::newRow("fabric") << 2 << QByteArray(R"({"intermediary":[],"loader":[]})");
    QTest::newRow("optifine") << 3 << QByteArray("[]");
    QTest::newRow("liteloader") << 4 << QByteArray(R"({"versions":{}})");
    QTest::newRow("rift") << 5 << QByteArray("[]");
    QTest::newRow("cleanroom") << 6 << maven("com.cleanroommc", "cleanroom", {});
  }

  void emptyFullManifests() {
    QFETCH(int, loaderIndex);
    QFETCH(QByteArray, body);
    MemoryDownloads manager;
    GameInstaller installer(manager);
    QVERIFY(finishStartup(manager, installer));
    const auto loader = loaders.at(loaderIndex);
    QSignalSpy ready(&installer, &GameInstaller::ready);
    QSignalSpy failed(&installer, &GameInstaller::manifestFetchFailed);
    (installer.*loader.cache).insert("stale", {"old"});
    manager.responses.append({body});
    if (loaderIndex == 1)
      manager.responses.append({maven("net.neoforged", "forge", {})});
    (installer.*loader.fetch)();
    QTRY_COMPARE(ready.count(), 1);
    QCOMPARE(failed.count(), 0);
    Versions expected;
    if (loaderIndex == 6)
      expected.insert("1.12.2", {});
    QCOMPARE(installer.*loader.cache, expected);
  }

  void downloadFailures_data() {
    QTest::addColumn<int>("scenario");
    QTest::newRow("failed") << 0;
    QTest::newRow("removed") << 1;
    QTest::newRow("null-task") << 2;
    QTest::newRow("missing-file") << 3;
    QTest::newRow("oversized-file") << 4;
  }

  void downloadFailures() {
    QFETCH(int, scenario);
    MemoryDownloads manager;
    GameInstaller installer(manager);
    QVERIFY(finishStartup(manager, installer));
    MemoryDownloads::Response response{"{}"};
    if (scenario == 0) response.state = DownloadTask::State::Failed;
    if (scenario == 1) response.state = DownloadTask::State::Removed;
    if (scenario == 2) response.nullTask = true;
    if (scenario == 3) response.writeFile = false;
    if (scenario == 4) response.body = QByteArray(16 * 1024 * 1024 + 1, ' ');
    manager.responses.append(response);
    const Versions previous{{"1.20.1", {"keep"}}};
    installer.forge = previous;
    QSignalSpy failed(&installer, &GameInstaller::manifestFetchFailed);
    installer.fetchForgeManifest();
    QTRY_COMPARE(failed.count(), 1);
    QCOMPARE(installer.forge, previous);
    QCOMPARE(manager.requests.size(), 1); // 没有 Qt Network 回退。
    const auto path = manager.requests.first().task->directory();
    QTRY_VERIFY(!QDir(path).exists());
  }

  void coalescingAndRetry() {
    MemoryDownloads manager;
    GameInstaller installer(manager);
    QVERIFY(finishStartup(manager, installer));
    manager.responses.append({"{}", DownloadTask::State::Failed, true});
    manager.responses.append({"{}", DownloadTask::State::Complete, true});
    QSignalSpy ready(&installer, &GameInstaller::ready);
    connect(&installer, &GameInstaller::manifestFetchFailed, &installer,
            [&] { installer.fetchForgeManifest(); });
    installer.fetchForgeManifest();
    installer.fetchForgeManifest();
    QTRY_COMPARE(manager.requests.size(), 1);
    manager.complete(0);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    installer.fetchForgeManifest();
    QTRY_COMPARE(manager.requests.size(), 2);
    manager.complete(1);
    QCOMPARE(ready.count(), 1);
  }

  void independentLoadersCompleteOutOfOrder() {
    MemoryDownloads manager;
    GameInstaller installer(manager);
    QVERIFY(finishStartup(manager, installer));
    manager.responses.append({R"({"1.20.1":["1.20.1-47.1.1"],"1.21":["1.21-51.0.1"]})", DownloadTask::State::Complete, true});
    manager.responses.append({R"([{"mcversion":"1.20.1","type":"HD_U","patch":"I6"}])", DownloadTask::State::Complete, true});
    QSignalSpy ready(&installer, &GameInstaller::ready);
    installer.fetchForgeManifest();
    installer.fetchOptiFineManifest();
    QTRY_COMPARE(manager.requests.size(), 2);
    manager.complete(1);
    QCOMPARE(ready.count(), 1);
    QCOMPARE(ready.first().first().toInt(), int(GameInstaller::OptiFine));
    QVERIFY(installer.completedManifests.test(GameInstaller::OptiFine));
    QVERIFY(!installer.completedManifests.test(GameInstaller::Forge));
    manager.complete(0);
    QCOMPARE(ready.count(), 2);
    QCOMPARE(ready.last().first().toInt(), int(GameInstaller::Forge));
    QVERIFY(installer.completedManifests.test(GameInstaller::Forge));
    QCOMPARE(installer.forge, (Versions{{"1.20.1", {"47.1.1"}}, {"1.21", {"51.0.1"}}}));
    QCOMPARE(installer.optifine.value("1.20.1"), QStringList{"HD_U_I6"});
  }

  void neoForgeCombinesBothOfficialArtifactsAtomically() {
    MemoryDownloads manager;
    GameInstaller installer(manager);
    QVERIFY(finishStartup(manager, installer));
    manager.responses.append({maven("net.neoforged", "neoforge", {"21.1.1"}), DownloadTask::State::Complete, true});
    manager.responses.append({maven("net.neoforged", "forge", {"1.20.1-47.1.5"}), DownloadTask::State::Complete, true});
    installer.neoforge = {{"stale", {"keep"}}};
    const auto previous = installer.neoforge;
    QSignalSpy ready(&installer, &GameInstaller::ready);
    QSignalSpy failed(&installer, &GameInstaller::manifestFetchFailed);
    installer.fetchNeoForgeManifest();
    installer.fetchNeoForgeManifest();
    QTRY_COMPARE(manager.requests.size(), 2);
    manager.complete(1);
    QCOMPARE(ready.count(), 0);
    QCOMPARE(installer.neoforge, previous);
    manager.complete(0);
    QCOMPARE(ready.count(), 1);
    const Versions expected{{"1.21.1", {"21.1.1"}}, {"1.20.1", {"47.1.5"}}};
    QCOMPARE(installer.neoforge, expected);
    manager.responses.append({maven("net.neoforged", "neoforge", {"21.1.2"})});
    manager.responses.append({"<metadata>"});
    installer.fetchNeoForgeManifest();
    QTRY_COMPARE(failed.count(), 1);
    QCOMPARE(ready.count(), 1);
    QCOMPARE(installer.neoforge, expected);
  }

  void neoForgeLateOldResultDoesNotOverwriteRetry() {
    MemoryDownloads manager;
    GameInstaller installer(manager);
    QVERIFY(finishStartup(manager, installer));
    manager.responses.append({"", DownloadTask::State::Failed, true});
    manager.responses.append({maven("net.neoforged", "forge", {"1.20.1-47.1.5"}), DownloadTask::State::Complete, true});
    manager.responses.append({maven("net.neoforged", "neoforge", {"21.1.2"}), DownloadTask::State::Complete, true});
    manager.responses.append({maven("net.neoforged", "forge", {"1.20.1-47.1.8"}), DownloadTask::State::Complete, true});
    connect(&installer, &GameInstaller::manifestFetchFailed, &installer, [&] { installer.fetchNeoForgeManifest(); });
    QSignalSpy ready(&installer, &GameInstaller::ready);
    installer.fetchNeoForgeManifest();
    QTRY_COMPARE(manager.requests.size(), 2);
    manager.complete(0);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    installer.fetchNeoForgeManifest();
    QTRY_COMPARE(manager.requests.size(), 4);
    manager.complete(3);
    manager.complete(1); // 已失败批次的另一个文件迟到，不能污染缓存。
    QCOMPARE(ready.count(), 0);
    manager.complete(2);
    QCOMPARE(ready.count(), 1);
    QCOMPARE(installer.neoforge, (Versions{{"1.21.1", {"21.1.2"}}, {"1.20.1", {"47.1.8"}}}));
  }

  void refreshesBackendTasks() {
    MemoryDownloads manager;
    GameInstaller installer(manager);
    QVERIFY(finishStartup(manager, installer));
    manager.responses.append({"{}", DownloadTask::State::Complete, false, true});
    QSignalSpy ready(&installer, &GameInstaller::ready);
    installer.fetchForgeManifest();
    QTRY_COMPARE(ready.count(), 1);
    QVERIFY(manager.refreshes > 0);
  }

  void installerDestructionKeepsActiveDownloadDirectory() {
    MemoryDownloads manager;
    auto *installer = new GameInstaller(manager);
    QVERIFY(finishStartup(manager, *installer));
    manager.responses.append({"{}", DownloadTask::State::Complete, true});
    installer->fetchForgeManifest();
    QTRY_COMPARE(manager.requests.size(), 1);
    const auto path = manager.requests.first().task->directory();
    delete installer;
    QVERIFY(QDir(path).exists());
    manager.complete(0);
    QTRY_VERIFY(!QDir(path).exists());
  }
};

QTEST_GUILESS_MAIN(ManifestTest)
#include "ManifestTest.moc"
