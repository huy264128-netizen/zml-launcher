#include "Download/MirrorSources.hpp"
#include "Fixture.hpp"
#include <QUrlQuery>

using namespace fixture;
class PackExportTest final : public QObject {
  Q_OBJECT
private slots:
  void mirrorPreview() {
    using namespace zml::sources;
    Fixture f;
    QVERIFY(f.withMod());
    QVERIFY(Routes::setEnabled(Platform::Modrinth, {"mcim", "official"}));
    auto reset = qScopeGuard([] { Routes::setEnabled(Platform::Modrinth, {"official"}); });
    const auto official = f.api.respond;
    f.api.respond = [&](const MockApi::Request &req) {
      f.api.status = req.url.path().startsWith("/modrinth/") ? 503 : 200;
      return official(req);
    };
    const auto plan = f.preview();
    CHECK_OK(plan);
    QCOMPARE(plan->files().size(), 1);
    QCOMPARE(f.api.received.size(), 4);
    for (int i : {0, 2}) {
      const auto &mirror = f.api.received.at(i);
      const auto &fallback = f.api.received.at(i + 1);
      QCOMPARE(mirror.url.path(), "/modrinth" + fallback.url.path());
      QCOMPARE(mirror.url.query(), fallback.url.query());
      QCOMPARE(mirror.body, fallback.body);
    }
  }

  void roundTrip() {
    Fixture f;
    QVERIFY(f.withMod());
    const QByteArray settings = R"({"scale":4})";
    QVERIFY(f.write("config/测试.json", settings));
    QVERIFY(f.write("defaultconfigs/common.toml", "effect=true"));
    const auto plan = f.preview();
    CHECK_OK(plan);
    QCOMPARE(plan->unresolved().size(), 0);
    QCOMPARE(plan->files().size(), 1);
    QCOMPARE(plan->files().first().projectId, f.projectId);
    QCOMPARE(plan->files().first().releaseId, f.releaseId);
    QCOMPARE(plan->files().first().version, "2.0.1");
    QCOMPARE(plan->candidates().size(), 2);
    const auto manifest = plan->manifest(f.options.name, f.options.versionId);
    CHECK_OK(manifest);
    QCOMPARE(manifest->value("formatVersion").toInt(), 1);
    QCOMPARE(manifest->value("game").toString(), "minecraft");
    QCOMPARE(manifest->value("versionId").toString(), f.options.versionId);
    QCOMPARE(manifest->value("name").toString(), f.options.name);
    QCOMPARE(manifest->value("dependencies").toObject(),
             QJsonObject({{"minecraft", "1.21.1"}, {"fabric-loader", "0.16.10"}}));
    const auto entry = manifest->value("files").toArray().first().toObject();
    QCOMPARE(entry.value("hashes").toObject(), hashes(f.artifact));
    QCOMPARE(entry.value("fileSize").toInteger(), f.artifact.size());
    QCOMPARE(entry.value("downloads").toArray(), QJsonArray{f.downloadUrl});
    QCOMPARE(entry.value("path").toString(), "mods/demo.jar");
    QCOMPARE(entry.value("env").toObject(), QJsonObject({{"client", "required"}, {"server", "unsupported"}}));

    f.options.overrides.insert("config/测试.json");
    CHECK_OK(plan->write(f.options, f.output));
    const auto actual = archiveContents(f.output);
    CHECK_OK(actual);
    QCOMPARE(actual->size(), 2);
    QCOMPARE(actual->value("modrinth.index.json"), QJsonDocument(*manifest).toJson());
    QCOMPARE(actual->value("overrides/config/测试.json"), settings);
    QCOMPARE(f.api.received.size(), 2);
    const auto &request = f.api.received.first();
    QCOMPARE(request.body,
             QJsonObject({{"hashes", QJsonArray{digest(f.artifact)}}, {"algorithm", "sha512"}}));
    QVERIFY(!request.keyMatches);
    QCOMPARE(QUrlQuery(f.api.received.last().url).queryItemValue("ids", QUrl::FullyDecoded),
             QStringLiteral("[\"Abc12345\"]"));

    auto imported = PackImport::open(f.output, f.root);
    CHECK_OK(imported);
    QVERIFY(!imported->isCurseForge());
    QVERIFY(!imported->needsApi(true));
    const auto &pack = *imported->pack;
    QCOMPARE(pack.name, f.options.name);
    QCOMPARE(pack.spec.minecraftVersion, "1.21.1");
    QCOMPARE(pack.spec.fabricVersion, "0.16.10");
    QCOMPARE(pack.updateManifest["version"].toString(), f.options.versionId);
    QCOMPARE(pack.files.size(), 1);
    QCOMPARE(pack.files.first().path, pack.game.filePath("mods/demo.jar"));
    QCOMPARE(pack.files.first().size, f.artifact.size());
    QCOMPARE(pack.files.first().sha1, digest(f.artifact, QCryptographicHash::Sha1));
    QCOMPARE(pack.files.first().url, QUrl(f.downloadUrl));
    QCOMPARE(pack.updateManifest["files"].toObject()["mods/demo.jar"].toObject()["sha512"].toString(),
             digest(f.artifact));
    QCOMPARE(read(pack.game.filePath("config/测试.json")), settings);
    QVERIFY(!pack.game.exists("defaultconfigs/common.toml"));
    QVERIFY(!pack.game.exists("mods/demo.jar"));
    QVERIFY(!pack.game.exists("zml"));
    // 用模拟发布文件完成清单引用。第二次导出只靠真实导入器留下的来源摘要核对。
    QVERIFY(put(pack.files.first().path, f.artifact));
    QVERIFY(put(pack.game.filePath("zml/config.json"), QJsonDocument(f.config).toJson()));
    QVERIFY(put(pack.game.filePath("zml/modpack.json"), QJsonDocument(pack.updateManifest).toJson()));
    const QDir restored(f.root.filePath("instances/restored"));
    QVERIFY(QDir().rename(pack.game.path(), restored.path()));
    const auto reopened = PackExport::preview(restored, PackExport::Lookup::Modrinth);
    CHECK_OK(reopened);
    QCOMPARE(reopened->files().size(), 1);
    QCOMPARE(reopened->files().first().entry, entry);
    QVERIFY(put(restored.filePath("mods/demo.jar"), QByteArray(f.artifact.size(), 'x')));
    const auto changed = PackExport::preview(restored, PackExport::Lookup::IncludeUnknown);
    CHECK_OK(changed);
    QCOMPARE(changed->unresolved().size(), 1);
    QVERIFY(changed->files().isEmpty());
    QCOMPARE(f.api.received.size(), 4);
  }

