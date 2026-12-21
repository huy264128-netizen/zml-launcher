#include "File/HardLink.hpp"
#include "ModLibrary/InstanceMods.hpp"
#include "ModLibrary/ModInstaller.hpp"
#include "ModLibrary/ModMetadata.hpp"
#include "ModSource/ModrinthSource.hpp"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QEventLoop>
#include <QFile>
#include <QFutureWatcher>
#include <QNetworkReply>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTimer>
#include <archive.h>
#include <archive_entry.h>

#define CHECK(expr)                                                            \
  do {                                                                         \
    if (!(expr)) {                                                             \
      qCritical() << "Failed" << __LINE__ << #expr;                            \
      return 1;                                                                \
    }                                                                          \
  } while (false)

class Downloads final : public DownloadManager {
public:
  int count = 0;
  bool live = false;
  QHash<QString, QByteArray> fixture;
  QNetworkAccessManager network;
  DownloadTaskPtr download(QStringList urls, QString dir,
                           QString file) override {
    ++count;
    auto task = DownloadTaskPtr::create(urls, dir, file);
    const auto store = [this, task](const QByteArray &bytes) {
      QFile output(QDir(task->directory()).filePath(task->fileName()));
      if (bytes.isEmpty() || !output.open(QIODevice::WriteOnly) ||
          output.write(bytes) != bytes.size() || !output.flush()) {
        updateTask(task, DownloadTask::State::Failed, 0, 0, "failed fixture");
        return;
      }
      output.close();
      updateTask(task, DownloadTask::State::Complete, bytes.size(),
                 bytes.size());
    };
    if (live) {
      QNetworkRequest request(QUrl(urls.first()));
      request.setTransferTimeout(15000);
      auto *reply = network.get(request);
      connect(reply, &QNetworkReply::finished, this, [reply, store] {
        store(reply->error() == QNetworkReply::NoError ? reply->readAll()
                                                       : QByteArray{});
        reply->deleteLater();
      });
    } else {
      store(fixture.value(urls.first()));
    }
    return task;
  }
  void refreshTask(const DownloadTaskPtr &) override {}
};

static ModInfo project(const QString &id, const QStringList &deps = {}) {
  ModInfo info;
  info.project = {{"test", id, {}}, id, {}, {}, {}};
  ModRelease release;
  release.releaseId = "v1";
  release.minecraftVersions = {"1.21.1"};
  release.loaders = {"fabric"};
  release.dependencies.emplace();
  for (const auto &dep : deps)
    release.dependencies->append(
        {ModDependency::Kind::Required, ModRef{"test", dep, {}}, {}});
  const auto bytes = id.toUtf8();
  const auto hash =
      QCryptographicHash::hash(bytes, QCryptographicHash::Sha512).toHex();
  release.files.append({id + ".jar",
                        bytes.size(),
                        {{"sha512", hash}},
                        {QUrl("https://example.org/" + id)},
                        true});
  info.releases.append(release);
  return info;
}

template <class T> static T await(QFuture<T> future) {
  QEventLoop loop;
  QFutureWatcher<T> watcher;
  QObject::connect(&watcher, &QFutureWatcher<T>::finished, &loop,
                   &QEventLoop::quit);
  watcher.setFuture(future);
  if (!watcher.isFinished())
    loop.exec();
  return watcher.result();
}

static QByteArray makeZipBytes(const QList<QPair<QString, QByteArray>> &files) {
  QTemporaryDir temp;
  if (!temp.isValid())
    return {};
  const QString path = temp.filePath("fixture.jar");
  archive *out = archive_write_new();
  archive_write_set_format_zip(out);
  archive_write_open_filename(out, QFile::encodeName(path).constData());
  for (const auto &[name, content] : files) {
    archive_entry *entry = archive_entry_new();
    archive_entry_set_pathname(entry, name.toUtf8().constData());
    archive_entry_set_size(entry, content.size());
    archive_entry_set_filetype(entry, AE_IFREG);
    archive_entry_set_perm(entry, 0644);
    archive_write_header(out, entry);
    archive_write_data(out, content.constData(), content.size());
    archive_entry_free(entry);
  }
  archive_write_close(out);
  archive_write_free(out);
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly))
    return {};
  return f.readAll();
}

static bool writeBytes(const QString &path, const QByteArray &bytes) {
  QDir().mkpath(QFileInfo(path).absolutePath());
  QFile f(path);
  return f.open(QIODevice::WriteOnly) && f.write(bytes) == bytes.size();
}

