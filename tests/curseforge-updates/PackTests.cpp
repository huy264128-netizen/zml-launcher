#include "Scene.hpp"

using namespace cfTest;

class PackTests : public QObject {
  Q_OBJECT
private:
  static QString original(Scene &f) {
    f.addFile(11, 101, "before.jar");
    f.addFile(11, 102, "after.jar");
    return f.archive(manifest("1.0", {pin(11, 101)}),
                     {{"config/test.txt", "first"}});
  }
  static bool associate(Scene &f) {
    const auto file = original(f);
    if (!f.importOriginal(file))
      return false;
    const auto plan = f.packPlan(file, true);
    return plan.executable() && f.applyPlan(plan).isEmpty();
  }
  static QString next(Scene &f) {
    return f.archive(manifest("2.0", {pin(11, 102)}),
                     {{"config/test.txt", "second"}});
  }

private slots:
  void migrationEvidence() {
    Scene f;
    const auto file = original(f);
    auto opened = PackImport::open(file, f.t.root);
    QVERIFY(opened && !verifiedCurseForgeReleases(*opened->pack));
    f.addFile(12, 201, "shader.zip", {}, 6552);
    const auto pack =
        f.linkedPack(f.archive(manifest("2", {pin(11, 102), pin(12, 201)})));
    QVERIFY(pack);
    const auto verify = [pack] {
      return worker([pack] { return verifiedCurseForgeReleases(*pack); });
    };
    const auto infos = verify();
    QVERIFY2(infos, qPrintable(infos ? QString{} : infos.error()));
    QCOMPARE(infos->size(), 2);
    QCOMPARE(infos->first().project.ref.projectId, "11");
    QCOMPARE(infos->last().project.kind, ResourceKind::ShaderPack);
    for (const auto &info : *infos) {
      QCOMPARE(info.project.ref.sourceId, "curseforge");
      QCOMPARE(info.releases.size(), 1);
      QVERIFY(info.nextCursor.isEmpty());
      QCOMPARE(info.releases.first().files.first().urls.size(), 1);
    }
    f.mods[11]["allowModDistribution"] = false;
    QVERIFY(!verify());
    f.mods[11]["allowModDistribution"] = true;
    pack->spec.fabricVersion.clear();
    pack->spec.forgeVersion = "52.0.1";
    QVERIFY(!verify());
    pack->spec = f.t.spec;
    const auto local = pack->game.filePath("mods/after.jar");
    QVERIFY(QFile::remove(local));
    QVERIFY(fixture::write(local, QByteArray(f.bytes.value(102).size(), 'z')));
    QVERIFY(!verify());
    QVERIFY(!f.t.instance.exists("mods/after.jar"));
    QVERIFY(f.downloads.requests.isEmpty());
  }

  void legacyImportAndAssociation() {
    Scene f;
    const auto file = original(f);
    QVERIFY(f.importOriginal(file));
    QVERIFY(!f.t.instance.exists("zml/modpack.json"));
    const auto index = f.read("zml/mods.json");
    const auto records = f.t.index.records();
    const auto unlinked = f.packPlan(next(f));
    QVERIFY(!unlinked.executable() && unlinked.preview().contains("关联"));
    const auto wrong = f.packPlan(next(f), true);
    QVERIFY(!wrong.executable());
    const auto plan = f.packPlan(file, true);
    QVERIFY2(plan.executable(), qPrintable(plan.preview()));
    QVERIFY(plan.preview().contains("只写来源"));
    QVERIFY(!f.t.instance.exists("zml/modpack.json"));
    QCOMPARE(f.applyPlan(plan), QString{});
    QCOMPARE(f.read("zml/mods.json"), index);
    QCOMPARE(f.t.index.records(), records);
    QCOMPARE(f.read("mods/before.jar"), f.bytes.value(101));
    QVERIFY(f.downloads.requests.isEmpty());
    const auto data = f.read("zml/modpack.json");
    QVERIFY(!data.contains("mock-token") && !data.contains("https://"));
    QVERIFY(!data.contains(f.temp.path().toUtf8()));
    const auto meta = QJsonDocument::fromJson(data).object();
    QCOMPARE(meta["source"].toString(), "curseforge");
    QCOMPARE(meta["dependencies"].toObject()["fabric-loader"].toString(),
             "0.16");
    const auto files = meta["files"].toObject();
    QCOMPARE(files["mods/before.jar"].toObject()["releaseId"].toString(),
             "101");
    QCOMPARE(files["config/test.txt"].toObject()["sha512"].toString(),
             fixture::hash("first"));
    QVERIFY(!f.packPlan(file, true).executable());
    QVERIFY(!f.packPlan(file).executable());
    const auto catalog = f.check();
    QVERIFY(catalog.errors.isEmpty() && catalog.projects.isEmpty());
    QVERIFY(catalog.notes.join(" ").contains("固定"));
    QVERIFY(!f.plan(catalog, {{"before.jar", "102"}}).executable());
    QVERIFY(CurseForgeSource::setSessionKey({}));
    QCOMPARE(f.applyPlan(planUndo(f.t)), QString{});
    QVERIFY(!f.t.instance.exists("zml/modpack.json"));
    QCOMPARE(f.read("zml/mods.json"), index);
    QCOMPARE(f.read("config/test.txt"), QByteArray("first"));
  }