  void loaders() {
    Fixture f;
    const QMap<QString, QString> types{{"forgeVersion", "forge"},
                                       {"fabricVersion", "fabric-loader"},
                                       {"quiltVersion", "quilt-loader"},
                                       {"neoforgeVersion", "neoforge"},
                                       {"", ""}};
    for (auto it = types.cbegin(); it != types.cend(); ++it) {
      QJsonObject config{{"minecraftVersion", "1.20.1"}};
      if (!it.key().isEmpty())
        config.insert(it.key(), "1.2.3-beta+4");
      QVERIFY(f.write("zml/config.json", QJsonDocument(config).toJson()));
      const auto plan = PackExport::preview(f.game);
      CHECK_OK(plan);
      QCOMPARE(plan->dependencies().size(), it.key().isEmpty() ? 1 : 2);
      if (!it.key().isEmpty())
        QCOMPARE(plan->dependencies().value(it.value()).toString(), "1.2.3-beta+4");
      const auto target = f.temp.filePath("loader-" + it.key() + ".mrpack");
      CHECK_OK(plan->write(f.options, target));
      auto imported = Modpack::unpack(target, f.root);
      CHECK_OK(imported);
      QCOMPARE((*imported)->spec.minecraftVersion, "1.20.1");
      QCOMPARE((*imported)->updateManifest["dependencies"].toObject(), plan->dependencies());
    }
    for (const auto &field : {"cleanroomLoaderVersion", "liteloaderVersion", "optifineVersion", "riftVersion",
                              "forgeVersion", "quiltVersion", "neoforgeVersion"}) {
      auto invalid = f.config;
      invalid.insert(field, "1.2.3");
      QVERIFY(f.write("zml/config.json", QJsonDocument(invalid).toJson()));
      QVERIFY(!f.preview());
    }
    for (const auto &bad : {"", "latest", "1.21.x", ">=1.17", "1.21+", "1.21.", "../1.21", "1..21"}) {
      auto invalid = f.config;
      invalid["minecraftVersion"] = bad;
      QVERIFY(f.write("zml/config.json", QJsonDocument(invalid).toJson()));
      QVERIFY(!f.preview());
    }
    f.game = QDir(f.root.filePath("versions/test"));
    QVERIFY(f.write("test.json", R"({"id":"test","inheritsFrom":"base"})"));
    QVERIFY(f.write("zml/config.json", R"({"minecraftVersion":"wrong"})"));
    QVERIFY(!f.preview());
    QVERIFY(f.write("zml/version.json", QJsonDocument(f.config).toJson()));
    const auto version = f.preview();
    CHECK_OK(version);
    QCOMPARE(version->dependencies().value("minecraft").toString(), "1.21.1");
    f.config["managed"] = true;
    QVERIFY(f.write("zml/version.json", QJsonDocument(f.config).toJson()));
    QVERIFY(!f.preview());
    QVERIFY(f.api.received.isEmpty());
  }

