#pragma once
#include "VersionFixture.hpp"

namespace version_test {
inline void bound(Scenario &app) {
  QVERIFY(seed(app));
  const auto other = read(otherPath(app));
  const auto independent = config(app.game);
  const QDir game(app.root.dotMinecraftDirectory.filePath("versions/base"));
  const auto configPath = game.filePath("zml/config.json");
  // 初次扫描会自动补齐默认文件。将测试夹具中的默认目录移开，模拟缺少设置。
  if (QFileInfo::exists(game.filePath("zml")))
    QVERIFY(
        QDir().rename(game.filePath("zml"), game.filePath("fixture-defaults")));
  QVERIFY(!QFileInfo::exists(configPath));
  const auto initial = tools(app, "base");
  const auto local =
      initial["version_options"].invoke({{"action", "installed"}});
  for (const auto &entry : local["entries"].toArray())
    QVERIFY(!entry.toObject().contains("versionRef"));
  const auto choice =
      row(initial["version_options"].invoke({}), "major", 17).value("javaRef");
  const auto plan = initial["manage_runtime"].preview(
      {{"action", "select_java"}, {"javaRef", choice}});
  QVERIFY(plan);
  QVERIFY(!QFileInfo::exists(configPath));
  QCOMPARE(applyPlan(*plan)["status"].toString(), "applied");
  QCOMPARE(config(game)["selectedJvm"].toString(), app.java);

  const auto jar = game.filePath("base.jar");
  const auto json = game.filePath("base.json");
  const auto original = read(jar);
  auto metadata = QJsonDocument::fromJson(read(json)).object();
  auto client = descriptor(original);
  client["url"] = clientUrl;
  metadata["downloads"] = QJsonObject{{"client", client}};
  // 非托管目录仍可在用户确认后补装缺失的客户端，但不替换已有 JAR。
  QVERIFY(write(json, QJsonDocument(metadata).toJson()) &&
          QFile::rename(jar, jar + ".fixture-backup"));
  app.downloads.payloads[clientUrl] = original;
  rescan(app);
  const QJsonObject args{{"action", "repair"}};
  // child 引用了另一个独立的非托管目录，不允许从 child 改写 base。
  QVERIFY(!tools(app, "child")["manage_version"].preview(args));
  const auto repair = tools(app, "base")["manage_version"].preview(args);
  QVERIFY(repair);
  QCOMPARE(applyPlan(*repair)["status"].toString(), "applied");
  QCOMPARE(read(jar), original);
  const auto marker = game.filePath("zml/version.json");
  QVERIFY(
      !QJsonDocument::fromJson(read(marker)).object()["managed"].toBool(true));
  auto edit = tools(app, "base")["manage_runtime"].preview(
      {{"action", "jvm"}, {"maximumMiB", 2048}});
  QVERIFY(edit && write(marker, R"({"managed":true})"));
  QCOMPARE(applyPlan(*edit)["status"].toString(), "failed");
  QVERIFY(!QFileInfo::exists(game.filePath("zml/jvmArgs.json")));
  QCOMPARE(config(app.game), independent);
  QCOMPARE(read(otherPath(app)), other);
}

inline void customClient(Scenario &app) {
  QVERIFY(seed(app));
  const auto root = app.root.dotMinecraftDirectory;
  const QDir game(root.filePath("versions/base"));
  const auto jar = game.filePath("base.jar");
  const auto json = game.filePath("base.json");
  const auto marker = game.filePath("zml/version.json");
  const auto managed = read(jarPath(app));
  const auto before = config(app.game);
  const QByteArray custom("customized fixture client, never execute");
  const QByteArray dep("fixture dependency, never execute");
  const auto relative = QStringLiteral("test/custom/1/custom-1.jar");
  const auto library = root.filePath("libraries/" + relative);
  const auto depUrl = "https://libraries.minecraft.net/" + relative;
  auto metadata = QJsonDocument::fromJson(read(json)).object();
  metadata["id"] = "1.20.4";
  auto client = descriptor(managed);
  client["url"] = clientUrl;
  metadata["downloads"] = QJsonObject{{"client", client}};
  auto artifact = descriptor(dep, relative);
  artifact["url"] = depUrl;
  metadata["libraries"] = QJsonArray{
      QJsonObject{{"name", "test:custom:1"},
                  {"downloads", QJsonObject{{"artifact", artifact}}}}};
  const auto source = QJsonDocument(metadata).toJson();
  QVERIFY(write(jar, custom) && write(json, source));
  QVERIFY(write(
      marker,
      R"({"managed":false,"minecraftVersion":"1.20.4","notes":"local"})"));
  const auto jarIdentity =
      regularFileIdentity(QFileInfo(jar).filesystemFilePath());
  QVERIFY(jarIdentity);
  app.downloads.payloads[depUrl] = dep;
  app.downloads.payloads[clientUrl] = managed;
  rescan(app);
  const auto originalMarker = read(marker);
  const QJsonObject args{{"action", "repair"}};
  const auto t = tools(app, "base");
  const auto local = t["version_options"].invoke({{"action", "installed"}});
  const auto same = row(local, "minecraft", "1.20.4");
  QVERIFY(!same.isEmpty() && !same["current"].toBool(true));
  QVERIFY(!same.contains("versionRef") && !local["canSwitch"].toBool(true));
  QVERIFY(!t["manage_version"].preview(
      {{"action", "switch"}, {"versionRef", "v00000000000000000000"}}));
  const auto check = t["version_options"].invoke(args);
  QCOMPARE(check["missingOrInvalid"].toInt(), 2);
  QCOMPARE(check["repairCandidates"].toInt(), 1);
  QVERIFY(check["localClientMismatch"].toBool() && check["canRepair"].toBool());
  const auto preview = t["manage_version"].preview(args);
  QVERIFY(preview && preview->details.contains("JAR") &&
          preview->details.contains("保留"));
  QVERIFY(app.downloads.attempts.isEmpty() && !QFileInfo::exists(library));
  QCOMPARE(read(jar), custom);
  const auto result = applyPlan(*preview);
  QCOMPARE(result["status"].toString(), "applied");
  QVERIFY(result["dependenciesVerified"].toBool() &&
          !result["verified"].toBool(true));
  QCOMPARE(result["missingOrInvalid"].toInt(), 1);
  QCOMPARE(app.downloads.attempts, QStringList{depUrl});
  QCOMPARE(read(library), dep);
  QCOMPARE(read(json), source);
  QCOMPARE(read(jar), custom);
  QCOMPARE(read(jarPath(app)), managed);
  QCOMPARE(config(app.game), before);
  QCOMPARE(read(marker), originalMarker);
  const auto after = QJsonDocument::fromJson(read(marker)).object();
  QVERIFY(!after["managed"].toBool(true));
  QCOMPARE(after["notes"].toString(), "local");
  const auto current = regularFileIdentity(QFileInfo(jar).filesystemFilePath());
  QVERIFY(current && *current == *jarIdentity);
  rescan(app);
  const auto again = tools(app, "base");
  const auto next = again["version_options"].invoke(args);
  QVERIFY(next["localClientMismatch"].toBool() &&
          !next["canRepair"].toBool(true));
  QVERIFY(!again["manage_version"].preview(args));
  QCOMPARE(read(jar), custom);
}

inline void clientRace(Scenario &app) {
  QVERIFY(seed(app));
  const auto root = app.root.dotMinecraftDirectory;
  const QDir game(root.filePath("versions/base"));
  const auto jar = game.filePath("base.jar");
  const auto json = game.filePath("base.json");
  const auto marker = game.filePath("zml/version.json");
  const auto original = read(jar);
  const QByteArray custom("user-installed fixture while downloading");
  auto metadata = QJsonDocument::fromJson(read(json)).object();
  auto client = descriptor(original);
  client["url"] = clientUrl;
  metadata["downloads"] = QJsonObject{{"client", client}};
  QVERIFY(write(json, QJsonDocument(metadata).toJson()) &&
          QFile::rename(jar, jar + ".fixture-backup"));
  app.downloads.payloads[clientUrl] = original;
  rescan(app);
  const auto before = config(app.game);
  const QJsonObject args{{"action", "repair"}};
  const auto repair = tools(app, "base")["manage_version"].preview(args);
  QVERIFY(repair && app.downloads.attempts.isEmpty());
  // 任务登记发生在缓存核对之后、合成响应到达之前。托管标记变化不能扩大本次批准。
  {
    QObject observer;
    bool arrived = false;
    QObject::connect(&app.downloads, &DownloadManager::taskAdded, &observer,
                     [&](const DownloadTaskPtr &) {
                       arrived = write(jar, custom) &&
                                 write(marker, R"({"managed":true})");
                     });
    QCOMPARE(applyPlan(*repair)["status"].toString(), "failed");
    QVERIFY(arrived);
    QCOMPARE(read(jar), custom);
  }
  // 反过来，原先获准修复的托管客户端在下载期间变为非托管，也应停止替换。
  QVERIFY(damage(app));
  const auto path = jarPath(app);
  const auto owned = QFileInfo(path).dir().filePath("zml/version.json");
  const auto next = tools(app)["manage_version"].preview(args);
  QVERIFY(next);
  QObject observer;
  bool changed = false;
  QObject::connect(&app.downloads, &DownloadManager::taskAdded, &observer,
                   [&](const DownloadTaskPtr &) {
                     changed = write(path, custom) &&
                               write(owned, R"({"managed":false})");
                   });
  QCOMPARE(applyPlan(*next)["status"].toString(), "failed");
  QVERIFY(changed);
  QCOMPARE(read(path), custom);
  QCOMPARE(read(owned), QByteArray(R"({"managed":false})"));
  QCOMPARE(config(app.game), before);
  QCOMPARE(app.downloads.attempts.size(), 2);
}

inline void interrupt(Scenario &app) {
  QVERIFY(seed(app) && damage(app));
  app.downloads.payloads.clear(); // 没有预置内容的任务一直处于 Active。
  const auto original = config(app.game);
  const auto other = read(otherPath(app));
  const auto t = tools(app);
  int calls = 0;
  const auto done = [&](const QJsonObject &) { ++calls; };
  QObject owner;
  std::stop_source browsing;
  t["version_catalog"].invokeAsync(&owner, findFabric, browsing.get_token(),
                                   done);
  QTRY_COMPARE(app.downloads.summary().active, 2);
  browsing.request_stop();
  QTRY_COMPARE(app.downloads.summary().cancelled, 2);
  QCOMPARE(calls, 0);
  int cancelled = 2;
  for (bool java : {false, true}) {
    const auto action = java ? "install_java" : "repair";
    const auto plan = t[java ? "manage_runtime" : "manage_version"].preview(
        {{"action", action}});
    QVERIFY(plan);
    std::stop_source stop;
    plan->apply(&owner, stop.get_token(), done);
    QTRY_COMPARE(app.downloads.summary().active, 1);
    QCOMPARE(query(t["version_status"])["status"].toString(), "running");
    QVERIFY(!InstanceModLock::acquire(app.game));
    stop.request_stop();
    ++cancelled;
    QTRY_COMPARE(app.downloads.summary().cancelled, cancelled);
    QTRY_COMPARE(query(t["version_status"])["status"].toString(),
                 "interrupted");
    const auto status = query(t["version_status"]);
    QCOMPARE(status["action"].toString(), action);
    QVERIFY(!status["completed"].toBool() &&
            redacted(QJsonDocument(status).toJson()));
    QVERIFY(InstanceModLock::acquire(app.game));
    QCOMPARE(calls, 0);
  }
  QCOMPARE(read(jarPath(app)), "invalid");
  QCOMPARE(config(app.game), original);
  QCOMPARE(read(otherPath(app)), other);
  QVERIFY(!QFileInfo::exists(app.context.javaConfig));
}

inline void drift(Scenario &app) {
  QVERIFY(seed(app));
  const auto initial = config(app.game);
  const auto other = read(otherPath(app));
  const auto javaList = app.context.javaConfig;
  const auto target = zml::java::targetFor(app.context, 21);
  QVERIFY(target);
  const auto package =
      JavaFixture::archiveBytes(*target, JavaFixture::files(*target));
  const auto entry = JavaFixture::entry(*target, package);
  app.downloads.payloads[target->manifestUrl()] = JavaFixture::manifest(entry);
  app.downloads.payloads[JavaFixture::url(entry)] = package;
  const QJsonObject install{{"action", "install_java"}, {"major", 21}};
  auto plan = tools(app)["manage_runtime"].preview(install);
  QVERIFY(plan && write(javaList, "[]"));
  QCOMPARE(applyPlan(*plan)["status"].toString(), "failed");
  QVERIFY(app.downloads.attempts.isEmpty());
  // 安装已获批，但另一窗口在传输期间更新了 Java 列表。不得把旧列表覆盖上去。
  plan = tools(app)["manage_runtime"].preview(install);
  QVERIFY(plan);
  const auto edited = QByteArrayLiteral("[ ]\n");
  const auto connection = QObject::connect(
      &app.downloads, &DownloadManager::taskAdded, &app.downloads,
      [&] { QVERIFY(write(javaList, edited)); });
  const auto result = applyPlan(*plan);
  QObject::disconnect(connection);
  QCOMPARE(result["status"].toString(), "failed");
  QVERIFY(result["cacheMayRemain"].toBool() &&
          !app.downloads.attempts.isEmpty());
  QCOMPARE(read(javaList), edited);
  QCOMPARE(app.context.jvmList.size(), 4);
  QCOMPARE(config(app.game), initial);

  QVERIFY(damage(app));
  const auto versionFile =
      QFileInfo(jarPath(app)).dir().filePath("zml/version.json");
  const auto updated = QByteArrayLiteral(
      R"({"managed":true,"minecraftVersion":"1.20.4","preserve":42})");
  plan = tools(app)["manage_version"].preview({{"action", "repair"}});
  QVERIFY(plan);
  const auto marker = QObject::connect(
      &app.downloads, &DownloadManager::taskAdded, &app.downloads,
      [&] { QVERIFY(write(versionFile, updated)); });
  QCOMPARE(applyPlan(*plan)["status"].toString(), "failed");
  QObject::disconnect(marker);
  QCOMPARE(read(versionFile), updated);
  QCOMPARE(config(app.game), initial);

  // 原版清单可以解析，但其元数据请求了未批准的源。该请求不能到达下载管理器。
  catalog(app);
  const auto forbidden = QStringLiteral("https://example.invalid/private.jar");
  auto metadata =
      QJsonDocument::fromJson(app.downloads.payloads[metadataUrl]).object();
  auto client = descriptor(QByteArrayLiteral("untrusted"));
  client["url"] = forbidden;
  metadata["downloads"] = QJsonObject{{"client", client}};
  const auto bytes = QJsonDocument(metadata).toJson();
  app.downloads.payloads[metadataUrl] = bytes;
  auto record = QJsonDocument::fromJson(app.downloads.payloads[manifestUrl])
                    .object()["versions"]
                    .toArray()
                    .first()
                    .toObject();
  record["sha1"] = descriptor(bytes).value("sha1");
  record["size"] = bytes.size();
  app.downloads.payloads[manifestUrl] =
      QJsonDocument(QJsonObject{{"versions", QJsonArray{record}}}).toJson();
  const auto t = tools(app);
  const auto catalogResult = query(t["version_catalog"]);
  const auto ref =
      row(catalogResult, "minecraft", "1.21.4").value("installRef");
  plan =
      t["manage_version"].preview({{"action", "install"}, {"installRef", ref}});
  QVERIFY(plan);
  const auto denied = applyPlan(*plan);
  QCOMPARE(denied["status"].toString(), "failed");
  QVERIFY(redacted(QJsonDocument(denied).toJson()));
  QVERIFY(app.downloads.attempts.contains(metadataUrl));
  QVERIFY(!app.downloads.attempts.contains(forbidden));
  // 另一窗口刚完成同一规格的本地安装。旧预览失效，不能再创建第二份。
  catalog(app);
  const auto listed = query(t["version_catalog"]);
  const auto next = row(listed, "minecraft", "1.21.4").value("installRef");
  plan = t["manage_version"].preview(
      {{"action", "install"}, {"installRef", next}});
  QVERIFY(plan);
  const QDir sibling(
      app.root.dotMinecraftDirectory.filePath("versions/Concurrent"));
  QVERIFY(write(sibling.filePath("Concurrent.json"),
                app.downloads.payloads[metadataUrl]));
  QVERIFY(write(sibling.filePath("Concurrent.jar"),
                app.downloads.payloads[clientUrl]));
  QVERIFY(write(sibling.filePath("zml/version.json"),
                R"({"managed":true,"minecraftVersion":"1.21.4"})"));
  rescan(app);
  const auto count = app.downloads.attempts.size();
  QCOMPARE(applyPlan(*plan)["status"].toString(), "failed");
  QCOMPARE(app.downloads.attempts.size(), count);
  QCOMPARE(config(app.game), initial);
  QCOMPARE(read(otherPath(app)), other);
}

inline void assets(Scenario &app) {
  QVERIFY(seed(app));
  const auto before = config(app.game);
  const auto metadataPath = jarPath(app).chopped(4) + ".json";
  auto metadata = QJsonDocument::fromJson(read(metadataPath)).object();
  const auto payload = QByteArrayLiteral("fixture image bytes");
  const auto hash = descriptor(payload).value("sha1").toString();
  const auto suffix = hash.left(2) + "/" + hash;
  const auto assetUrl = "https://resources.download.minecraft.net/" + suffix;
  const auto indexUrl = QStringLiteral(
      "https://piston-meta.mojang.com/v1/packages/test/assets.json");
  const QJsonObject object{{"hash", hash}, {"size", payload.size()}};
  const auto index =
      QJsonDocument(
          QJsonObject{{"objects", QJsonObject{{"test/asset.png", object},
                                              {"test/alias.png", object}}}})
          .toJson();
  auto description = descriptor(index);
  description["id"] = "additional";
  description["url"] = indexUrl;
  metadata["assetIndex"] = description;
  QVERIFY(write(metadataPath, QJsonDocument(metadata).toJson()));
  app.downloads.payloads[indexUrl] = index;
  app.downloads.payloads[assetUrl] = payload;
  rescan(app);
  const QJsonObject args{{"action", "repair"}};
  const auto t = tools(app);
  const auto check = t["version_options"].invoke(args);
  QVERIFY(check["assetIndexMissing"].toBool() && check["canRepair"].toBool());
  QVERIFY(!tools(app, "Solo", false)["version_options"]
               .invoke(args)["canRepair"]
               .toBool());
  const auto plan = t["manage_version"].preview(args);
  QVERIFY(plan && plan->details.contains("资源索引"));
  QCOMPARE(applyPlan(*plan)["status"].toString(), "applied");
  QCOMPARE(app.downloads.attempts, QStringList({indexUrl, assetUrl}));
  const auto dir = app.root.dotMinecraftDirectory;
  QCOMPARE(read(dir.filePath("assets/objects/" + suffix)), payload);
  const auto after = tools(app)["version_options"].invoke(args);
  QCOMPARE(after["filesByKind"].toObject()["asset"].toInt(), 1);
  QCOMPARE(after["missingOrInvalid"].toInt(-1), 0);
  QVERIFY(write(dir.filePath("libraries/test/native.jar"), "broken"));
  // 未显式指定 url 的库使用启动器默认 Maven 源，客户端则需要清单提供来源。
  QVERIFY(tools(app)["version_options"].invoke(args)["canRepair"].toBool());
  QVERIFY(write(jarPath(app), "broken"));
  const auto unavailable = tools(app)["version_options"].invoke(args);
  QCOMPARE(unavailable["unavailable"].toInt(), 1);
  QVERIFY(!unavailable["canRepair"].toBool());
  QVERIFY(!tools(app)["manage_version"].preview(args));
  QCOMPARE(config(app.game), before);
}
} // namespace version_test