  void updateAndUndo() {
    Scene f;
    f.addFile(11, 101, "before.jar");
    f.addFile(12, 201, "old.zip", {}, 12);
    f.addFile(11, 102, "after.jar", {dep(13)});
    f.addFile(13, 301, "helper.jar");
    f.addFile(14, 401, "shader.zip", {}, 6552);
    const auto pack1 = f.archive(manifest("1", {pin(11, 101), pin(12, 201)}),
                                 {{"config/edit.txt", "initial"},
                                  {"config/delete.txt", "initial"},
                                  {"config/common.txt", "old"},
                                  {"config/remove.txt", "retired"},
                                  {"saves/demo/level.dat", "original world"}});
    const auto pack2 =
        f.archive(manifest("2", {pin(11, 102), pin(13, 301), pin(14, 401)}),
                  {{"config/edit.txt", "upgrade"},
                   {"config/delete.txt", "upgrade"},
                   {"config/common.txt", "new"},
                   {"config/add.txt", "added"},
                   {"saves/demo/level.dat", "never publish"}});
    QVERIFY(f.importOriginal(pack1));
    QCOMPARE(f.applyPlan(f.packPlan(pack1, true)), QString{});
    const auto baseline = f.read("zml/modpack.json");
    const auto index = f.read("zml/mods.json");
    QVERIFY(fixture::write(f.path("config/edit.txt"), "my edit"));
    QVERIFY(QFile::remove(f.path("config/delete.txt")));
    QVERIFY(fixture::write(f.path("config/private.txt"), "mine"));
    const auto plan = f.packPlan(pack2);
    QVERIFY2(plan.executable(), qPrintable(plan.preview()));
    QVERIFY(plan.preview().contains("101 → 102"));
    QVERIFY(plan.preview().contains("保留本地修改"));
    QVERIFY(plan.preview().contains("移除 · resourcepacks/old.zip"));
    QVERIFY(plan.preview().contains("跳过更新范围外"));
    QCOMPARE(f.read("zml/modpack.json"), baseline);
    QVERIFY(f.downloads.requests.isEmpty());
    QCOMPARE(f.applyPlan(plan), QString{});
    QCOMPARE(f.tasks, 3);
    QCOMPARE(f.read("mods/after.jar"), f.bytes.value(102));
    QCOMPARE(f.read("mods/helper.jar"), f.bytes.value(301));
    QCOMPARE(f.read("shaderpacks/shader.zip"), f.bytes.value(401));
    QVERIFY(!f.t.instance.exists("mods/before.jar"));
    QVERIFY(!f.t.instance.exists("resourcepacks/old.zip"));
    QCOMPARE(f.read("config/edit.txt"), QByteArray("my edit"));
    QCOMPARE(f.read("config/private.txt"), QByteArray("mine"));
    QVERIFY(!f.t.instance.exists("config/delete.txt"));
    QCOMPARE(f.read("config/common.txt"), QByteArray("new"));
    QCOMPARE(f.read("config/add.txt"), QByteArray("added"));
    QVERIFY(!f.t.instance.exists("config/remove.txt"));
    QCOMPARE(f.read("saves/demo/level.dat"), QByteArray("original world"));
    QCOMPARE(f.t.index.findByProject("curseforge", "11").first().releaseId,
             "102");
    QCOMPARE(f.t.index.findByProject("curseforge", "13").first().releaseId,
             "301");
    QVERIFY(!f.read("zml/modpack.json").contains("https://"));
    const auto stored =
        QJsonDocument::fromJson(f.read("zml/modpack.json")).object();
    QCOMPARE(stored["version"].toString(), "2");
    QVERIFY(!stored["files"].toObject().contains("saves/demo/level.dat"));
    const auto count = f.api.received.size();
    QVERIFY(CurseForgeSource::setSessionKey({}));
    QCOMPARE(f.applyPlan(planUndo(f.t)), QString{});
    QCOMPARE(f.api.received.size(), count);
    QCOMPARE(f.read("zml/modpack.json"), baseline);
    QCOMPARE(f.read("zml/mods.json"), index);
    QCOMPARE(f.read("mods/before.jar"), f.bytes.value(101));
    QCOMPARE(f.read("resourcepacks/old.zip"), f.bytes.value(201));
    QCOMPARE(f.read("config/common.txt"), QByteArray("old"));
    QCOMPARE(f.read("config/remove.txt"), QByteArray("retired"));
    QCOMPARE(f.read("config/edit.txt"), QByteArray("my edit"));
    QVERIFY(!f.t.instance.exists("config/add.txt"));
    QVERIFY(!f.t.instance.exists("config/delete.txt"));
    QVERIFY(!f.t.instance.exists("mods/after.jar"));
    QVERIFY(!f.t.instance.exists("shaderpacks/shader.zip"));
    QVERIFY(!executable(planUndo(f.t)));
  }