  void privacyAndOverrides() {
    Fixture f;
    for (const auto &path : {"saves/world/level.dat",
                             "logs/latest.log",
                             "options.txt",
                             "servers.dat",
                             "screenshots/test.png",
                             "zml/onlineProfiles.json",
                             "zml/disabled-mods/test.jar",
                             "zml/jvmArgs.json",
                             "config/sub/tokens.json",
                             "config/ACCOUNTS.toml",
                             "config/.env.json",
                             "config/saves/world/data.json",
                             "config/logs/latest.cfg",
                             "config/sub/.hidden.toml",
                             "config/.ssh/id.json",
                             "config/extra.jar",
                             "config/logs.json",
                             "config/secret.json5",
                             "config/cookies.yaml",
                             "config/auth.json",
                             "config/key.json",
                             "config/login.ini",
                             "config/session.json",
                             "config/a.jar.json"})
      QVERIFY(f.write(path, "private-fixture"));
    int i = 0;
    for (const auto &text : {"accessToken='abcd'", "api_key = 'private'", "password='test'", "privateKey=123",
                             "proxy = 'system'", "username=abc", "Bearer fixture-credential",
                             "path='/home/private'", "url=https://example.invalid/", "email=x@example.org",
                             R"({"p\u0061ssword":"private"})", "-----BEGIN PRIVATE KEY-----"})
      QVERIFY(f.write(QString("config/option%1.cfg").arg(++i), text));
    QVERIFY(f.write("config/not-text.json", QByteArray("PK\x03\x04\0", 5)));
    QVERIFY(f.write("config/invalid.toml", QByteArray(3, '\xFF')));
    QVERIFY(f.write("config/oversized.toml", QByteArray(1024 * 1024 + 1, 'a')));
    QVERIFY(f.write("config/safe.json", R"({"border":2})"));
    const auto outside = f.temp.filePath("private.cfg");
    QVERIFY(put(outside, "should-not-export"));
    QVERIFY(createHardLink(QFileInfo(outside).filesystemFilePath(),
                           QFileInfo(f.path("config/alias.cfg")).filesystemFilePath()));
#ifdef Q_OS_LINUX
    QVERIFY(QFile::link(outside, f.path("config/symlink.cfg")));
    QVERIFY(QFile::link(f.path("saves"), f.path("config/world")));
#endif
    const auto before = read(f.path("zml/config.json"));
    const auto plan = f.preview(PackExport::Lookup::IncludeUnknown);
    CHECK_OK(plan);
    QCOMPARE(plan->candidates().size(), 1);
    QCOMPARE(plan->candidates().first().path, "config/safe.json");
    QVERIFY(plan->excluded().size() >= 23);
    QVERIFY(plan->files().isEmpty());
    QVERIFY(plan->unresolved().isEmpty());
    QVERIFY(f.api.received.isEmpty());
    for (const auto &invalid :
         {"saves/world/level.dat", "config/../zml/config.json", "config/extra.jar", "config/alias.cfg",
          "config/sub/tokens.json", "config/option1.cfg", "/etc/private"}) {
      f.options.overrides = {invalid};
      QVERIFY(!plan->write(f.options, f.output));
      QVERIFY(!QFileInfo::exists(f.output));
    }
    f.options.overrides.clear();
    CHECK_OK(plan->write(f.options, f.output));
    const auto saved = archiveContents(f.output);
    CHECK_OK(saved);
    QCOMPARE(saved->keys(), QStringList{"modrinth.index.json"});
    QVERIFY(!saved->first().contains("private"));
    QVERIFY(!saved->first().contains("fixture"));
    QCOMPARE(read(f.path("zml/config.json")), before);
    QVERIFY(!f.game.exists("zml/mods.json"));
    QVERIFY(!f.game.exists("zml/modpack.json"));
    QCOMPARE(read(outside), "should-not-export");
  }