static ModRelease makeJarRelease(const QString &releaseId,
                                 const QString &version,
                                 const QString &fileName,
                                 const QStringList &mcVersions,
                                 const QStringList &loaders,
                                 const QByteArray &jarBytes,
                                 const QList<ModDependency> &deps = {}) {
  ModRelease release;
  release.releaseId = releaseId;
  release.version = version;
  release.minecraftVersions = mcVersions;
  release.loaders = loaders;
  release.dependencies = deps;
  const auto hash =
      QCryptographicHash::hash(jarBytes, QCryptographicHash::Sha512).toHex();
  release.files.append({fileName,
                        jarBytes.size(),
                        {{"sha512", hash}},
                        {QUrl("https://example.org/" + fileName)},
                        true});
  return release;
}

static int runModIdAndReplacementTests() {
  QTemporaryDir workspace;
  CHECK(workspace.isValid());
  const QDir root(workspace.path());

  // 1. 测试 ModMetadata 各种加载器清单解析
  const QByteArray fabricJar = makeZipBytes(
      {{"fabric.mod.json",
        R"({"schemaVersion":1,"id":"Sodium","version":"0.5.11","name":"Sodium","provides":["sodium-api"]})"}});
  const QByteArray neoforgeJar = makeZipBytes(
      {{"META-INF/neoforge.mods.toml",
        "modLoader=\"javafml\"\n"
        "[[mods]]\n"
        "modId=\"ExampleNeo\"\n"
        "version=\"${file.jarVersion}\"\n"
        "displayName=\"Example Neo\"\n"
        "description='''\n"
        "[[mods]]\n"
        "modId=\"fake_inside_description\"\n"
        "'''\n"
        "[[dependencies.exampleneo]]\n"
        "modId=\"minecraft\"\n"
        "[[dependencies.exampleneo]]\n"
        "modId=\"should_not_be_collected\"\n"},
       {"META-INF/MANIFEST.MF", "Implementation-Version: 3.4.5\r\n"}});
  const QByteArray legacyJar = makeZipBytes(
      {{"mcmod.info", R"([{"modid":"LegacyMod","name":"Legacy","version":"1.2"}])"}});

  const QString p1 = root.filePath("tmp/f.jar");
  const QString p2 = root.filePath("tmp/n.jar");
  const QString p3 = root.filePath("tmp/l.jar");
  CHECK(writeBytes(p1, fabricJar));
  CHECK(writeBytes(p2, neoforgeJar));
  CHECK(writeBytes(p3, legacyJar));

  const auto m1 = readModMetadata(p1);
  CHECK(m1 && m1->loader == "fabric" && m1->version == "0.5.11" &&
        m1->modIds == QStringList({"sodium", "sodium-api"}));
  const auto m2 = readModMetadata(p2);
  CHECK(m2 && m2->loader == "neoforge" && m2->version == "3.4.5" &&
        m2->modIds == QStringList({"exampleneo"}));
  const auto m3 = readModMetadata(p3);
  CHECK(m3 && m3->loader == "legacy_forge" && m3->version == "1.2" &&
        m3->modIds == QStringList({"legacymod"}));

  // 2. 构造拓扑解算 + 安装 + 升级 + 删除列表场景
  const QDir instDir(root.filePath("instances/inst1"));
  const QDir modsDir(instDir.filePath("mods"));
  CHECK(root.mkpath("instances/inst1/mods"));

  const QByteArray depOldIncompat = makeZipBytes(
      {{"fabric.mod.json", R"({"id":"dep_lib","version":"0.5.0","name":"DepLib"})"}});
  const QByteArray depCompat = makeZipBytes(
      {{"fabric.mod.json", R"({"id":"dep_lib","version":"1.0.0","name":"DepLib"})"}});
  const QByteArray extraCustom = makeZipBytes(
      {{"fabric.mod.json", R"({"id":"extra_lib","version":"2.0.0","name":"ExtraCustom"})"}});
  const QByteArray extraRemote = makeZipBytes(
      {{"fabric.mod.json", R"({"id":"extra_lib","version":"2.1.0","name":"ExtraRemote"})"}});
  const QByteArray mainV1 = makeZipBytes(
      {{"fabric.mod.json", R"({"id":"main_mod","version":"1.0.0","name":"MainMod"})"}});
  const QByteArray mainV2 = makeZipBytes(
      {{"fabric.mod.json", R"({"id":"main_mod","version":"2.0.0","name":"MainMod"})"}});

  // 先在实例 mods/ 放入：不兼容旧版 dep_lib (0.5.0) 和 手动放入的 extra_lib (2.0.0)
  CHECK(writeBytes(modsDir.filePath("dep-0.5.0.jar"), depOldIncompat));
  CHECK(writeBytes(modsDir.filePath("custom-extra.jar"), extraCustom));

  ModHashIndex hashIndex;
  hashIndex.initialize(root, {instDir.absolutePath()});
  InstanceModIndex instMods;
  instMods.initialize(instDir);
  CHECK(instMods.modIds().contains("dep_lib"));
  CHECK(instMods.modIds().contains("extra_lib"));
  CHECK(QFileInfo::exists(instDir.filePath("zml/mods.json")));

  ModInfo depInfo;
  depInfo.project = {{"test", "dep", {}}, "DepLib", {}, {}, {}};
  depInfo.releases = {
      makeJarRelease("dep-r05", "0.5.0", "dep-0.5.0.jar", {"1.20.1"},
                     {"fabric"}, depOldIncompat),
      makeJarRelease("dep-r10", "1.0.0", "dep-1.0.0.jar", {"1.21.1"},
                     {"fabric"}, depCompat)};

  ModInfo extraInfo;
  extraInfo.project = {{"test", "extra", {}}, "ExtraLib", {}, {}, {}};
  extraInfo.releases = {
      makeJarRelease("extra-r21", "2.1.0", "extra-2.1.0.jar", {"1.21.1"},
                     {"fabric"}, extraRemote)};

  ModInfo mainInfo;
  mainInfo.project = {{"test", "main", {}}, "MainMod", {}, {}, {}};
  const QList<ModDependency> mainDeps{
      {ModDependency::Kind::Required, ModRef{"test", "dep", {}}, {}},
      {ModDependency::Kind::Required, ModRef{"test", "extra", {}}, {}}};
  mainInfo.releases = {
      makeJarRelease("main-r1", "1.0.0", "main-1.0.0.jar", {"1.21.1"},
                     {"fabric"}, mainV1, mainDeps),
      makeJarRelease("main-r2", "2.0.0", "main-2.0.0.jar", {"1.21.1"},
                     {"fabric"}, mainV2, mainDeps)};

  const QHash<QString, ModInfo> catalog{
      {"dep", depInfo}, {"extra", extraInfo}, {"main", mainInfo}};
  auto lookup = [&](ModInfoQuery query) -> std::expected<ModInfo, ModSourceError> {
    return catalog.value(query.ref.projectId);
  };

  Downloads downloads;
  downloads.fixture.insert("https://example.org/dep-1.0.0.jar", depCompat);
  downloads.fixture.insert("https://example.org/extra-2.1.0.jar", extraRemote);
  downloads.fixture.insert("https://example.org/main-1.0.0.jar", mainV1);
  downloads.fixture.insert("https://example.org/main-2.0.0.jar", mainV2);

  ModLibrary library(root, hashIndex);
  auto runInstall = [&](const ModInstallPlan &plan) {
    QEventLoop loop;
    ModInstallOutcome out;
    bool done = false;
    installMods(
        downloads, library, modsDir, plan.files, plan.removals, instMods,
        [](DownloadTaskPtr) {},
        [&](ModInstallOutcome res) {
          out = std::move(res);
          done = true;
          loop.quit();
        });
    QTimer::singleShot(15000, &loop, &QEventLoop::quit);
    if (!done)
      loop.exec();
    return out;
  };

  // 场景 A & B & E：安装 main 1.0.0
  // - dep_lib 已有 0.5.0 但不兼容 1.21.1 -> 升级到 1.0.0，标注已有版本 0.5.0，加入删除列表
  // - extra_lib 本地是手动自定义 JAR（无 projectId 且无缓存）-> 下载后落地前检测到已有 modId extra_lib，跳过不覆盖
  auto plan1 = resolveMods({"test", "main", "main-r1"}, {"1.21.1", "fabric"},
                           modsDir, hashIndex, {}, lookup, instMods);
  CHECK(plan1.unresolved.isEmpty());
  CHECK(plan1.removals.size() == 1 &&
        plan1.removals.first().fileName == "dep-0.5.0.jar");
  bool sawDepUpgrade = false;
  for (const auto &f : plan1.files) {
    if (f.ref.projectId == "dep") {
      sawDepUpgrade = (f.existingVersion == "0.5.0");
    }
  }
  CHECK(sawDepUpgrade);

  auto out1 = runInstall(plan1);
  CHECK(out1.error.isEmpty());
  CHECK(out1.installedCount == 2); // dep-1.0.0 和 main-1.0.0
  CHECK(out1.skippedCount == 1);   // extra-2.1.0 因已有 extra_lib 被落地前跳过
  CHECK(out1.removedCount == 1);   // dep-0.5.0.jar 被移除
  CHECK(!QFileInfo::exists(modsDir.filePath("dep-0.5.0.jar")));
  CHECK(QFileInfo::exists(modsDir.filePath("dep-1.0.0.jar")));
  CHECK(QFileInfo::exists(modsDir.filePath("main-1.0.0.jar")));
  CHECK(QFileInfo::exists(modsDir.filePath("custom-extra.jar")));
  CHECK(!QFileInfo::exists(modsDir.filePath("extra-2.1.0.jar")));
  CHECK(instMods.modIds().contains("main_mod"));

  // 场景 C：再次安装 main 1.0.0（主模组版本相同 + 前置 dep_lib 1.0.0 已可用）
  hashIndex.rebuild();
  auto plan2 = resolveMods({"test", "main", "main-r1"}, {"1.21.1", "fabric"},
                           modsDir, hashIndex, {}, lookup, instMods);
  CHECK(plan2.unresolved.isEmpty());
  CHECK(plan2.removals.isEmpty());
  // main 和 dep 都在解算阶段被剔除跳过
  bool skippedMain = false;
  bool skippedDep = false;
  for (const auto &s : plan2.skipped) {
    if (s.ref.projectId == "main" && s.existingVersion == "1.0.0")
      skippedMain = true;
    if (s.ref.projectId == "dep" && s.existingVersion == "1.0.0")
      skippedDep = true;
  }
  CHECK(skippedMain && skippedDep);

  // 场景 D：升级主模组到 main 2.0.0 -> 主模组版本不同加入下载并维护删除列表，dep_lib 1.0.0 可用则跳过
  auto plan3 = resolveMods({"test", "main", "main-r2"}, {"1.21.1", "fabric"},
                           modsDir, hashIndex, {}, lookup, instMods);
  CHECK(plan3.unresolved.isEmpty());
  CHECK(plan3.removals.size() == 1 &&
        plan3.removals.first().fileName == "main-1.0.0.jar");
  bool plannedMainUpgrade = false;
  for (const auto &f : plan3.files) {
    if (f.ref.projectId == "main" && f.isRoot && f.existingVersion == "1.0.0")
      plannedMainUpgrade = true;
  }
  CHECK(plannedMainUpgrade);

  auto out3 = runInstall(plan3);
  CHECK(out3.error.isEmpty());
  CHECK(out3.installedCount == 1); // main-2.0.0.jar
  CHECK(out3.removedCount == 1);   // main-1.0.0.jar 被卸载
  CHECK(!QFileInfo::exists(modsDir.filePath("main-1.0.0.jar")));
  CHECK(QFileInfo::exists(modsDir.filePath("main-2.0.0.jar")));
  const auto mainRecs = instMods.findByModId("main_mod");
  CHECK(mainRecs.size() == 1 && mainRecs.first().version == "2.0.0" &&
        mainRecs.first().fileName == "main-2.0.0.jar");
  return 0;
}