  void optionalFilesAndDependencyChecks() {
    Scene f;
    QVERIFY(associate(f));
    f.addFile(12, 201, "optional.jar");
    f.addFile(12, 202, "optional-upgrade.jar");
    const auto json =
        f.archive(manifest("2", {pin(11, 102), pin(12, 201, false)}), {}, true);
    auto plan = f.packPlan(json);
    QVERIFY2(plan.executable(), qPrintable(plan.preview()));
    QVERIFY(plan.preview().contains("跳过未选择的可选项目"));
    QVERIFY(!plan.preview().contains("optional.jar"));
    QVERIFY(plan.preview().contains("保留原有覆盖文件"));
    f.files[102]["dependencies"] = QJsonArray{dep(12)};
    plan = f.packPlan(json);
    QVERIFY(!plan.executable() && plan.preview().contains("缺少必需"));
    f.files[102]["dependencies"] = QJsonArray{dep(12, 5)};
    plan = f.packPlan(json, false, OptionalFiles::IncludeAll);
    QVERIFY(!plan.executable() && plan.preview().contains("不兼容"));
    f.files[102]["dependencies"] = QJsonArray{dep(12, 4)};
    QVERIFY(!f.packPlan(json, false, OptionalFiles::IncludeAll).executable());
    f.files[102]["dependencies"] = QJsonArray{dep(12)};
    plan = f.packPlan(json, false, OptionalFiles::IncludeAll);
    QVERIFY2(plan.executable(), qPrintable(plan.preview()));
    QVERIFY(plan.preview().contains("optional.jar"));
    QCOMPARE(f.applyPlan(plan), QString{});
    QCOMPARE(f.read("config/test.txt"), QByteArray("first"));
    QCOMPARE(f.read("mods/optional.jar"), f.bytes.value(201));
    const auto later =
        f.archive(manifest("3", {pin(11, 102), pin(12, 202, false)}),
                  {{"config/test.txt", "third"}});
    plan = f.packPlan(later);
    QVERIFY2(plan.executable(), qPrintable(plan.preview()));
    QVERIFY(plan.preview().contains("optional-upgrade.jar"));
    QCOMPARE(f.applyPlan(plan), QString{});
    QCOMPARE(f.read("config/test.txt"), QByteArray("third"));
    QCOMPARE(f.read("mods/optional-upgrade.jar"), f.bytes.value(202));
    QVERIFY(!f.t.instance.exists("mods/optional.jar"));
  }