  void manualOnly() {
    Fixture f;
    f.record["sourceId"] = "curseforge";
    QVERIFY(f.withMod());
    QVERIFY(f.write("mods/local.jar", "local-jar-payload"));
    QVERIFY(f.write("mods/ignored.jar.disabled", "disabled"));
    QVERIFY(f.write("resourcepacks/from-pack.zip", "imported-curseforge"));
    QVERIFY(f.write("zml/modpack.json",
                    R"({"source":"curseforge","files":{"resourcepacks/from-pack.zip":{"projectId":"42"}}})"));
    const auto libraryFile = f.root.filePath(".modlib/curseforge--" + QString(64, 'a') + "--shader.zip");
    QVERIFY(put(libraryFile, "restricted-zip"));
    QVERIFY(f.game.mkpath("shaderpacks"));
    QVERIFY(createHardLink(QFileInfo(libraryFile).filesystemFilePath(),
                           QFileInfo(f.path("shaderpacks/shader.zip")).filesystemFilePath()));
    const auto offline = PackExport::preview(f.game);
    CHECK_OK(offline);
    QCOMPARE(offline->unresolved().size(), 4);
    QCOMPARE(offline->excluded().size(), 1);
    QVERIFY(f.api.received.isEmpty());
    const auto known = f.preview();
    CHECK_OK(known);
    QCOMPARE(known->unresolved().size(), 4);
    QVERIFY(f.api.received.isEmpty());
    const auto plan = f.preview(PackExport::Lookup::IncludeUnknown);
    CHECK_OK(plan);
    QCOMPARE(f.api.received.size(), 1);
    QCOMPARE(f.api.received.first().body.value("hashes").toArray(), QJsonArray{digest("local-jar-payload")});
    QCOMPARE(plan->unresolved().size(), 4);
    QVERIFY(plan->files().isEmpty());
    QVERIFY(plan->manualChecklist().contains("mods/demo.jar"));
    QVERIFY(plan->manualChecklist().contains("CurseForge"));
    QVERIFY(!plan->manualChecklist().contains(f.game.absolutePath()));
    QVERIFY(!plan->write(f.options, f.output));
    QVERIFY(!QFileInfo::exists(f.output));
    f.options.allowIncomplete = true;
    CHECK_OK(plan->write(f.options, f.output));
    auto saved = archiveContents(f.output);
    CHECK_OK(saved);
    QCOMPARE(saved->keys(), QStringList{"modrinth.index.json"});
    const auto manifest = QJsonDocument::fromJson(saved->first()).object();
    QVERIFY(manifest["files"].toArray().isEmpty());
    QVERIFY(manifest["name"].toString().startsWith("[不完整]"));
    QVERIFY(manifest["summary"].toString().contains("不完整"));
    QVERIFY(!saved->first().contains(".jar"));
    QVERIFY(!saved->first().contains("local-jar-payload"));
    QVERIFY(!saved->first().contains("restricted-zip"));
    QVERIFY(!saved->first().contains("curseforge"));
    CHECK_OK(PackImport::open(f.output, f.root));
  }

