#include "Fixtures.hpp"
#include "Gui/PackMigrationDialog.hpp"
#include "InstallVersion/PackImport.hpp"
#include "ModUpdate/CurseForgeUpdates.hpp"
#include <QCheckBox>
#include <QLabel>
#include <QLineEdit>
#include <QLockFile>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTabWidget>
#include <QTableView>
#include <QtTest>

// 与安装器测试相同的空上下文，不打开用户配置、账号或 Keychain。
AppContext::AppContext() {}

using namespace fixtures;
using namespace PackMigration;

namespace {
bool contains(const QList<Change> &changes, Kind kind, const QString &item) {
  return std::ranges::any_of(changes, [&](const auto &row) {
    return row.kind == kind && row.item == item;
  });
}
} // namespace

class MigrationTest final : public QObject {
  Q_OBJECT
private slots:
  void previewChanges() {
    Fixture f;
    const auto plan = f.plan();
    const auto view = preview(plan);
    QVERIFY2(executable(plan), qPrintable(view.blockers.join('\n')));
    QCOMPARE(view.target.minecraftVersion, "1.21.1");
    QCOMPARE(view.target.fabricVersion, "0.16.0");
    QCOMPARE(view.target.forgeVersion, "");
    QVERIFY(contains(view.dependencies, Kind::Replaced, "Minecraft"));
    QVERIFY(contains(view.dependencies, Kind::Removed, "Forge"));
    QVERIFY(contains(view.dependencies, Kind::Added, "Fabric"));
    QVERIFY(contains(view.files, Kind::Added, "mods/new.jar"));
    QVERIFY(contains(view.files, Kind::Replaced, "mods/same.jar"));
    QVERIFY(contains(view.files, Kind::Removed, "mods/old.jar"));
    QVERIFY(contains(view.files, Kind::Omitted, "mods/local.jar"));
    QVERIFY(contains(view.files, Kind::Kept, "config/tuned.toml"));
    QVERIFY(contains(view.files, Kind::Kept, "config/deleted.json"));
    QCOMPARE(view.downloadBytes, f.mod.size());
    QCOMPARE(view.saveFiles, 2);
    QVERIFY(!view.warnings.isEmpty());
    QVERIFY(!f.target.exists());
    QVERIFY(!f.root.exists(".modlib"));
    QVERIFY(!f.root.exists("zml/snapshots"));
    QVERIFY(f.downloads.requested.isEmpty());
  }

  void managedInstallAndReuse_data() {
    QTest::addColumn<bool>("collision");
    QTest::newRow("default") << false;
    QTest::newRow("pending-instance") << true;
  }

  void managedInstallAndReuse() {
    QFETCH(bool, collision);
    Fixture f;
    if (collision)
      f.target = QDir(f.root.filePath("instances/" + f.canonical));
    const auto expectedName = collision ? f.canonical + "-2" : f.canonical;
    f.provideRuntime();
    const auto installed = f.run(f.plan());
    QVERIFY2(installed, qPrintable(installed ? QString{} : installed.error()));
    QVERIFY(!installed->reused);
    QCOMPARE(installed->managedVersion, expectedName);
    QCOMPARE(installed->javaMajor, 21);
    QVERIFY(f.downloads.requested.contains(f.manifestUrl));
    QVERIFY(f.downloads.requested.contains(f.loaderUrl));
    QVERIFY(f.downloads.requested.contains(f.remote));
    Instance instance(f.context);
    instance.directory = f.target;
    instance.config = f.target.filePath("zml/config.json");
    instance.readConfig();
    const auto required = instance.requiredVersion;
    QCOMPARE(required.fabricVersion, "0.16.0");
    QCOMPARE(required.minecraftVersion, "1.21.1");
    QVERIFY(required.forgeVersion.isEmpty());
    QVERIFY(instance.selectedJvm.isEmpty());
    QVERIFY(instance.selectedOnlineAccount.isEmpty());
    const QDir version(f.root.filePath("versions/" + expectedName));
    QVERIFY(instance.associateVersion(version));
    QVERIFY(instance.usingVersion->canUseForIndependentInstance());
    QCOMPARE(instance.usingVersion->mainClassName(),
             "net.fabricmc.loader.impl.launch.knot.KnotClient");
    const auto check = GameInstaller::checkInstallation(
        f.root, *instance.usingVersion,
        std::make_shared<std::atomic_bool>(false));
    QVERIFY(check);
    QCOMPARE(check->invalid, 0);
    const auto first = f.target.filePath("mods/new.jar");
    f.target = QDir(f.root.filePath("instances/第二个副本"));
    f.downloads.requested.clear();
    f.downloads.content.clear();
    const auto second = f.run(f.plan());
    QVERIFY2(second, qPrintable(second ? QString{} : second.error()));
    QVERIFY(second->reused);
    QCOMPARE(second->managedVersion, expectedName);
    QVERIFY(f.downloads.requested.isEmpty());
    QCOMPARE(version.entryList({"*.json"}, QDir::Files).size(), 1);
    QCOMPARE(QDir(f.root.filePath("versions"))
                 .entryList(QDir::Dirs | QDir::NoDotAndDotDot)
                 .size(),
             1);
    QVERIFY(isSameFile(QFileInfo(first).filesystemFilePath(),
                       QFileInfo(f.target.filePath("mods/new.jar"))
                           .filesystemFilePath()) == true);
  }

