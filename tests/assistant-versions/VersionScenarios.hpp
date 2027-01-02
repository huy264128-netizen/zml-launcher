#pragma once
#include "VersionCatalog.hpp"
#include "VersionChat.hpp"
#include "VersionFixture.hpp"
#include "VersionGuards.hpp"

namespace version_test {
inline void options(Scenario &app) {
  QVERIFY(seed(app));
  const auto available = tools(app);
  for (const auto *name :
       {"version_options", "version_catalog", "version_status",
        "manage_version", "manage_runtime", "check_java", "check_installation"})
    QVERIFY2(available.contains(name) && !available[name].schema().isEmpty(),
             name);
  const auto local = available["version_options"];
  const auto runtimes = local.invoke({});
  QCOMPARE(runtimes["total"].toInt(), 2);
  QCOMPARE(runtimes["requiredMajor"].toInt(), 17);
  QCOMPARE(runtimes["recommendedMajor"].toInt(), 17);
  QCOMPARE(runtimes["directoryMode"].toString(), "process");
  QCOMPARE(runtimes["oneShotModes"].toArray(), QJsonArray({"process", "jni"}));
  QCOMPARE(row(runtimes, "major", 17)["selected"].toBool(), true);
  QCOMPARE(row(runtimes, "major", 17)["javaVersion"].toString(), "17.0.5");
  QVERIFY(!row(runtimes, "major", 21)["javaRef"].toString().isEmpty());
  QVERIFY(row(runtimes, "major", 8).isEmpty());
  QVERIFY(row(runtimes, "major", 25).isEmpty());
  QVERIFY(redacted(QJsonDocument(runtimes).toJson()));
  QCOMPARE(local.invoke({{"offset", 1}})["entries"].toArray().size(), 1);
  QVERIFY(local.invoke({{"offset", -1}}).contains("error"));
  const auto installed = local.invoke({{"action", "installed"}});
  QCOMPARE(installed["total"].toInt(), 2);
  auto ref = row(installed, "minecraft", "1.21.1")["versionRef"].toString();
  QVERIFY(!ref.isEmpty() && redacted(QJsonDocument(installed).toJson()));
  auto check = local.invoke({{"action", "repair"}});
  QCOMPARE(check["missingOrInvalid"].toInt(-1), 0);
  QCOMPARE(check["filesByKind"].toObject()["native"].toInt(), 1);
  QVERIFY(!check["canRepair"].toBool());
  QVERIFY(!available["manage_version"].preview({{"action", "repair"}}));
  QCOMPARE(query(available["version_status"])["status"].toString(),
           "no_recent_operation");
  const auto offline = tools(app, "Solo", false);
  QVERIFY(offline.contains("manage_runtime") &&
          offline.contains("manage_version"));
  QVERIFY(!offline.contains("version_catalog") &&
          !offline.contains("version_status"));
  QVERIFY(!offline["manage_runtime"].preview({{"action", "install_java"}}));
  const auto bound = tools(app, "base");
  QVERIFY(!bound["manage_version"].preview(
      {{"action", "switch"}, {"versionRef", ref}}));
  QVERIFY(!bound["version_options"]
               .invoke({{"action", "installed"}})["canSwitch"]
               .toBool());
  QVERIFY(!tools(app, "Other")["manage_version"].preview(
      {{"action", "switch"}, {"versionRef", ref}}));
  QVERIFY(app.downloads.attempts.isEmpty());
  QCOMPARE(queryApproval("version_catalog", {}),
           InstanceApproval::VersionOnline);
  QCOMPARE(changeApproval("manage_version", {{"action", "repair"}}),
           InstanceApproval::RepairVersion);
  QCOMPARE(changeApproval("manage_runtime", {{"action", "install_java"}}),
           InstanceApproval::InstallJava);
}

inline void runtime(Scenario &app) {
  // OfflineTest 的 initTestCase 已在回环认证服务上生成这个合成的正版校验快照。
  const auto mock = app.context.OnlineProfiles.first().launchAccount();
  QVERIFY(mock);
  QVERIFY(seed(app));
  const auto other = read(otherPath(app));
  const auto initial = config(app.game);
  const auto savedJvm = app.game.filePath("zml/jvmArgs.json");
  const auto original = read(savedJvm);
  const auto set = tools(app)["manage_runtime"];
  const QJsonObject changes{{"action", "jvm"},
                            {"initialMiB", 512},
                            {"maximumMiB", 4096},
                            {"collector", "G1"}};
  for (const auto &args : QList<QJsonObject>{
           {{"action", "jvm"}, {"initialMiB", 4096}},
           {{"action", "jvm"}, {"maximumMiB", -1}},
           {{"action", "jvm"}, {"collector", "-XX:Unknown"}},
           {{"action", "jvm"}, {"arguments", QJsonArray{"untrusted"}}},
           {{"action", "jvm"}, {"major", 21}},
           {{"action", "native"}, {"enabled", "yes"}, {"major", 21}},
           {{"action", "select_java"}, {"javaRef", "/tmp/unknown"}},
           {{"action", "select_java"},
            {"javaRef", "auto"},
            {"path", "../Other"}},
           {{"action", "install_java"}, {"major", 8}},
           {{"action", "install_java"}, {"major", 18}},
           {{"action", "jvm"}, {"maximumMiB", 1.25}}})
    QVERIFY2(!set.preview(args), qPrintable(QJsonDocument(args).toJson()));
  QVERIFY(set.invoke(changes).contains("error"));
  auto edit = set.preview(changes);
  QVERIFY(edit && edit->details.contains("4096") &&
          redacted(edit->details.toUtf8()));
  QCOMPARE(read(savedJvm), original);
  QCOMPARE(applyPlan(*edit)["status"].toString(), "applied");
  QCOMPARE(applyPlan(*edit)["status"].toString(), "failed");
  QVERIFY(read(savedJvm).contains("PRIVATE_JVM_VALUE"));
  QVERIFY(read(savedJvm).contains("-XX:AlwaysPreTouch"));
  QVERIFY(read(savedJvm).contains("java.base/java.lang=ALL-UNNAMED"));
  QCOMPARE(config(app.game), initial);
  const auto java = tools(app)["check_java"].invoke({});
  QVERIFY(redacted(QJsonDocument(java).toJson()));
  QCOMPARE(java["jvmOptions"].toObject()["maximumMiB"].toInt(), 4096);
  QCOMPARE(java["jvmOptions"].toObject()["initialMiB"].toInt(), 512);
  QCOMPARE(java["jvmOptions"].toObject()["gc"].toString(), "G1");
  bool found = false;
  for (const auto &item :
       std::as_const(app.context.minecraftDirs).first().instances)
    if (item.directory == app.game) {
      found = true;
      QVERIFY(!item.generateBootArg(LaunchAccount{}));
      auto launch = item.generateBootArg(*mock);
      QVERIFY2(launch, launch ? "" : qPrintable(launch.error().message));
      QCOMPARE(launch->workingDirectory, app.game);
      QVERIFY(launch->jvmArguments.contains("-Xmx4096M"));
      QVERIFY(launch->jvmArguments.contains("-Dcustom=PRIVATE_JVM_VALUE"));
      QVERIFY(launch->jvmArguments.contains("-XX:+UseG1GC"));
    }
  QVERIFY(found);
  const auto current = tools(app);
  const auto unchanged = current["manage_runtime"].preview(
      {{"action", "jvm"}, {"maximumMiB", 4096}});
  QVERIFY(!unchanged && unchanged.error()["status"] == "unchanged");
  const auto javaRef =
      row(current["version_options"].invoke({}), "major", 21).value("javaRef");
  const QJsonObject args{{"action", "select_java"}, {"javaRef", javaRef}};
  auto select = current["manage_runtime"].preview(args);
  QVERIFY(select && !tools(app, "Other")["manage_runtime"].preview(args));
  QCOMPARE(applyPlan(*select)["status"].toString(), "applied");
  QCOMPARE(config(app.game)["selectedJvm"].toString(),
           app.context.jvmList.at(1).path.absolutePath());
  auto automatic = tools(app)["manage_runtime"].preview(
      {{"action", "select_java"}, {"javaRef", "auto"}});
  QVERIFY(automatic);
  QCOMPARE(applyPlan(*automatic)["status"].toString(), "applied");
  QCOMPARE(config(app.game)["selectedJvm"].toString(), QString{});
  auto native = tools(app)["manage_runtime"].preview(
      {{"action", "native"}, {"enabled", "yes"}});
  QVERIFY(native);
  QCOMPARE(applyPlan(*native)["status"].toString(), "applied");
  auto updated = config(app.game);
  QVERIFY(updated["useGraalVM"].toBool());
  QCOMPARE(updated["unknownSetting"], initial["unknownSetting"]);
  QCOMPARE(updated["selectedOnlineAccount"], initial["selectedOnlineAccount"]);
  auto reset = tools(app)["manage_runtime"].preview(
      {{"action", "jvm"}, {"maximumMiB", 0}, {"collector", "default"}});
  QVERIFY(reset);
  QCOMPARE(applyPlan(*reset)["status"].toString(), "applied");
  QVERIFY(!read(savedJvm).contains("-Xmx") &&
          read(savedJvm).contains("-Xms512M"));
  QVERIFY(!read(savedJvm).contains("UseG1GC"));
  QCOMPARE(read(otherPath(app)), other);
  QCOMPARE(app.context.minecraftDirs.first().launchMode, "process");
  QVERIFY(app.downloads.attempts.isEmpty());
}

inline void java(Scenario &app) {
  QVERIFY(seed(app));
  const auto before = config(app.game);
  const auto other = read(otherPath(app));
  const auto preferred = app.context.settings.preferredJava;
  const auto target = zml::java::targetFor(app.context, 21);
  QVERIFY(target);
  auto package =
      JavaFixture::archiveBytes(*target, JavaFixture::files(*target));
  auto entry = JavaFixture::entry(*target, package);
  app.downloads.payloads[target->manifestUrl()] = JavaFixture::manifest(entry);
  const auto url = JavaFixture::url(entry);
  app.downloads.payloads[url] = "bad checksum";
  const QJsonObject request{{"action", "install_java"}, {"major", 21}};
  auto install = tools(app)["manage_runtime"].preview(request);
  QVERIFY(install && app.downloads.attempts.isEmpty());
  auto result = applyPlan(*install);
  QCOMPARE(result["status"].toString(), "failed");
  QCOMPARE(config(app.game), before);
  QCOMPARE(app.downloads.attempts.size(), 2);
  QVERIFY(redacted(QJsonDocument(result).toJson()));
  app.downloads.payloads[url] = package;
  install = tools(app)["manage_runtime"].preview(request);
  QVERIFY(install);
  result = applyPlan(*install);
  QCOMPARE(result["status"].toString(), "applied");
  QVERIFY(result["registered"].toBool() && !result["reused"].toBool());
  auto home = QDir(config(app.game)["selectedJvm"].toString());
  QVERIFY(home.isAbsolute());
  QCOMPARE(QFileInfo(home.absolutePath()).absolutePath(),
           zml::java::runtimeRoot(app.context).absolutePath());
  QCOMPARE(app.context.jvmList.first().path, home);
  std::atomic_bool cancel{false};
  QVERIFY(zml::java::verifyInstalled(home, *target, cancel));
  QCOMPARE(app.context.settings.preferredJava, preferred);
  QCOMPARE(read(otherPath(app)), other);
  QCOMPARE(tools(app)["check_java"].invoke({})["matchedMajor"].toInt(), 21);
  auto status = query(tools(app)["version_status"]);
  QVERIFY(status["completed"].toBool() &&
          redacted(QJsonDocument(status).toJson()));
  QCOMPARE(query(tools(app, "Other")["version_status"])["status"].toString(),
           "no_recent_operation");
  install = tools(app)["manage_runtime"].preview(request);
  QVERIFY(install);
  result = applyPlan(*install);
  QVERIFY(result["reused"].toBool());
  QCOMPARE(app.downloads.attempts.count(url), 2);
}

inline void repair(Scenario &app) {
  QVERIFY(seed(app) && damage(app));
  const auto original = app.downloads.payloads[clientUrl];
  const auto before = config(app.game);
  const auto other = read(otherPath(app));
  const QJsonObject args{{"action", "repair"}};
  const auto t = tools(app);
  auto summary = t["version_options"].invoke(args);
  QCOMPARE(summary["missingOrInvalid"].toInt(), 1);
  QVERIFY(summary["canRepair"].toBool() && summary["previewOnly"].toBool());
  QVERIFY(redacted(QJsonDocument(summary).toJson()));
  auto plan = t["manage_version"].preview(args);
  QVERIFY(plan && redacted(plan->details.toUtf8()));
  QVERIFY(app.downloads.attempts.isEmpty());
  app.downloads.payloads[clientUrl] = "not the client";
  auto result = applyPlan(*plan);
  QCOMPARE(result["status"].toString(), "failed");
  QCOMPARE(read(jarPath(app)), QByteArray("invalid"));
  app.downloads.payloads[clientUrl] = original;
  plan = t["manage_version"].preview(args);
  QVERIFY(plan);
  result = applyPlan(*plan);
  QCOMPARE(result["status"].toString(), "applied");
  QCOMPARE(result["invalidBefore"].toInt(), 1);
  QCOMPARE(result["missingOrInvalid"].toInt(-1), 0);
  QCOMPARE(app.downloads.attempts, QStringList({clientUrl, clientUrl}));
  QCOMPARE(read(jarPath(app)), original);
  QCOMPARE(read(otherPath(app)), other);
  QCOMPARE(config(app.game), before);
  QVERIFY(!t["manage_version"].preview(args));
  QCOMPARE(query(tools(app)["version_status"])["status"].toString(), "applied");

  // 不跟随本地 JSON 中的任意来源或隐式跨实例目标。
  for (const auto &url :
       QStringList{"http://piston-data.mojang.com/file",
                   "https://example.invalid/client",
                   "https://piston-data.mojang.com/file?private=123",
                   "https://piston-data.mojang.com:8443/file"}) {
    QVERIFY(damage(app, url));
    const auto test = tools(app);
    const auto check = test["version_options"].invoke(args);
    QVERIFY(!check["canRepair"].toBool());
    QVERIFY(!test["manage_version"].preview(args));
    QVERIFY(write(jarPath(app), original));
  }
  QVERIFY(damage(app));
  const auto metadata = jarPath(app).chopped(4) + ".json";
  auto child = QJsonDocument::fromJson(read(metadata)).object();
  child["jar"] = "base";
  QVERIFY(write(metadata, QJsonDocument(child).toJson()));
  rescan(app);
  QVERIFY(!tools(app)["manage_version"].preview(args));
  QCOMPARE(app.downloads.attempts.size(), 2);
}

inline void install(Scenario &app) {
  QVERIFY(seed(app));
  catalog(app);
  auto t = tools(app);
  const auto initial = config(app.game);
  const auto other = read(otherPath(app));
  const auto &catalogue = t["version_catalog"];
  QVERIFY(catalogue.gate && catalogue.gate(findFabric));
  QVERIFY(query(catalogue, {{"minecraft", "../other"}}).contains("error"));
  QVERIFY(query(catalogue, {{"loader", "fabric"}, {"channel", "old_beta"}})
              .contains("error"));
  QVERIFY(query(catalogue, {{"loader", "vanilla"}, {"loaderVersion", "123"}})
              .contains("error"));
  QVERIFY(app.downloads.attempts.isEmpty());
  auto vanilla = query(catalogue);
  QCOMPARE(vanilla["total"].toInt(), 1);
  QVERIFY(redacted(QJsonDocument(vanilla).toJson()));
  auto compatible = query(catalogue, findFabric);
  QCOMPARE(compatible["total"].toInt(), 1);
  const auto installRef =
      row(compatible, "minecraft", "1.21.4").value("installRef");
  QVERIFY(!installRef.toString().isEmpty());
  const QJsonObject args{{"action", "install"}, {"installRef", installRef}};
  QVERIFY(!tools(app, "Other")["manage_version"].preview(args));
  QVERIFY(!t["manage_version"].preview(
      {{"action", "install"}, {"url", metadataUrl}}));
  QVERIFY(!t["manage_version"].preview({{"action", "install"},
                                        {"installRef", installRef},
                                        {"approved", "yes"}}));
  auto plan = t["manage_version"].preview(args);
  QVERIFY(plan && plan->details.contains("Fabric") &&
          plan->details.contains("1.21.4"));
  QCOMPARE(app.downloads.attempts.size(), 3);
  const auto valid = app.downloads.payloads[fabricUrl];
  app.downloads.payloads[fabricUrl] =
      R"({"intermediary":[{"version":"1.21.4"}],"loader":[{"version":"0.17.1"}]})";
  QCOMPARE(applyPlan(*plan)["status"].toString(), "failed");
  QVERIFY(!app.downloads.attempts.contains(metadataUrl));
  QCOMPARE(config(app.game), initial);
  app.downloads.payloads[fabricUrl] = valid;
  plan = t["manage_version"].preview(args);
  QVERIFY(plan);
  auto result = applyPlan(*plan);
  QVERIFY2(result["status"] == "applied",
           qPrintable(QJsonDocument(result).toJson()));
  QCOMPARE(result["requiredMajor"].toInt(), 21);
  QVERIFY(result["verifiedDependencies"].toBool());
  QVERIFY(!result["javaSelectionChanged"].toBool(true));
  QVERIFY(redacted(QJsonDocument(result).toJson()));
  QCOMPARE(config(app.game)["minecraftVersion"].toString(), "1.21.4");
  QCOMPARE(config(app.game)["fabricVersion"].toString(), "0.16.0");
  QCOMPARE(config(app.game)["unknownSetting"], initial["unknownSetting"]);
  QCOMPARE(read(otherPath(app)), other);
  QCOMPARE(read(app.game.filePath("saves/World/level.dat")), "my-world");
  QVERIFY(app.downloads.attempts.contains(fabricJar));
  auto after = tools(app);
  const auto installed =
      after["version_options"].invoke({{"action", "installed"}});
  QVERIFY(row(installed, "minecraft", "1.21.4")["current"].toBool());
  auto ref = row(installed, "minecraft", "1.21.1").value("versionRef");
  const auto downloads = app.downloads.attempts;
  auto change = after["manage_version"].preview(
      {{"action", "switch"}, {"versionRef", ref}});
  QVERIFY(change && change->details.contains("Java 17"));
  const auto switched = applyPlan(*change);
  QCOMPARE(switched["status"].toString(), "applied");
  QVERIFY(!switched["verifiedDependencies"].toBool(true));
  QCOMPARE(config(app.game)["minecraftVersion"].toString(), "1.21.1");
  QCOMPARE(config(app.game)["fabricVersion"].toString(), QString{});
  QCOMPARE(app.downloads.attempts, downloads);
  QCOMPARE(read(otherPath(app)), other);
}

inline void safety(Scenario &app) {
  QVERIFY(seed(app));
  const auto t = tools(app);
  const auto &runtime = t["manage_runtime"];
  const auto jvm = app.game.filePath("zml/jvmArgs.json");
  const auto before = read(jvm);
  const QJsonObject arg{{"action", "jvm"}, {"maximumMiB", 3072}};
  auto plan = runtime.preview(arg);
  QVERIFY(plan);
  {
    QLockFile lock(app.game.filePath("zml/cloud-sync.lock"));
    QVERIFY(lock.tryLock(0));
    QCOMPARE(applyPlan(*plan)["status"].toString(), "failed");
  }
  plan = runtime.preview(arg);
  QVERIFY(plan);
  {
    auto held = InstanceModLock::acquire(app.game);
    QVERIFY(held);
    QCOMPARE(applyPlan(*plan)["status"].toString(), "failed");
  }
  QCOMPARE(read(jvm), before);
  std::stop_source canceled;
  canceled.request_stop();
  QVERIFY(!runtime.preview(arg, canceled.get_token()));
  plan = runtime.preview(arg);
  QVERIFY(plan);
  QCOMPARE(applyPlan(*plan, canceled.get_token())["status"].toString(),
           "failed");
  const auto configPath = app.game.filePath("zml/config.json");
  const auto original = read(configPath);
  auto settings = config(app.game);
  settings["unknownSetting"] = "NEW_VALUE";
  QVERIFY(write(configPath, QJsonDocument(settings).toJson()));
  QCOMPARE(applyPlan(*plan)["status"].toString(), "failed");
  QCOMPARE(config(app.game)["unknownSetting"].toString(), "NEW_VALUE");
  QVERIFY(write(configPath, original));
  plan = runtime.preview(arg);
  QVERIFY(plan && write(jvm, before + " "));
  QCOMPARE(applyPlan(*plan)["status"].toString(), "failed");
  QCOMPARE(read(jvm), before + " ");
  QVERIFY(write(jvm, before));
  plan = runtime.preview(arg);
  QVERIFY(plan);
  const auto id = app.game.filePath("zml/instance-id.json");
  QVERIFY(write(
      id,
      R"({"format":"zml-instance-identity","version":1,"id":"1234567890abcdef1234567890abcdef"})"));
  QCOMPARE(applyPlan(*plan)["status"].toString(), "failed");
  auto javaRef =
      row(t["version_options"].invoke({}), "major", 21).value("javaRef");
  auto change =
      runtime.preview({{"action", "select_java"}, {"javaRef", javaRef}});
  QVERIFY(change);
  QVERIFY(
      runtimeFixture(app.context.jvmList.at(1).path, 8, app.context.cpuArch));
  QCOMPARE(applyPlan(*change)["status"].toString(), "failed");
  QCOMPARE(read(configPath), original);
  auto ref = row(t["version_options"].invoke({{"action", "installed"}}),
                 "minecraft", "1.21.1")
                 .value("versionRef");
  auto switchPlan =
      t["manage_version"].preview({{"action", "switch"}, {"versionRef", ref}});
  QVERIFY(switchPlan);
  const auto metadata = app.root.dotMinecraftDirectory.filePath(
      "versions/[Managed]1.21.1/[Managed]1.21.1.json");
  QVERIFY(write(metadata, read(metadata) + " "));
  QCOMPARE(applyPlan(*switchPlan)["status"].toString(), "failed");
  QCOMPARE(read(configPath), original);
  plan = runtime.preview(arg);
  QVERIFY(plan);
  const auto moved = app.game.filePath("zml/original.json");
  QVERIFY(QFile::rename(jvm, moved));
  QVERIFY(createHardLink(QFileInfo(moved).filesystemFilePath(),
                         QFileInfo(jvm).filesystemFilePath()));
  QVERIFY(!runtime.preview(arg));
  QCOMPARE(applyPlan(*plan)["status"].toString(), "failed");
  QCOMPARE(read(moved), before);
#ifndef Q_OS_WIN
  QVERIFY(QFile::rename(jvm, jvm + ".hard"));
  QVERIFY(QFile::link(moved, jvm));
  QVERIFY(!runtime.preview(arg));
#endif
  QVERIFY(app.downloads.attempts.isEmpty());
}
} // namespace version_test