  void refusedMetadata_data() {
    QTest::addColumn<QString>("field");
    QTest::addColumn<QJsonValue>("bad");
    QTest::newRow("SHA1") << QString("sha1") << QJsonValue(QString(40, 'a'));
    QTest::newRow("SHA512") << QString("sha512") << QJsonValue(QString(128, '0'));
    QTest::newRow("size") << QString("size") << QJsonValue(42);
    QTest::newRow("changed-project") << QString("project_id") << QJsonValue("Other123");
    QTest::newRow("changed-release") << QString("id") << QJsonValue("None1234");
    QTest::newRow("private-project") << QString("project.status") << QJsonValue("private");
    QTest::newRow("unlisted-version") << QString("status") << QJsonValue("unlisted");
    QTest::newRow("wrong-type") << QString("project.project_type") << QJsonValue("modpack");
    QTest::newRow("loader") << QString("loaders") << QJsonValue(QJsonArray{"forge"});
    QTest::newRow("game") << QString("game_versions") << QJsonValue(QJsonArray{"1.20.6"});
    QTest::newRow("unknown-environment") << QString("environment") << QJsonValue("unknown");
    QTest::newRow("missing-version-number") << QString("version_number") << QJsonValue();
    for (const auto &link :
         {"https://cdn.modrinth.com/data/Abc12345/versions/Rel12345/demo%20mod.jar?token=secret",
          "https://cdn.modrinth.com/data/Abc12345/versions/Rel12345/demo%20mod.jar#private",
          "https://user:secret@cdn.modrinth.com/data/Abc12345/versions/Rel12345/demo%20mod.jar",
          "http://cdn.modrinth.com/data/Abc12345/versions/Rel12345/demo%20mod.jar",
          "https://cdn.modrinth.com:8443/data/Abc12345/versions/Rel12345/demo%20mod.jar",
          "https://cdn.modrinth.com.invalid/data/Abc12345/versions/Rel12345/demo%20mod.jar",
          "https://cdn.modrinth.com/data/Other123/versions/Rel12345/demo%20mod.jar",
          "https://cdn.modrinth.com/data/Abc12345/versions/Other123/demo%20mod.jar",
          "https://cdn.modrinth.com/data/Abc12345/versions/Rel12345/other.jar",
          "https://cdn.modrinth.com/data/Abc12345/versions/Rel12345/demo mod.jar",
          "https://cdn.modrinth.com/data/Abc12345/versions/Rel12345/%2e%2e%2Fdemo%20mod.jar",
          "file:///tmp/demo.jar", ""})
      QTest::newRow(*link ? link : "missing-url") << QString("url") << QJsonValue(link);
  }

  void refusedMetadata() {
    QFETCH(QString, field);
    QFETCH(QJsonValue, bad);
    Fixture f;
    QVERIFY(f.withMod());
    if (field == "sha1" || field == "sha512") {
      auto changed = hashes(f.artifact);
      changed[field] = bad;
      f.file["hashes"] = changed;
    } else if (field == "size" || field == "url") {
      f.file[field] = bad;
    } else if (field.startsWith("project.")) {
      f.project[field.mid(8)] = bad;
    } else {
      f.version[field] = bad;
    }
    const auto plan = f.preview();
    CHECK_OK(plan);
    QVERIFY(plan->files().isEmpty());
    QCOMPARE(plan->unresolved().size(), 1);
    QVERIFY(!plan->manualChecklist().contains("secret"));
    QVERIFY(!plan->write(f.options, f.output));
    QVERIFY(!QFileInfo::exists(f.output));
  }

  void legacyAndServerEnvironments() {
    Fixture f;
    QVERIFY(f.withMod());
    f.version.remove("environment");
    const auto legacy = f.preview();
    CHECK_OK(legacy);
    QCOMPARE(legacy->files().size(), 1);
    QCOMPARE(legacy->files().first().entry.value("env").toObject(),
             QJsonObject({{"client", "required"}, {"server", "optional"}}));
    f.project["client_side"] = "unknown";
    const auto invalid = f.preview();
    CHECK_OK(invalid);
    QCOMPARE(invalid->unresolved().size(), 1);
    f.version["environment"] = "dedicated_server_only";
    const auto server = f.preview();
    CHECK_OK(server);
    QCOMPARE(server->files().size(), 1);
    QCOMPARE(server->files().first().entry.value("env").toObject(),
             QJsonObject({{"client", "unsupported"}, {"server", "required"}}));
    CHECK_OK(server->write(f.options, f.output));
    const auto imported = PackImport::open(f.output, f.root);
    CHECK_OK(imported);
    QVERIFY(imported->pack->files.isEmpty());
    f.version["environment"] = "client_and_server";
    f.version["dependencies"] =
        QJsonArray{QJsonObject{{"project_id", "Miss1234"}, {"dependency_type", "required"}},
                   QJsonObject{{"project_id", "Opt12345"}, {"dependency_type", "optional"}}};
    const auto missing = f.preview();
    CHECK_OK(missing);
    QCOMPARE(missing->files().size(), 1);
    QCOMPARE(missing->unresolved().size(), 1);
    QVERIFY(missing->manualChecklist().contains("Miss1234"));
    QVERIFY(!missing->manualChecklist().contains("Opt12345"));
  }