  void localDataAndUndo() {
    Fixture f;
    f.cache();
    const auto config = get(f.source.filePath("zml/config.json"));
    const auto sourceManifest = get(f.source.filePath("zml/modpack.json"));
    const auto selection = get(f.root.filePath("zml/instanceSelection.json"));
    const auto result = f.run(f.plan());
    QVERIFY2(result, qPrintable(result ? QString{} : result.error()));
    QCOMPARE(result->managedVersion, "custom-runtime");
    QVERIFY(result->reused);
    QCOMPARE(f.downloads.requested, QStringList{f.remote});
    QCOMPARE(get(f.target.filePath("config/tuned.toml")), "changed");
    QCOMPARE(get(f.target.filePath("config/default.cfg")), "updated");
    QCOMPARE(get(f.target.filePath("config/new.ini")), "new");
    QCOMPARE(get(f.target.filePath("defaultconfigs/custom.json")), "user");
    QCOMPARE(get(f.target.filePath("options.txt")), "personal");
    QCOMPARE(get(f.target.filePath("saves/World/level.dat")), "old-world");
    QCOMPARE(
        get(f.target.filePath("zml/disabled-resources/saves/Other/level.dat")),
        "disabled");
    QCOMPARE(get(f.target.filePath("screenshots/a.png")), "photo");
    QCOMPARE(get(f.target.filePath("mods/new.jar")), f.mod);
    QCOMPARE(get(f.target.filePath("mods/same.jar")),
             f.overrides.value("mods/same.jar"));
    for (const auto *path :
         {"mods/local.jar", "mods/old.jar", "config/deleted.json",
          "config/obsolete.cfg", "config/key.cfg", "servers.dat",
          "scripts/mine.js", "zml/jvmArgs.json", "zml/last-mod-update.json"})
      QVERIFY2(!f.target.exists(path), path);
    for (const auto *file : {"saves/World/level.dat", "config/tuned.toml"})
      QVERIFY(
          isSameFile(QFileInfo(f.source.filePath(file)).filesystemFilePath(),
                     QFileInfo(f.target.filePath(file)).filesystemFilePath()) ==
          false);
    QCOMPARE(get(f.source.filePath("zml/config.json")), config);
    QCOMPARE(get(f.source.filePath("zml/modpack.json")), sourceManifest);
    QCOMPARE(get(f.root.filePath("zml/instanceSelection.json")), selection);
    QVERIFY(f.source.exists("mods/local.jar"));
    QVERIFY(f.source.exists("mods/old.jar"));
    const auto manifest = get(f.target.filePath("zml/modpack.json"));
    QVERIFY(!manifest.contains("https://"));
    QCOMPARE(QJsonDocument::fromJson(manifest).object()["version"].toString(),
             "2.0");
    const auto versions = zml::lifecycle::configurationVersions(f.source);
    QVERIFY(versions && versions->size() == 1);
    QCOMPARE(versions->first().source, zml::lifecycle::SnapshotSource::Update);
    QCOMPARE(versions->first().path, result->configurationVersion);
    const auto diff = zml::lifecycle::compareSnapshots(
        f.source, result->configurationVersion);
    QVERIFY(diff && diff->entries.isEmpty());
    const auto retained = undo(result->undo);
    QVERIFY2(retained, qPrintable(retained ? QString{} : retained.error()));
    QVERIFY(!f.target.exists());
    QVERIFY(retained->startsWith(f.root.filePath("zml/pack-migrations/")));
    QCOMPARE(get(QDir(*retained).filePath("saves/World/level.dat")),
             "old-world");
    QCOMPARE(get(f.source.filePath("zml/config.json")), config);
    QCOMPARE(get(f.root.filePath("zml/instanceSelection.json")), selection);
    QVERIFY(!undo(result->undo));
  }

  void failedTransferAndRetry() {
    Fixture f;
    f.cache();
    const auto plan = f.plan();
    f.downloads.content[f.remote] = QByteArray(f.mod.size(), 'x');
    const auto bad = f.run(plan);
    QVERIFY(!bad);
    QVERIFY(bad.error() != "timeout");
    QVERIFY(!f.target.exists());
    QVERIFY(f.source.exists("mods/old.jar"));
    QVERIFY(!f.root.exists("zml/snapshots"));
    f.downloads.content[f.remote] = f.mod;
    const auto retry = f.run(plan);
    QVERIFY2(retry, qPrintable(retry ? QString{} : retry.error()));
    QCOMPARE(get(f.target.filePath("mods/new.jar")), f.mod);
    const auto world = f.target.filePath("saves/World/level.dat");
    put(world, "new-world");
    const auto refused = undo(retry->undo);
    QVERIFY(!refused);
    QCOMPARE(get(world), "new-world");
    QCOMPARE(get(f.source.filePath("saves/World/level.dat")), "old-world");
  }