static int runModrinthMirrorTests() {
  // 1. 内置镜像与合法性校验
  const auto builtins = ModrinthSource::builtinMirrors();
  CHECK(builtins.size() >= 2);
  const auto official = ModrinthSource::findMirror("official");
  const auto mcim = ModrinthSource::findMirror("mcim");
  CHECK(official && mcim);
  CHECK(official->apiBase == QUrl("https://api.modrinth.com/v2/"));
  CHECK(mcim->apiBase == QUrl("https://mod.mcimirror.top/modrinth/v2/"));
  CHECK(mcim->cdnBase == QUrl("https://mod.mcimirror.top/"));
  CHECK(!ModrinthSource::findMirror("nonexistent").has_value());
  CHECK(!ModrinthSource::isValidMirror(
      {"bad", "bad", QUrl("http://example.com/v2/"), {}, true}));
  CHECK(!ModrinthSource::isValidMirror(
      {"bad2", "bad2", QUrl("https://api.modrinth.com/v2/"),
       QUrl("http://example.com/"), true}));

  // 2. 全局默认镜像继承
  CHECK(ModrinthSource::setDefaultMirrorById("mcim"));
  {
    ModrinthSource inherited;
    CHECK(inherited.mirror().id == "mcim");
  }
  CHECK(ModrinthSource::setDefaultMirrorById("official"));

  // 3. 本地模拟镜像服务器：验证 API 前缀拼接、icon/file CDN 重写与回退地址
  QTcpServer server;
  CHECK(server.listen(QHostAddress::LocalHost, 0));
  QStringList seenPaths;
  QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
    while (auto *socket = server.nextPendingConnection()) {
      QObject::connect(socket, &QTcpSocket::readyRead, socket,
                       [socket, &seenPaths] {
                         const QByteArray req = socket->readAll();
                         const QString target = QString::fromLatin1(
                             req.split('\n').first().split(' ').value(1));
                         const QString path = target.section('?', 0, 0);
                         seenPaths.append(path);
                         QByteArray body;
                         if (path == "/modrinth/v2/search") {
                           body = R"({"hits":[{"project_id":"AANobbMI","title":"Sodium","description":"Fast renderer","icon_url":"https://cdn.modrinth.com/data/AANobbMI/icon.png"}],"total_hits":1})";
                         } else if (path == "/modrinth/v2/project/AANobbMI") {
                           body = R"({"id":"AANobbMI","title":"Sodium","description":"Fast renderer","body":"Body","icon_url":"https://cdn.modrinth.com/data/AANobbMI/icon.png"})";
                         } else if (path ==
                                    "/modrinth/v2/project/AANobbMI/version") {
                           body = R"([{"id":"v1234","project_id":"AANobbMI","version_number":"0.5.11","game_versions":["1.21.1"],"loaders":["fabric"],"version_type":"release","date_published":"2026-01-01T00:00:00.000Z","files":[{"filename":"sodium.jar","size":123,"primary":true,"url":"https://cdn.modrinth.com/data/AANobbMI/versions/v1234/sodium.jar","hashes":{"sha512":"abcd"}}],"dependencies":[]}])";
                         }
                         const QByteArray resp =
                             "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: " +
                             QByteArray::number(body.size()) + "\r\n\r\n" +
                             body;
                         socket->write(resp);
                         socket->flush();
                         QObject::connect(socket, &QTcpSocket::disconnected,
                                          socket, &QObject::deleteLater);
                         socket->disconnectFromHost();
                       });
    }
  });

  const QString base =
      QStringLiteral("http://127.0.0.1:%1/modrinth/v2").arg(server.serverPort());
  ModrinthMirror custom{"custom", "Custom Mirror", QUrl(base),
                        QUrl("https://mod.mcimirror.top"), true};
  ModrinthSource src(custom);
  CHECK(src.mirror().apiBase.toString().endsWith('/'));
  CHECK(src.mirror().cdnBase.toString().endsWith('/'));

  auto page = await(src.search({"sodium", {"1.21.1", "fabric"}, {}}));
  CHECK(page && page->projects.size() == 1);
  CHECK(page->projects.first().iconUrl ==
        QUrl("https://mod.mcimirror.top/data/AANobbMI/icon.png"));

  auto info = await(src.getModInfo(
      {{"modrinth", "AANobbMI", {}}, {"1.21.1", "fabric"}, {}}));
  CHECK(info && info->releases.size() == 1);
  const auto &urls = info->releases.first().files.first().urls;
  CHECK(urls.size() == 2);
  CHECK(urls.at(0) ==
        QUrl("https://mod.mcimirror.top/data/AANobbMI/versions/v1234/sodium.jar"));
  CHECK(urls.at(1) ==
        QUrl("https://cdn.modrinth.com/data/AANobbMI/versions/v1234/sodium.jar"));

  // 关闭 fallbackToOfficial 后只保留镜像地址，并清空缓存重新拉取
  custom.fallbackToOfficial = false;
  CHECK(src.setMirror(custom));
  auto infoNoFallback = await(src.getModInfo(
      {{"modrinth", "AANobbMI", {}}, {"1.21.1", "fabric"}, {}}));
  CHECK(infoNoFallback && infoNoFallback->releases.size() == 1);
  const auto &urls2 = infoNoFallback->releases.first().files.first().urls;
  CHECK(urls2.size() == 1);
  CHECK(urls2.at(0) ==
        QUrl("https://mod.mcimirror.top/data/AANobbMI/versions/v1234/sodium.jar"));

  CHECK(seenPaths.contains("/modrinth/v2/search"));
  CHECK(seenPaths.contains("/modrinth/v2/project/AANobbMI"));
  CHECK(seenPaths.contains("/modrinth/v2/project/AANobbMI/version"));
  return 0;
}