  void resourceReferences() {
    for (const auto &type : {QString("resourcepack"), QString("shader")}) {
      Fixture f;
      const auto folder = type == "resourcepack" ? "resourcepacks/" : "shaderpacks/";
      const QString name = "texture.zip";
      const auto libraryPath = f.root.filePath(".modlib/modrinth--" + QString(64, 'c') + "--" + name);
      QVERIFY(put(libraryPath, f.artifact));
      QVERIFY(f.game.mkpath(folder));
      QVERIFY(createHardLink(QFileInfo(libraryPath).filesystemFilePath(),
                             QFileInfo(f.path(folder + name)).filesystemFilePath()));
      f.project["project_type"] = type;
      f.file["filename"] = name;
      f.file["url"] = "https://cdn.modrinth.com/data/Abc12345/versions/2.0.1/texture.zip";
      f.version["loaders"] = QJsonArray{"minecraft"};
      const auto plan = f.preview();
      CHECK_OK(plan);
      QCOMPARE(plan->files().size(), 1);
      QCOMPARE(plan->files().first().path, folder + name);
      CHECK_OK(plan->write(f.options, f.output));
      const auto contents = archiveContents(f.output);
      CHECK_OK(contents);
      QCOMPARE(contents->keys(), QStringList{"modrinth.index.json"});
      const auto imported = PackImport::open(f.output, f.root);
      CHECK_OK(imported);
      QCOMPARE(imported->pack->files.size(), 1);
      QCOMPARE(imported->pack->files.first().path, imported->pack->game.filePath(folder + name));
    }
  }

  void queryLimitsAndFailures() {
    Fixture f;
    for (int i = 0; i < 52; ++i)
      QVERIFY(f.write(QString("mods/extra%1.jar").arg(i), QByteArray::number(i)));
    const auto lookup = PackExport::Lookup::IncludeUnknown;
    const auto plan = f.preview(lookup);
    CHECK_OK(plan);
    QCOMPARE(plan->unresolved().size(), 52);
    QCOMPARE(f.api.received.size(), 2);
    QCOMPARE(f.api.received.at(0).body["hashes"].toArray().size(), 50);
    QCOMPARE(f.api.received.at(1).body["hashes"].toArray().size(), 2);
    for (int status : {302, 403, 429, 500}) {
      f.api.status = status;
      f.api.received.clear();
      auto failed = f.preview(lookup);
      CHECK_OK(failed);
      QVERIFY(failed->files().isEmpty());
      QCOMPARE(failed->unresolved().size(), 52);
      QCOMPARE(f.api.received.size(), 1);
      QVERIFY(!failed->write(f.options, f.output));
    }
    f.api.status = 200;
    f.api.respond = [](const auto &) { return QJsonDocument(QJsonArray{}); };
    auto malformed = f.preview(lookup);
    CHECK_OK(malformed);
    QVERIFY(malformed->files().isEmpty());
    QCOMPARE(malformed->unresolved().size(), 52);
  }

  void instanceGuards() {
    Fixture f;
    QVERIFY(f.withMod());
    const auto preview = f.preview();
    CHECK_OK(preview);
    {
      auto lock = InstanceModLock::acquire(f.game);
      CHECK_OK(lock);
      QVERIFY(!f.preview());
      QVERIFY(!preview->write(f.options, f.output));
      QVERIFY(!QFileInfo::exists(f.output));
    }
    QVERIFY(f.write("zml/mods.json", "corrupted"));
    QVERIFY(!f.preview());
    QVERIFY(f.withMod());
    QVERIFY(f.write("zml/modpack.json", "[]"));
    QVERIFY(!f.preview());
    QVERIFY(f.write("zml/modpack.json", R"({"source":"modrinth","files":{}})"));
#ifdef Q_OS_LINUX
    QVERIFY(f.write("config/CON.ini", "x=1"));
    QVERIFY(!f.preview());
#endif
    QVERIFY(!QFileInfo::exists(f.output));
  }