  void legacyOptionalResources() {
    Scene f;
    f.addFile(11, 101, "before.jar");
    f.addFile(12, 201, "pack.zip", {}, 12);
    f.addFile(12, 202, "pack-v2.zip", {}, 12);
    const auto origin =
        f.archive(manifest("1", {pin(11, 101), pin(12, 201, false)}));
    QVERIFY(f.importOriginal(origin, true));
    const auto automatic = f.packPlan(origin, true);
    QVERIFY2(automatic.executable(), qPrintable(automatic.preview()));
    QVERIFY(automatic.preview().contains("包含全部可选项"));
    const auto include = f.packPlan(origin, true, OptionalFiles::IncludeAll);
    QVERIFY2(include.executable(), qPrintable(include.preview()));
    QCOMPARE(f.applyPlan(include), QString{});
    QVERIFY(f.read("zml/modpack.json").contains("resourcepacks/pack.zip"));
    const auto update = f.packPlan(
        f.archive(manifest("2", {pin(11, 101), pin(12, 202, false)})));
    QVERIFY2(update.executable(), qPrintable(update.preview()));
    QCOMPARE(f.applyPlan(update), QString{});
    QCOMPARE(f.read("resourcepacks/pack-v2.zip"), f.bytes.value(202));
    QVERIFY(!f.t.instance.exists("resourcepacks/pack.zip"));
    QCOMPARE(f.applyPlan(planUndo(f.t)), QString{});
    QCOMPARE(f.read("resourcepacks/pack.zip"), f.bytes.value(201));
    QVERIFY(!f.t.instance.exists("resourcepacks/pack-v2.zip"));
  }

  void unrecordedConflicts() {
    Scene f;
    QVERIFY(associate(f));
    f.addFile(22, 301, "other.jar");
    f.files[102]["dependencies"] = QJsonArray{dep(22, 5)};
    const auto file = next(f);
    const auto local = f.path("mods/renamed.jar");
    QVERIFY(fixture::write(local, f.bytes.value(301)));
    f.t.index.rebuild();
    f.t.index.ready().waitForFinished();
    const auto rejected = f.packPlan(file);
    QVERIFY2(!rejected.executable() && rejected.preview().contains("不兼容") &&
                 rejected.preview().contains("renamed.jar"),
             qPrintable(rejected.preview()));
    f.mods[22]["allowModDistribution"] = false;
    QVERIFY(f.packPlan(file).preview().contains("分发"));
    f.mods[22]["allowModDistribution"] = true;
    f.files[301]["hashes"] = QJsonArray{};
    QVERIFY(f.packPlan(file).preview().contains("SHA-1"));
    QVERIFY(f.downloads.requests.isEmpty());
    QVERIFY(f.t.index.findByProject("curseforge", "22").isEmpty());
    QCOMPARE(f.read("mods/renamed.jar"), f.bytes.value(301));
    QVERIFY(fixture::write(local, fixture::jar("unrelated", "1")));
    f.t.index.rebuild();
    f.t.index.ready().waitForFinished();
    f.addFile(22, 301, "other.jar");
    const auto allowed = f.packPlan(file);
    QVERIFY2(allowed.executable(), qPrintable(allowed.preview()));
    QCOMPARE(f.applyPlan(allowed), QString{});
    QVERIFY(f.t.instance.exists("mods/renamed.jar"));
    QCOMPARE(f.downloads.requests.size(), 1);
  }