  void staleOrLocked() {
    Fixture f;
    f.cache();
    const auto plan = f.plan();
    {
      const auto held = InstanceModLock::acquire(f.source);
      QVERIFY(held);
      QVERIFY(!planModrinth(f.request(), f.archive));
      QVERIFY(!f.run(plan));
    }
    put(f.source.filePath("config/tuned.toml"), "CHANGED");
    const auto stale = f.run(plan);
    QVERIFY(!stale && stale.error().contains("变化"));
    QVERIFY(f.downloads.requested.isEmpty());
    QVERIFY(!f.target.exists());
    const auto next = f.plan();
    const auto failed = f.run(next, [&](const DownloadTaskPtr &) {
      put(f.source.filePath("saves/World/level.dat"), "new-progress");
    });
    QVERIFY(!failed && failed.error().contains("变化"));
    QVERIFY(!f.target.exists());
    QCOMPARE(get(f.source.filePath("saves/World/level.dat")), "new-progress");
    const auto last = f.plan();
    put(f.target.filePath("do-not-replace"), "untouched");
    QVERIFY(!f.run(last));
    QCOMPARE(get(f.target.filePath("do-not-replace")), "untouched");
    QVERIFY(!f.target.exists("zml/config.json"));
  }

  void runtimeFailures() {
    Fixture f;
    const auto plan = f.plan();
    const auto unavailable = f.run(plan);
    QVERIFY(!unavailable && unavailable.error() != "timeout");
    QCOMPARE(f.downloads.requested, QStringList{f.manifestUrl});
    QVERIFY(!f.target.exists());
    QVERIFY(!f.root.exists("zml/snapshots"));
    f.downloads.requested.clear();
    const auto existing = f.cache();
    put(existing.filePath("custom-runtime.jar"), "damaged");
    const auto broken = f.run(plan);
    QVERIFY(!broken && broken.error().contains("修复"));
    QCOMPARE(get(existing.filePath("custom-runtime.jar")), "damaged");
    QVERIFY(f.downloads.requested.isEmpty());
    QVERIFY(!f.target.exists());

    // 原版安装完成后加载器失败。保留已安装的原版，再次迁移不可把它当成目标加载器。
    Fixture partial;
    partial.provideRuntime();
    partial.downloads.content.remove(partial.loaderUrl);
    const auto stopped = partial.run(partial.plan());
    QVERIFY(!stopped && stopped.error() != "timeout");
    QVERIFY(partial.downloads.requested.contains(partial.loaderUrl));
    QVERIFY(!partial.downloads.requested.contains(partial.remote));
    QVERIFY(!partial.target.exists() && !partial.root.exists("zml/snapshots"));
    const QDir vanilla(partial.root.filePath("versions/" + partial.canonical));
    const auto baseline = get(vanilla.filePath("zml/version.json"));
    QVERIFY(!baseline.isEmpty());
    partial.provideRuntime();
    const auto retry = partial.run(partial.plan());
    QVERIFY2(retry, qPrintable(retry ? QString{} : retry.error()));
    QVERIFY(!retry->reused);
    QCOMPARE(retry->managedVersion, partial.canonical + "-2");
    QCOMPARE(get(vanilla.filePath("zml/version.json")), baseline);
  }

  void occupiedManagedName() {
    Fixture f;
    f.provideRuntime();
    const auto occupied = f.cache(f.canonical, false);
    const auto original = get(occupied.filePath("zml/version.json"));
    const auto result = f.run(f.plan());
    QVERIFY2(result, qPrintable(result ? QString{} : result.error()));
    QCOMPARE(result->managedVersion, f.canonical + "-2");
    QCOMPARE(get(occupied.filePath("zml/version.json")), original);
    QCOMPARE(get(occupied.filePath(f.canonical + ".jar")), f.client);
  }