int main(int argc, char **argv) {
  QCoreApplication app(argc, argv);
  QTemporaryDir workspace;
  CHECK(workspace.isValid());
  const QDir root(workspace.path());
  CHECK(root.mkpath("instances/test"));
  CHECK(root.mkpath("instances/other"));
  const QDir target(root.filePath("instances/test/mods"));
  const QDir second(root.filePath("instances/other/mods"));
  ModHashIndex index;
  index.initialize(root, {root.filePath("instances/test"),
                          root.filePath("instances/other")});
  ModLibrary library(root, index);
  Downloads downloads;

  const auto install = [&](const QDir &destination,
                           const QList<PlannedMod> &files) {
    QEventLoop loop;
    QString outcome = "timeout";
    qsizetype count = -1;
    installMods(
        downloads, library, destination, files, [](DownloadTaskPtr) {},
        [&](qsizetype done, const QString &error) {
          outcome = error;
          count = done;
          loop.quit();
        });
    QTimer::singleShot(30000, &loop, &QEventLoop::quit);
    if (count < 0)
      loop.exec();
    if (!outcome.isEmpty())
      qCritical() << outcome;
    return outcome.isEmpty() && count == files.size();
  };

  if (app.arguments().contains("--live")) {
    downloads.live = true;
    ModrinthSource source;
    const auto resolver = [&](ModInfoQuery query) {
      return await(source.getModInfo(std::move(query)));
    };
    auto names = await(source.projectNames({"AANobbMI"}));
    CHECK(names && names->value("AANobbMI") == "Sodium");
    auto plan = resolveMods({"modrinth", "YL57xq9U", "bAo1Qhte"},
                            {"1.21.1", "fabric"}, target, index, {}, resolver);
    if (!plan.unresolved.isEmpty())
      qCritical() << plan.unresolved;
    CHECK(plan.unresolved.isEmpty() && plan.files.size() >= 2);
    CHECK(install(target, plan.files));
    const auto count = downloads.count;
    CHECK(count >= 2);
    CHECK(install(second, plan.files));
    CHECK(downloads.count == count);
    for (const auto &file : plan.files) {
      qInfo() << file.title << file.file.fileName;
      const auto a =
          QFileInfo(target.filePath(file.file.fileName)).filesystemFilePath();
      const auto b =
          QFileInfo(second.filePath(file.file.fileName)).filesystemFilePath();
      CHECK(isSameFile(a, b) == true);
    }
    return 0;
  }

  QHash<QString, ModInfo> projects{{"a", project("a", {"b", "c"})},
                                   {"b", project("b", {"d"})},
                                   {"c", project("c", {"d"})},
                                   {"d", project("d", {"a"})}};
  QHash<QString, int> queries;
  auto resolver =
      [&](ModInfoQuery query) -> std::expected<ModInfo, ModSourceError> {
    ++queries[query.ref.projectId];
    return projects.value(query.ref.projectId);
  };
  for (const auto &id : projects.keys())
    downloads.fixture.insert("https://example.org/" + id, id.toUtf8());

  projects["c"].releases.first().dependencies->first().target->releaseId = "v2";
  auto conflict = resolveMods({"test", "a", "v1"}, {"1.21.1", "fabric"}, target,
                              index, {}, resolver);
  CHECK(!conflict.unresolved.isEmpty());
  projects["c"].releases.first().dependencies->first().target->releaseId = "v1";
  queries.clear();
  auto plan = resolveMods({"test", "a", "v1"}, {"1.21.1", "fabric"}, target,
                          index, {}, resolver);
  CHECK(plan.unresolved.isEmpty() && plan.files.size() == 4);
  CHECK(queries.value("a") == 1 && queries.value("d") == 1);
  CHECK(install(target, plan.files));
  CHECK(downloads.count == 4);
  for (auto &file : plan.files)
    file.ref.sourceId = "another-source";
  CHECK(install(second, plan.files));
  CHECK(downloads.count == 4);
  for (const auto &file : plan.files) {
    const auto a =
        QFileInfo(target.filePath(file.file.fileName)).filesystemFilePath();
    const auto b =
        QFileInfo(second.filePath(file.file.fileName)).filesystemFilePath();
    CHECK(isSameFile(a, b) == true);
  }
  if (int rc = runModIdAndReplacementTests(); rc != 0)
    return rc;
  return runModrinthMirrorTests();
}