  void packRestrictions() {
    Scene f;
    QVERIFY(associate(f));
    const auto file = next(f);
    const auto plan = f.packPlan(file);
    QVERIFY2(plan.executable(), qPrintable(plan.preview()));
    const auto before = f.read("zml/modpack.json");
    const auto original = f.files.value(102);
    f.mods[11]["allowModDistribution"] = false;
    QVERIFY(f.packPlan(file).preview().contains("分发"));
    QVERIFY(f.applyPlan(plan).contains("分发"));
    f.mods[11]["allowModDistribution"] = true;
    f.files[102]["downloadUrl"] = QJsonValue::Null;
    QVERIFY(f.packPlan(file).preview().contains("直链"));
    QVERIFY(f.applyPlan(plan).contains("直链"));
    f.files[102] = original;
    f.files[102]["gameVersions"] = QJsonArray{"1.21", "Forge"};
    QVERIFY(f.packPlan(file).preview().contains("加载器"));
    f.files[102] = original;
    f.files[102]["isEarlyAccessContent"] = true;
    QVERIFY(!f.packPlan(file).executable());
    f.files[102] = original;
    f.files[102]["hashes"] = QJsonArray{};
    QVERIFY(!f.packPlan(file).executable());
    f.files[102] = original;
    f.files[102]["modId"] = 99;
    QVERIFY(!f.packPlan(file).executable());
    f.files[102] = original;
    f.mods[11]["classId"] = 12;
    QVERIFY(!f.packPlan(file).executable());
    f.mods[11]["classId"] = 6;
    QVERIFY(CurseForgeSource::setSessionKey({}));
    const auto received = f.api.received.size();
    QVERIFY(f.packPlan(file).preview().contains("API Key"));
    QCOMPARE(f.api.received.size(), received);
    QVERIFY(f.downloads.requests.isEmpty());
    QCOMPARE(f.read("zml/modpack.json"), before);
    QCOMPARE(f.read("mods/before.jar"), f.bytes.value(101));
  }

  void collisionsAndRuntime() {
    Scene f;
    QVERIFY(associate(f));
    const auto baseline = f.read("zml/modpack.json");
    const auto count = f.api.received.size();
    auto data = manifest("2", {pin(11, 102)});
    auto different = data;
    different["name"] = "Other";
    QVERIFY(!f.packPlan(f.archive(different)).executable());
    different = data;
    different["minecraft"] =
        QJsonObject{{"version", "1.22"}, {"modLoaders", QJsonArray{}}};
    QVERIFY(f.packPlan(f.archive(different)).preview().contains("迁移"));
    different["minecraft"] = QJsonObject{
        {"version", "1.21"},
        {"modLoaders", QJsonArray{QJsonObject{{"id", "fabric-0.17"}}}}};
    QVERIFY(!f.packPlan(f.archive(different)).executable());
    QVERIFY(!f.packPlan(f.archive(manifest("2", {pin(11, 102), pin(11, 103)})))
                 .executable());
    QVERIFY(!f.packPlan(f.archive(manifest("2", {pin(12, 201)}))).executable());
    QVERIFY(
        !f.packPlan(f.archive(data, {{"../outside", "blocked"}})).executable());
    QVERIFY(!f.packPlan(f.archive(data, {{"zml/config.json", "blocked"}}))
                 .executable());
    QVERIFY(!f.packPlan(f.archive(data, {{"mods/bypass.jar", "blocked"}}))
                 .executable());
    QVERIFY(!f.packPlan(f.archive(data, {{"config/extra.JAR", "blocked"}}))
                 .executable());
    QVERIFY(!f.packPlan(
                  f.archive(data, {{"shaderpacks/local/file.fsh", "blocked"}}))
                 .executable());
    different = data;
    different["version"] = QStringLiteral("v2\u202EHidden");
    QVERIFY(!f.packPlan(f.archive(different)).executable());
    QCOMPARE(f.api.received.size(), count);
    f.addFile(12, 201, "AFTER.jar");
    QVERIFY(!f.packPlan(f.archive(manifest("2", {pin(11, 102), pin(12, 201)})))
                 .executable());
    const auto file = next(f);
    QVERIFY(fixture::write(f.path("mods/after.jar"), "occupied"));
    QVERIFY(f.packPlan(file).preview().contains("占用"));
    QVERIFY(QFile::remove(f.path("mods/after.jar")));
    QVERIFY(fixture::write(f.path("zml/disabled-mods/after.jar"), "disabled"));
    QVERIFY(f.packPlan(file).preview().contains("禁用"));
    QVERIFY(QFile::remove(f.path("zml/disabled-mods/after.jar")));
#ifdef Q_OS_UNIX
    const auto outside = f.temp.filePath("outside");
    QVERIFY(QDir().mkdir(outside));
    QVERIFY(QFile::link(outside, f.path("config/redirect")));
    QVERIFY(!f.packPlan(f.archive(data, {{"config/redirect/file", "blocked"}}))
                 .executable());
    QVERIFY(!QFile::exists(outside + "/file"));
#endif
    QVERIFY(f.downloads.requests.isEmpty());
    QCOMPARE(f.read("zml/modpack.json"), baseline);
    QCOMPARE(f.read("config/test.txt"), QByteArray("first"));
  }