  void stoppedInstallAndLateDownload() {
    for (bool install : {true, false}) {
      Fixture f;
      if (install)
        f.provideRuntime();
      else
        f.cache();
      f.downloads.delayed = install ? f.manifestUrl : f.remote;
      Operation job(f.downloads, f.minecraft);
      QSignalSpy failed(&job, &Operation::failed);
      QSignalSpy done(&job, &Operation::succeeded);
      job.start(f.plan());
      QTRY_VERIFY_WITH_TIMEOUT(f.downloads.waiting, 5000);
      auto waiting = f.downloads.waiting;
      const QDir dir(waiting->directory());
      QVERIFY(dir.exists());
      job.cancel();
      job.cancel();
      QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 1, 5000);
      QVERIFY(failed.first().first().toString().contains("取消"));
      QVERIFY(!f.target.exists());
      QVERIFY(dir.exists());
      f.downloads.finish(waiting);
      QTRY_VERIFY_WITH_TIMEOUT(!dir.exists(), 5000);
      QCOMPARE(failed.size(), 1);
      QCOMPARE(done.size(), 0);
      QVERIFY(InstanceModLock::acquire(f.source));
      QVERIFY(!f.root.exists("zml/snapshots"));
      QVERIFY(!f.target.exists());
      if (install)
        QVERIFY(!f.root.exists("versions/" + f.canonical));
    }
  }

  void preCommitConflict_data() {
    QTest::addColumn<QString>("conflict");
    for (const auto *value : {"name", "version", "metadata", "snapshot",
                              "install-lock", "selection"})
      QTest::newRow(value) << QString::fromLatin1(value);
  }

  void preCommitConflict() {
    QFETCH(QString, conflict);
    Fixture f;
    const auto slot = f.cache();
    const auto plan = f.plan();
    const auto original = get(f.source.filePath("zml/config.json"));
    QLockFile installing(f.root.filePath("zml/install.lock"));
    bool occurred = false;
    const auto result = f.run(plan, [&](const DownloadTaskPtr &) {
      occurred = true;
      if (conflict == "name")
        put(f.target.filePath("already-here"), "keep");
      else if (conflict == "version")
        put(slot.filePath("zml/version.json"), json({{"managed", false}}));
      else if (conflict == "metadata") {
        const auto path = slot.filePath("custom-runtime.json");
        auto meta = QJsonDocument::fromJson(get(path)).object();
        meta["javaVersion"] = QJsonObject{{"majorVersion", 25}};
        put(path, json(meta));
      } else if (conflict == "snapshot")
        put(f.root.filePath("zml/snapshots"), "occupied");
      else if (conflict == "install-lock")
        QVERIFY(installing.tryLock(0));
      else if (conflict == "selection")
        put(f.root.filePath("zml/instanceSelection.json"),
            json({{"selectedInstance", f.target.dirName()}}));
    });
    QVERIFY(occurred);
    QVERIFY(!result && result.error() != "timeout");
    QVERIFY(!f.target.exists("zml/config.json"));
    QCOMPARE(get(f.source.filePath("zml/config.json")), original);
    QCOMPARE(get(f.source.filePath("saves/World/level.dat")), "old-world");
    if (conflict == "name")
      QCOMPARE(get(f.target.filePath("already-here")), "keep");
    else
      QVERIFY(!f.target.exists());
    if (conflict == "metadata" || conflict == "version")
      QVERIFY(result.error().contains("托管环境"));
    if (conflict == "snapshot")
      QCOMPARE(get(f.root.filePath("zml/snapshots")), "occupied");
    QTRY_VERIFY(f.root.entryList({".zml-migrate-*"}, QDir::Dirs | QDir::Hidden)
                    .isEmpty());
    QVERIFY(InstanceModLock::acquire(f.source));
  }

  void unmanagedSourceAndVanilla() {
    Fixture f;
    f.source = QDir(f.root.filePath("versions/本地版本"));
    const auto versionPath = f.source.filePath("本地版本.json");
    const auto sourceJson =
        json({{"id", "1.20.1"}, {"mainClass", "example.Client"}});
    put(versionPath, sourceJson);
    put(f.source.filePath("zml/version.json"),
        json({{"managed", false},
              {"forgeVersion", "47.2.0"},
              {"minecraftVersion", "1.20.1"}}));
    put(f.source.filePath("config/local.json"), "mine");
    put(f.source.filePath("saves/World/level.dat"), "existing");
    put(f.root.filePath("zml/instanceSelection.json"),
        json({{"selectedInstance", f.source.dirName()}}));
    const auto deps = QJsonObject{{"minecraft", "1.21.1"}};
    put(f.archive,
        zip({{"modrinth.index.json", json({{"formatVersion", 1},
                                           {"game", "minecraft"},
                                           {"dependencies", deps},
                                           {"name", "Vanilla"},
                                           {"versionId", "2"},
                                           {"files", QJsonArray{}}})},
             {"overrides/config/local.json", "default"},
             {"overrides/config/new.json", "pack"}}));
    f.provideRuntime();
    Version source(f.context);
    source.directory = f.source;
    QVERIFY(source.loadJson());
    QCOMPARE(source.spec, f.current);
    const auto plan = f.plan();
    QVERIFY(executable(plan));
    QVERIFY(contains(preview(plan).dependencies, Kind::Removed, "Forge"));
    QVERIFY(preview(plan).warnings.join('\n').contains("未关联"));
    const auto result = f.run(plan);
    QVERIFY2(result, qPrintable(result ? QString{} : result.error()));
    QCOMPARE(result->managedVersion, "[Managed]1.21.1");
    QVERIFY(!f.downloads.requested.contains(f.loaderUrl));
    QCOMPARE(get(f.target.filePath("config/local.json")), "mine");
    QCOMPARE(get(f.target.filePath("config/new.json")), "pack");
    QCOMPARE(get(f.target.filePath("saves/World/level.dat")), "existing");
    QCOMPARE(get(versionPath), sourceJson);
    QVERIFY(!f.target.exists("本地版本.json"));
    QVERIFY(undo(result->undo));
    auto bad = f.request();
    bad.instance = QDir(f.root.filePath("versions/" + result->managedVersion));
    bad.current = preview(plan).target;
    QVERIFY(!planModrinth(bad, f.archive));
  }

  void destroyDuringDownload() {
    Fixture f;
    f.cache();
    f.downloads.delayed = f.remote;
    auto job = std::make_unique<Operation>(f.downloads, f.minecraft);
    job->start(f.plan());
    QTRY_VERIFY_WITH_TIMEOUT(f.downloads.waiting, 5000);
    const auto task = f.downloads.waiting;
    const QDir work(task->directory());
    job.reset();
    QVERIFY(work.exists());
    f.downloads.finish(task);
    QTRY_VERIFY_WITH_TIMEOUT(!work.exists(), 5000);
    QTRY_VERIFY(f.root.entryList({".zml-migrate-*"}, QDir::Dirs | QDir::Hidden)
                    .isEmpty());
    QVERIFY(!f.target.exists() && !f.root.exists("zml/snapshots"));
    QVERIFY(InstanceModLock::acquire(f.source));
  }

  void invalidBaselineAndArchiveLease() {
    Fixture f;
    f.cache();
    const auto baseline = f.source.filePath("zml/modpack.json");
    const auto original = get(baseline);
    auto old = QJsonDocument::fromJson(original).object();
    old.remove("archiveSha512");
    put(baseline, json(old));
    QVERIFY(!planModrinth(f.request(), f.archive));
    put(baseline, original);
    f.makePack("Demo\nmisleading");
    QVERIFY(!planModrinth(f.request(), f.archive));
    f.makePack();
    const auto plan = f.plan();
    put(f.archive, "replaced after preview");
    const auto result = f.run(plan);
    QVERIFY2(result, qPrintable(result ? QString{} : result.error()));
    QCOMPARE(get(f.target.filePath("config/new.ini")), "new");
    QCOMPARE(get(f.target.filePath("mods/new.jar")), f.mod);
    QCOMPARE(get(baseline), original);
  }

  void resolvedImportOverrides() {
    Fixture f;
    f.cache();
    auto old =
        QJsonDocument::fromJson(get(f.source.filePath("zml/modpack.json")))
            .object();
    old["source"] = "curseforge";
    old.remove("archiveSha512");
    put(f.source.filePath("zml/modpack.json"), json(old));
    const auto path = f.temporary.filePath("local.zip");
    const QJsonObject loader{{"id", "fabric-0.16.0"}, {"primary", true}};
    const QJsonObject game{{"version", "1.21.1"},
                           {"modLoaders", QJsonArray{loader}}};
    const QJsonObject cf{{"name", "Demo"},
                         {"version", "2.0"},
                         {"manifestType", "minecraftModpack"},
                         {"minecraft", game},
                         {"manifestVersion", 1},
                         {"files", QJsonArray{}}};
    put(path, zip({{"manifest.json", json(cf)},
                   {"overrides/config/new.toml", "only-override"}}));
    auto imported = PackImport::open(path, f.root);
    QVERIFY(imported && imported->isCurseForge() && !imported->needsApi(true));
    QVERIFY(!planResolved(f.request(), {imported->pack, {}}));
    QVERIFY(imported->linkFiles(f.minecraft.modLibrary()));
    const auto pins = ModUpdate::verifiedCurseForgeReleases(*imported->pack);
    QVERIFY(pins && pins->isEmpty());
    imported->pack->updateManifest["version"] = " ";
    QVERIFY(!planResolved(f.request(), {imported->pack, *pins}));
    imported->pack->updateManifest["version"] = "2.0";
    const auto plan = planResolved(f.request(), {imported->pack, *pins});
    QVERIFY2(plan, qPrintable(plan ? QString{} : plan.error()));
    const auto result = f.run(*plan);
    QVERIFY2(result, qPrintable(result ? QString{} : result.error()));
    QVERIFY(f.downloads.requested.isEmpty());
    QCOMPARE(get(f.target.filePath("config/new.toml")), "only-override");
    QCOMPARE(get(f.target.filePath("config/tuned.toml")), "changed");
  }

  void unsupportedAndIncompatible() {
    Fixture f;
    f.cache();
    f.deps["forge"] = "47.1";
    f.makePack();
    QVERIFY(!planModrinth(f.request(), f.archive));
    f.deps.remove("forge");
    for (const auto *floating : {"latest", "0.16.x", "0.16+", "1.0-latest"}) {
      f.deps["fabric-loader"] = QString::fromLatin1(floating);
      f.makePack();
      QVERIFY(!planModrinth(f.request(), f.archive));
    }
    f.deps["fabric-loader"] = "0.16.0";
    f.makePack("other");
    QVERIFY(!planModrinth(f.request(), f.archive));
    f.overrides["mods/same.jar"] = jar("test", "<1.21");
    f.makePack();
    auto blocked = f.plan();
    QVERIFY(!executable(blocked));
    QVERIFY(preview(blocked).blockers.join('\n').contains("minecraft"));
    QVERIFY(!f.run(blocked));
    QVERIFY(f.downloads.requested.isEmpty());
    f.overrides["mods/same.jar"] = jar("test", "1.21.x");
    f.mod = jar("other", "1.20.1");
    f.makePack();
    const auto late = f.plan();
    QVERIFY(executable(late));
    const auto mismatch = f.run(late);
    QVERIFY(!mismatch && mismatch.error().contains("minecraft"));
    QVERIFY(!f.target.exists());
    f.mod = jar("other", "1.21.1", {{"test", "*"}});
    f.makePack();
    const auto conflict = f.run(f.plan());
    QVERIFY(!conflict && conflict.error().contains("test"));
    f.mod = jar("test");
    f.makePack();
    const auto duplicate = f.run(f.plan());
    QVERIFY(!duplicate && duplicate.error().contains("ID"));
    QVERIFY(!f.root.exists("zml/snapshots"));
    QVERIFY(!f.target.exists());
  }

  void pathSafetyAndPrivateData() {
    Fixture f;
    auto req = f.request();
    const auto selected = f.root.filePath("zml/instanceSelection.json");
    put(selected, json({{"selectedInstance", req.newName}}));
    QVERIFY(!planModrinth(req, f.archive));
    put(selected, json({{"selectedInstance", 42}}));
    QVERIFY(!planModrinth(req, f.archive));
    put(selected, json({{"selectedInstance", f.source.dirName()}}));
    req.newName = "../outside";
    QVERIFY(!planModrinth(req, f.archive));
    req.newName = f.source.dirName();
    QVERIFY(!planModrinth(req, f.archive));
    req.newName = "Group";
    put(f.root.filePath("zml/instanceNodes.json"),
        QJsonDocument(
            QJsonArray{QJsonObject{{"parent", ""}, {"child", "group"}}})
            .toJson());
    QVERIFY(!planModrinth(req, f.archive));
    f.overrides["zml/config.json"] = "bad";
    f.makePack();
    QVERIFY(!planModrinth(f.request(), f.archive));
    f.overrides.remove("zml/config.json");
    f.overrides["../evil"] = "bad";
    f.makePack();
    QVERIFY(!planModrinth(f.request(), f.archive));
    f.overrides.remove("../evil");
    f.overrides["config/TUNED.toml"] = "case collision";
    f.makePack();
    QVERIFY(!planModrinth(f.request(), f.archive));
#ifndef Q_OS_WIN
    f.overrides.remove("config/TUNED.toml");
    f.makePack();
    const auto outside = f.temporary.filePath("outside.toml");
    put(outside, "private");
    QVERIFY(QFile::link(outside, f.source.filePath("config/link.toml")));
    QVERIFY(!planModrinth(f.request(), f.archive));
    QCOMPARE(get(outside), "private");
#endif
    QVERIFY(!f.target.exists());
    QVERIFY(f.downloads.requested.isEmpty());
  }

  void undoGuards() {
    Fixture f;
    f.cache();
    auto input = f.request();
    input.copySaves = false;
    const auto plan = planModrinth(input, f.archive);
    QVERIFY(plan);
    const auto result = f.run(*plan);
    QVERIFY2(result, qPrintable(result ? QString{} : result.error()));
    QCOMPARE(preview(*plan).saveFiles, 0);
    QVERIFY(!f.target.exists("saves"));
    QVERIFY(!f.target.exists("zml/disabled-resources/saves"));
    QVERIFY(f.source.exists("saves/World/level.dat"));
    {
      const auto lock = InstanceModLock::acquire(f.target);
      QVERIFY(lock && !undo(result->undo));
    }
    const auto path = f.root.filePath("zml/instanceSelection.json");
    put(path, json({{"selectedInstance", f.target.dirName()}}));
    QVERIFY(!undo(result->undo));
    put(path, json({{"selectedInstance", f.source.dirName()}}));
    put(f.root.filePath("zml/instanceNodes.json"),
        QJsonDocument(QJsonArray{QJsonObject{{"parent", ""},
                                             {"child", f.target.dirName()}}})
            .toJson());
    QVERIFY(!undo(result->undo));
    put(f.root.filePath("zml/instanceNodes.json"), "[]");
    QVERIFY(!undo(result->undo, std::make_shared<std::atomic_bool>(true)));
    QVERIFY(f.target.exists());
    put(f.target.filePath("logs/new.log"), "later");
    QVERIFY(!undo(result->undo));
    QVERIFY(f.target.exists());
  }

  void nextSameRuntimeUpdate() {
    Fixture f;
    f.cache();
    const auto result = f.run(f.plan());
    QVERIFY2(result, qPrintable(result ? QString{} : result.error()));
    Instance instance(f.context);
    instance.directory = f.target;
    instance.config = f.target.filePath("zml/config.json");
    instance.readConfig();
    instance.initializeMods();
    QVERIFY(instance.associateVersion(
        QDir(f.root.filePath("versions/custom-runtime"))));
    QVERIFY(instance.mods.error().isEmpty());
    QCOMPARE(instance.installedMods().size(), 2);
    ModUpdate::Target target{f.root,
                             f.target,
                             f.minecraft.modHashIndex,
                             instance.mods,
                             instance.usingVersion->spec,
                             "fabric",
                             false,
                             {}};
    QVERIFY(ModUpdate::checkTarget(target));
    f.overrides["config/default.cfg"] = "next-default";
    f.overrides["config/tuned.toml"] = "next-tuned";
    f.makePack();
    f.downloads.requested.clear();
    const auto plan = ModUpdate::planPack(target, f.archive);
    QVERIFY2(ModUpdate::executable(plan), qPrintable(ModUpdate::preview(plan)));
    QVERIFY(ModUpdate::preview(plan).contains("保留本地修改或删除"));
    std::optional<ModUpdate::Result<void>> applied;
    ModUpdate::apply(f.downloads, plan, {},
                     [&](auto result) { applied = std::move(result); });
    QTRY_VERIFY_WITH_TIMEOUT(applied.has_value(), 5000);
    QVERIFY2(*applied, qPrintable(*applied ? QString{} : applied->error()));
    QVERIFY(f.downloads.requested.isEmpty());
    QCOMPARE(get(f.target.filePath("config/default.cfg")), "next-default");
    QCOMPARE(get(f.target.filePath("config/tuned.toml")), "changed");
    QVERIFY(!f.target.exists("config/deleted.json"));
    QCOMPARE(get(f.source.filePath("config/default.cfg")), "original");
    QVERIFY(!undo(result->undo));
    QVERIFY(ModUpdate::executable(ModUpdate::planUndo(target)));
  }

  void resolvedCurseForge_data() {
    QTest::addColumn<bool>("shared");
    QTest::newRow("copied") << false;
    QTest::newRow("linked") << true;
  }

  void resolvedCurseForge() {
    QFETCH(bool, shared);
    Fixture f;
    f.cache();
    auto old =
        QJsonDocument::fromJson(get(f.source.filePath("zml/modpack.json")))
            .object();
    old["source"] = "curseforge";
    old.remove("archiveSha512");
    put(f.source.filePath("zml/modpack.json"), json(old));
    auto pack = std::make_shared<Modpack>(f.root);
    pack->name = "Demo";
    pack->spec.minecraftVersion = "1.21.1";
    pack->spec.fabricVersion = "0.16.0";
    pack->updateManifest = {{"schema", 1},
                            {"source", "curseforge"},
                            {"name", "Demo"},
                            {"version", "2.0"}};
    QVERIFY(!planResolved(f.request(), {pack, {}}));
    const QJsonObject item{{"projectId", "111"},
                           {"releaseId", "222"},
                           {"size", f.mod.size()},
                           {"sha1", sha1(f.mod)}};
    pack->updateManifest.insert("files", QJsonObject{{"mods/new.jar", item}});
    put(pack->game.filePath("config/custom.toml"), "override");
    if (!shared)
      put(pack->game.filePath("mods/new.jar"), f.mod);
    QVERIFY(!planResolved(f.request(), {pack, {}}));
    ModInfo info;
    info.project.ref = {"curseforge", "111", {}};
    ModFile file;
    file.fileName = "new.jar";
    file.hashes.insert("sha1", sha1(f.mod));
    file.size = f.mod.size();
    ModRelease release;
    release.releaseId = "222";
    release.channel = ModRelease::Channel::Stable;
    release.dependencies.emplace();
    release.minecraftVersions = {"1.21.1"};
    release.loaders = {"fabric"};
    release.files = {file};
    info.releases = {release};
    QVERIFY(!planResolved(f.request(), {pack, {info}}));
    info.releases[0].files[0].urls = {
        QUrl("https://edge.forgecdn.net/path/new.jar?test=temporary")};
    info.releases[0].loaders = {"forge"};
    QVERIFY(!planResolved(f.request(), {pack, {info}}));
    info.releases[0].loaders = {"fabric"};
    if (shared) {
      const auto payload = f.temporary.filePath("package/new.jar");
      put(payload, f.mod);
      const auto installed = f.minecraft.modLibrary().install(
          {"curseforge", "111", "222"}, info.releases.first().files.first(),
          QDir(pack->game.filePath("mods")), payload, true);
      QVERIFY(installed && !installed->entryName.isEmpty());
    }
    auto &deps = info.releases[0].dependencies;
    deps->append(
        {ModDependency::Kind::Required, ModRef{"curseforge", "999", {}}, {}});
    QVERIFY(!planResolved(f.request(), {pack, {info}}));
    deps->clear();
    deps->append({ModDependency::Kind::Incompatible,
                  ModRef{"curseforge", "111", "222"},
                  {}});
    QVERIFY(!planResolved(f.request(), {pack, {info}}));
    deps->clear();
    const auto plan = planResolved(f.request(), {pack, {info}});
    QVERIFY2(plan, qPrintable(plan ? QString{} : plan.error()));
    QCOMPARE(preview(*plan).downloadBytes, 0);
    const auto result = f.run(*plan);
    QVERIFY2(result, qPrintable(result ? QString{} : result.error()));
    QVERIFY(f.downloads.requested.isEmpty());
    QCOMPARE(get(f.target.filePath("config/custom.toml")), "override");
    const auto manifest = get(f.target.filePath("zml/modpack.json"));
    QVERIFY(!manifest.contains("temporary"));
    QVERIFY(!manifest.contains("forgecdn"));
    const auto files =
        QJsonDocument::fromJson(manifest).object()["files"].toObject();
    QCOMPARE(files.value("mods/new.jar").toObject()["projectId"].toString(),
             "111");
    QCOMPARE(files.value("config/custom.toml").toObject()["sha512"].toString(),
             sha512("override"));
    InstanceModIndex index;
    index.initialize(f.target);
    const auto records = index.findByProject("curseforge", "111");
    QCOMPARE(records.size(), 1);
    QCOMPARE(records.first().releaseId, "222");
    QCOMPARE(!records.first().libraryEntry.isEmpty(), shared);
    QCOMPARE(files.value("mods/new.jar").toObject()["libraryEntry"].toString(),
             records.first().libraryEntry);
    QVERIFY(
        isSameFile(
            QFileInfo(f.target.filePath("mods/new.jar")).filesystemFilePath(),
            QFileInfo(pack->game.filePath("mods/new.jar"))
                .filesystemFilePath()) == shared);
  }

  void dialogFlow() {
    Fixture f;
    f.cache();
    Instance source(f.context);
    source.directory = f.source;
    source.requiredVersion = f.current;
    PackMigrationDialog dialog(f.downloads, f.minecraft, source);
    auto *path = dialog.findChild<QLineEdit *>("migrationArchive");
    auto *name = dialog.findChild<QLineEdit *>("migrationName");
    auto *preview = dialog.findChild<QPushButton *>("migrationPreview");
    auto *apply = dialog.findChild<QPushButton *>("migrationApply");
    auto *revert = dialog.findChild<QPushButton *>("migrationUndo");
    auto *close = dialog.findChild<QPushButton *>("migrationClose");
    auto *saves = dialog.findChild<QCheckBox *>("migrationSaves");
    auto *summary = dialog.findChild<QPlainTextEdit *>("migrationSummary");
    auto *table = dialog.findChild<QTableView *>("migrationChanges");
    auto *filter = dialog.findChild<QLineEdit *>("migrationFilter");
    auto *tabs = dialog.findChild<QTabWidget *>();
    QVERIFY(path && name && preview && apply && revert && close && saves &&
            summary && table && filter && tabs);
    QSignalSpy tasks(&dialog, &PackMigrationDialog::taskAdded);
    dialog.show();
    QVERIFY(!preview->isEnabled() && !apply->isEnabled());
    path->setText(f.archive);
    name->setText(f.target.dirName());
    QTest::mouseClick(preview, Qt::LeftButton);
    QTRY_VERIFY(apply->isEnabled());
    QVERIFY(summary->toPlainText().contains("1.21.1"));
    QVERIFY(summary->toPlainText().contains("Fabric"));
    QVERIFY(table->model()->rowCount() > 5);
    if (qEnvironmentVariableIsSet("ZML_MIGRATION_SCREENSHOTS"))
      dialog.grab().save(QDir(QCoreApplication::applicationDirPath())
                             .filePath("overview.png"));
    tabs->setCurrentIndex(1);
    filter->setText("tuned.toml");
    QCOMPARE(table->model()->rowCount(), 1);
    QCOMPARE(table->model()->index(0, 0).data().toString(), "保留");
    filter->clear();
    if (qEnvironmentVariableIsSet("ZML_MIGRATION_SCREENSHOTS"))
      dialog.grab().save(
          QDir(QCoreApplication::applicationDirPath()).filePath("files.png"));
    saves->click();
    QVERIFY(!apply->isEnabled());
    saves->click();
    preview->click();
    QTRY_VERIFY(apply->isEnabled());
    bool confirmed = false;
    auto answer = [&](bool yes) {
      confirmed = false;
      QTimer::singleShot(0, &dialog, [&, yes] {
        auto *box =
            qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
        if (!box)
          return;
        auto *button =
            yes ? box->findChild<QPushButton *>("confirmPackMigration")
                : qobject_cast<QPushButton *>(box->button(QMessageBox::Cancel));
        confirmed =
            button && box->defaultButton() == box->button(QMessageBox::Cancel);
        if (button)
          button->click();
        else
          box->reject();
      });
    };
    answer(false);
    apply->click();
    QVERIFY(confirmed && apply->isEnabled());
    QVERIFY(!f.target.exists() && f.downloads.requested.isEmpty());
    answer(true);
    apply->click();
    QVERIFY(confirmed);
    QTRY_VERIFY_WITH_TIMEOUT(revert->isVisible(), 5000);
    QCOMPARE(dialog.publishedInstance(), f.target.dirName());
    QVERIFY(f.target.exists("mods/new.jar"));
    QCOMPARE(tasks.size(), 1);
    answer(false);
    revert->click();
    QVERIFY(confirmed && f.target.exists());
    answer(true);
    revert->click();
    QVERIFY(confirmed);
    QTRY_VERIFY(!revert->isVisible());
    QVERIFY(dialog.publishedInstance().isEmpty());
    QVERIFY(summary->toPlainText().contains("pack-migrations"));
    QVERIFY(!f.target.exists() && f.source.exists());
    close->click();
    QCOMPARE(dialog.result(), int(QDialog::Accepted));
  }

  void dialogCancellation() {
    Fixture f;
    f.cache();
    f.downloads.delayed = f.remote;
    Instance source(f.context);
    source.directory = f.source;
    source.requiredVersion = f.current;
    PackMigrationDialog dialog(f.downloads, f.minecraft, source);
    dialog.show();
    auto *path = dialog.findChild<QLineEdit *>("migrationArchive");
    auto *preview = dialog.findChild<QPushButton *>("migrationPreview");
    auto *apply = dialog.findChild<QPushButton *>("migrationApply");
    auto *status = dialog.findChild<QLabel *>("migrationStatus");
    QVERIFY(path && preview && apply && status);
    path->setText(f.archive);
    dialog.findChild<QLineEdit *>("migrationName")->setText(f.target.dirName());
    preview->click();
    QTRY_VERIFY(apply->isEnabled());
    QTimer::singleShot(0, &dialog, [&] {
      if (auto *button =
              dialog.findChild<QPushButton *>("confirmPackMigration"))
        button->click();
    });
    apply->click();
    QTRY_VERIFY(f.downloads.waiting);
    QTest::keyClick(&dialog, Qt::Key_Escape);
    QTRY_VERIFY(preview->isEnabled());
    QVERIFY(!apply->isEnabled());
    QVERIFY(status->text().contains("取消"));
    QVERIFY(!f.target.exists());
    f.downloads.finish(f.downloads.waiting);
    QVERIFY(!f.target.exists());
    dialog.reject();
    QCOMPARE(dialog.result(), int(QDialog::Rejected));
  }
};
QTEST_MAIN(MigrationTest)
#include "MigrationTest.moc"