  void pathSafety() {
    Fixture f;
    QVERIFY(f.write("config/options/common.toml", "mode=1"));
    const auto plan = f.preview();
    CHECK_OK(plan);
    QVERIFY(!plan->manifest("", "1.0"));
    QVERIFY(!plan->manifest("name", ""));
    QVERIFY(!plan->manifest("name", "../demo"));
    QVERIFY(!plan->manifest("name\nhidden", "1.0"));
    QVERIFY(!plan->manifest("name", "x\ny"));
    QVERIFY(!plan->write(f.options, "relative.mrpack"));
    QVERIFY(!plan->write(f.options, f.temp.filePath("bad.zip")));
    QVERIFY(!plan->write(f.options, f.temp.path() + "/other/../dirty.mrpack"));
    QVERIFY(!plan->write(f.options, f.temp.filePath("missing/target.mrpack")));
    QVERIFY(!plan->write(f.options, f.root.filePath("root.mrpack")));
    QVERIFY(!plan->write(f.options, f.path("mod.mrpack")));
    QVERIFY(!plan->write(f.options, f.path("config/test.mrpack")));
    QVERIFY(put(f.output, "existing-content"));
    QVERIFY(!plan->write(f.options, f.output));
    QCOMPARE(read(f.output), "existing-content");
#ifdef Q_OS_LINUX
    const auto link = f.temp.filePath("alias.mrpack");
    QVERIFY(QFile::link(f.output, link));
    QVERIFY(!plan->write(f.options, link));
    QCOMPARE(read(f.output), "existing-content");
    const auto dirLink = f.temp.filePath("redirect");
    QVERIFY(QFile::link(f.game.absolutePath(), dirLink));
    QVERIFY(!plan->write(f.options, dirLink + "/redirected.mrpack"));
    QVERIFY(!f.game.exists("redirected.mrpack"));
    QVERIFY(f.write("config/Options/common.toml", "mode=1"));
    QVERIFY(!f.preview());
    Fixture redirected;
    QVERIFY(QFile::link(f.path("config"), redirected.path("config")));
    QVERIFY(!redirected.preview());
#endif
  }

  void staleAndAtomic() {
    Fixture f;
    QVERIFY(f.withMod());
    QVERIFY(f.write("config/current.toml", "height=1"));
    const auto plan = f.preview();
    CHECK_OK(plan);
    f.options.overrides = {"config/current.toml"};
    auto nothingPublished = [&] {
      const QDir dir(f.temp.path());
      return !QFileInfo::exists(f.output) &&
             dir.entryList({".zml-mrpack-*"}, QDir::Files | QDir::Hidden).isEmpty();
    };
    std::stop_source cancelled;
    cancelled.request_stop();
    QVERIFY(!PackExport::preview(f.game, PackExport::Lookup::Modrinth, cancelled.get_token()));
    QVERIFY(!plan->write(f.options, f.output, cancelled.get_token()));
    QVERIFY(nothingPublished());
    QVERIFY(f.write("config/current.toml", "height=2"));
    QVERIFY(!plan->write(f.options, f.output));
    QVERIFY(nothingPublished());
    QVERIFY(f.write("config/current.toml", "height=1"));
    QVERIFY(f.write("mods/demo.jar", QByteArray(f.artifact.size(), 'x')));
    QVERIFY(!plan->write(f.options, f.output));
    QVERIFY(nothingPublished());
    QVERIFY(f.withMod());
    auto newConfig = f.config;
    newConfig["fabricVersion"] = "0.16.11";
    QVERIFY(f.write("zml/config.json", QJsonDocument(newConfig).toJson()));
    QVERIFY(!plan->write(f.options, f.output));
    QVERIFY(nothingPublished());
    QVERIFY(f.write("zml/config.json", QJsonDocument(f.config).toJson()));
    QVERIFY(f.write("mods/added.jar", "unexpected-new-mod"));
    QVERIFY(!plan->write(f.options, f.output));
    QVERIFY(nothingPublished());
    QCOMPARE(f.api.received.size(), 2);
    const auto retry = f.preview();
    CHECK_OK(retry);
    QCOMPARE(retry->unresolved().size(), 1);
    f.options.allowIncomplete = true;
    CHECK_OK(retry->write(f.options, f.output));
    const auto bytes = read(f.output);
    QVERIFY(!bytes.isEmpty());
    QVERIFY(!retry->write(f.options, f.output));
    QCOMPARE(read(f.output), bytes);
  }