  void packRollback() {
    Scene f(true);
    QVERIFY(associate(f));
    const auto file = next(f);
    const auto plan = f.packPlan(file);
    QVERIFY2(plan.executable(), qPrintable(plan.preview()));
    const auto receipt = f.read("zml/last-mod-update.json");
    const auto source = f.read("zml/modpack.json");
    const auto index = f.t.index.records();
    const auto unchanged = [&] {
      return f.read("zml/modpack.json") == source &&
             f.read("zml/last-mod-update.json") == receipt &&
             f.read("config/test.txt") == "first" &&
             f.read("mods/before.jar") == f.bytes.value(101) &&
             !f.t.instance.exists("mods/after.jar") &&
             f.t.index.records() == index && executable(planUndo(f.t));
    };
    auto stop = std::make_shared<std::atomic_bool>(true);
    QVERIFY(!planCurseForgePack(f.t, file, OptionalFiles::KeepInstalled, stop)
                 .executable());
    QVERIFY(f.applyPlan(plan, stop).contains("取消"));
    QVERIFY(unchanged());
    f.downloads.payloads.remove(f.url(102));
    QVERIFY(f.applyPlan(plan).contains("下载失败"));
    QVERIFY(unchanged());
    f.downloads.payloads[f.url(102)] =
        QByteArray(f.bytes.value(102).size(), 'x');
    QVERIFY(!f.applyPlan(plan).isEmpty());
    QVERIFY(unchanged());
    f.downloads.payloads[f.url(102)] = f.bytes.value(102);
    const auto config = f.path("zml/custom.json");
    QVERIFY(QFile::rename(config, config + ".before"));
    QVERIFY(QDir().mkdir(config));
    const auto error = f.applyPlan(plan);
    QVERIFY2(error.contains("索引"), qPrintable(error));
    QVERIFY(unchanged());
    QVERIFY(QDir().rmdir(config));
    QVERIFY(QFile::rename(config + ".before", config));
    QCOMPARE(f.applyPlan(plan), QString{});
    QCOMPARE(f.read("config/test.txt"), QByteArray("second"));
    QVERIFY(fixture::write(f.path("config/test.txt"), "changed later"));
    QVERIFY(!executable(planUndo(f.t)));
    QVERIFY(!f.applyPlan(plan).isEmpty());
  }

  void staleAndUnrecorded() {
    Scene f;
    const auto originalFile = original(f);
    QVERIFY(fixture::write(f.path("mods/before.jar"), f.bytes.value(101)));
    f.t.index.rebuild();
    f.t.index.ready().waitForFinished();
    const auto unknown = f.packPlan(originalFile, true);
    QVERIFY(!unknown.executable() && unknown.preview().contains("未记录"));
    QVERIFY(QFile::remove(f.path("mods/before.jar")));
    QVERIFY(f.installFile(101));
    QVERIFY(fixture::write(f.path("config/test.txt"), "first"));
    QCOMPARE(f.applyPlan(f.packPlan(originalFile, true)), QString{});
    const auto file = next(f);
    const auto baseline = f.read("zml/modpack.json");
    const auto plan = f.packPlan(file);
    QVERIFY2(plan.executable(), qPrintable(plan.preview()));
    QVERIFY(fixture::write(f.path("zml/modpack.json"), baseline + " "));
    QVERIFY(!f.applyPlan(plan).isEmpty());
    QVERIFY(f.downloads.requests.isEmpty());
    QCOMPARE(f.read("mods/before.jar"), f.bytes.value(101));
    auto broken = QJsonDocument::fromJson(baseline).object();
    auto bad = broken["files"].toObject();
    bad["../bad"] = bad["mods/before.jar"];
    broken["files"] = bad;
    QVERIFY(fixture::write(f.path("zml/modpack.json"),
                           QJsonDocument(broken).toJson()));
    QVERIFY(!f.packPlan(file).executable());
    QVERIFY(!f.check().errors.isEmpty());
    QVERIFY(fixture::write(f.path("zml/modpack.json"), baseline));
    QVERIFY(fixture::write(f.path("config/test.txt"), "edited after preview"));
    QVERIFY(!f.applyPlan(plan).isEmpty());
    QCOMPARE(f.read("config/test.txt"), QByteArray("edited after preview"));
    QVERIFY(!f.t.instance.exists("mods/after.jar"));
  }