  void missingAndChangedSourceRecords() {
    Fixture f;
    f.record["lastModifiedMs"] = 1;
    QVERIFY(f.withMod());
    const auto stale = f.preview();
    CHECK_OK(stale);
    QCOMPARE(stale->unresolved().size(), 1);
    QVERIFY(f.api.received.isEmpty());
    f.record["lastModifiedMs"] = QFileInfo(f.path("mods/demo.jar")).lastModified().toMSecsSinceEpoch();
    QVERIFY(f.write("zml/mods.json", QJsonDocument(QJsonArray{f.record}).toJson()));
    auto fresh = f.preview();
    CHECK_OK(fresh);
    QCOMPARE(fresh->files().size(), 1);
    QCOMPARE(f.api.received.size(), 2);
    QVERIFY(QFile::rename(f.path("mods/demo.jar"), f.temp.filePath("moved.jar")));
    auto missing = f.preview();
    CHECK_OK(missing);
    QCOMPARE(missing->unresolved().size(), 1);
    QVERIFY(missing->manualChecklist().contains("缺失"));
    QVERIFY(!fresh->write(f.options, f.output));
    f.record["enabled"] = false;
    QVERIFY(f.write("zml/mods.json", QJsonDocument(QJsonArray{f.record}).toJson()));
    QVERIFY(f.write("zml/modpack.json",
                    R"({"source":"modrinth","files":{"mods/demo.jar":{},"resourcepacks/missing.zip":{}}})"));
    auto disabled = f.preview();
    CHECK_OK(disabled);
    QCOMPARE(disabled->unresolved().size(), 1);
    QCOMPARE(disabled->unresolved().first().path, "resourcepacks/missing.zip");
    QCOMPARE(f.api.received.size(), 2);
  }

  void restrictedProjectChecklist() {
    Fixture f;
    f.record["sourceId"] = "curseforge";
    f.record["projectId"] = "456";
    f.record["releaseId"] = "789";
    QVERIFY(f.withMod());
    const auto plan = f.preview(PackExport::Lookup::IncludeUnknown);
    CHECK_OK(plan);
    QVERIFY(plan->manualChecklist().contains("项目 456，文件 789"));
    QVERIFY(f.api.received.isEmpty());
    f.options.allowIncomplete = true;
    CHECK_OK(plan->write(f.options, f.output));
    const auto zip = archiveContents(f.output);
    CHECK_OK(zip);
    QVERIFY(!zip->first().contains("456"));
    QVERIFY(!zip->first().contains("789"));
  }

  void unofficialArtifacts() {
    Fixture f;
    QVERIFY(f.withMod());
    f.file["file_type"] = "sources-jar";
    auto sourceOnly = f.preview();
    CHECK_OK(sourceOnly);
    QVERIFY(sourceOnly->files().isEmpty());
    QCOMPARE(sourceOnly->unresolved().size(), 1);
    f.file.remove("file_type");
    f.record["sourceId"] = "local";
    QVERIFY(f.withMod());
    auto known = f.preview();
    CHECK_OK(known);
    QVERIFY(known->files().isEmpty());
    QCOMPARE(f.api.received.size(), 2);
    auto matching = f.preview(PackExport::Lookup::IncludeUnknown);
    CHECK_OK(matching);
    QCOMPARE(matching->files().size(), 1);
    QCOMPARE(f.api.received.size(), 4);
    CHECK_OK(matching->write(f.options, f.output));
    auto contents = archiveContents(f.output);
    CHECK_OK(contents);
    QCOMPARE(contents->keys(), QStringList{"modrinth.index.json"});
    QVERIFY(!contents->first().contains(f.artifact));
  }
};

QTEST_GUILESS_MAIN(PackExportTest)
#include "PackExportTest.moc"