  void batchAndManagedDependencies() {
    Scene f;
    QVERIFY(associate(f));
    f.addFile(22, 701, "standalone.jar", {dep(11)});
    f.addFile(22, 702, "updated.jar", {dep(11)});
    QVERIFY(f.installFile(701));
    const auto catalog = f.check();
    QCOMPARE(catalog.projects.size(), 1);
    QCOMPARE(catalog.projects.first().project.projectId, "22");
    auto mods = f.plan(catalog, {{"standalone.jar", "702"}});
    QVERIFY2(mods.executable(), qPrintable(mods.preview()));
    QVERIFY(!mods.preview().contains("新增必需前置"));
    f.files[702]["dependencies"] = QJsonArray{dep(11, 5)};
    QVERIFY(!f.plan(f.check(), {{"standalone.jar", "702"}}).executable());
    QJsonArray selected{pin(11, 102)};
    for (int i = 0; i < 50; ++i) {
      f.addFile(1000 + i, 2000 + i, QString("art-%1.zip").arg(i), {}, 12);
      selected.append(pin(1000 + i, 2000 + i));
    }
    f.api.received.clear();
    const auto group = f.packPlan(f.archive(manifest("bulk", selected)));
    QVERIFY2(group.executable(), qPrintable(group.preview()));
    QCOMPARE(f.api.received.size(), 4);
    QCOMPARE(f.api.received.first().body["fileIds"].toArray().size(), 50);
    QCOMPARE(f.api.received.at(2).body["fileIds"].toArray().size(), 2);
    QVERIFY(group.preview().contains("art-49.zip"));
    QVERIFY(f.downloads.requests.isEmpty());
    f.mods[1049]["allowModDistribution"] = false;
    QVERIFY(f.applyPlan(group).contains("分发"));
    QVERIFY(f.downloads.requests.isEmpty());
    QCOMPARE(f.read("mods/before.jar"), f.bytes.value(101));
  }

  void missingFixedProjectAndDisabledResource() {
    Scene f;
    QVERIFY(associate(f));
    f.addFile(33, 501, "extra.jar");
    f.addFile(33, 502, "extra-next.jar", {dep(11)});
    QVERIFY(f.installFile(501));
    f.addFile(44, 601, "texture.zip", {}, 12);
    const auto pack =
        f.packPlan(f.archive(manifest("2", {pin(11, 102), pin(44, 601)})));
    QVERIFY2(pack.executable(), qPrintable(pack.preview()));
    QVERIFY(fixture::write(
        f.path("zml/disabled-resources/resourcepacks/texture.zip"), "hold"));
    QVERIFY(f.applyPlan(pack).contains("禁用"));
    QVERIFY(QFile::remove(f.path("mods/before.jar")));
    const auto catalog = f.check();
    QCOMPARE(catalog.projects.size(), 1);
    const auto plan = f.plan(catalog, {{"extra.jar", "502"}});
    QVERIFY2(!plan.executable() && plan.preview().contains("固定"),
             qPrintable(plan.preview()));
    QVERIFY(f.downloads.requests.isEmpty());
    QVERIFY(!f.t.instance.exists("mods/after.jar"));
  }
};

QTEST_MAIN(PackTests)
#include "PackTests.moc"
