#include "AutomationTest.hpp"
#include "ModLibrary/InstanceModManager.hpp"

#include <QProcess>
#include <archive.h>
#include <archive_entry.h>

namespace {
QByteArray fixtureJar() {
  const QByteArray data = R"({"id":"demomod","schemaVersion":1,"version":"1.0"})";
  QByteArray payload(8192, 0);
  size_t used = 0;
  auto *writer = archive_write_new();
  archive_write_set_format_zip(writer);
  archive_write_open_memory(writer, payload.data(), payload.size(), &used);
  auto *entry = archive_entry_new();
  archive_entry_set_pathname(entry, "fabric.mod.json");
  archive_entry_set_filetype(entry, AE_IFREG);
  archive_entry_set_perm(entry, 0644);
  archive_entry_set_size(entry, data.size());
  archive_write_header(writer, entry);
  archive_write_data(writer, data.constData(), data.size());
  archive_entry_free(entry);
  archive_write_close(writer);
  archive_write_free(writer);
  return payload.first(used);
}
} // namespace

void AutomationTest::policyIsolation() {
  Policy p;
  p.beforeUpdate = p.fullOnExit = true;
  p.intervalMinutes = 30;
  p.keepFull = 5;
  OK(service->savePolicy(a.game, p));
  createService();
  QCOMPARE(service->policy(a.game).value(), p);
  QCOMPARE(service->policy(b.game).value(), Policy{});
  QVERIFY(!service->savePolicy(a.game, Policy{.intervalMinutes = -1}));
  QVERIFY(!service->savePolicy(a.game, Policy{.keepFull = 1001}));
  QVERIFY(!service->savePolicy(a.root, p));
  QCOMPARE(service->policy(a.game).value(), p);
  const QDir policies(profile.filePath("automation"));
  const auto names = policies.entryList({"*.json"}, QDir::Files);
  QCOMPARE(names.size(), 1);
  const auto path = policies.filePath(names.first());
  const auto valid = read(path);
  QVERIFY(!valid.contains(tmp->path().toUtf8()));
  QVERIFY(put(path, R"({"format":1,"sync":4})"));
  QVERIFY(!service->policy(a.game));
  QVERIFY(!service->watch(a.game));
  exitGame(a.game);
  EXPECT_OUTCOME(a.game, Outcome::Failed);
  QVERIFY(!a.root.exists("zml/snapshots"));
  OK(service->savePolicy(a.game, {}));
  QCOMPARE(service->policy(a.game).value(), Policy{});
  QVERIFY(QFile::rename(path, path + ".original"));
  QVERIFY(put(path + ".original", valid));
  QVERIFY(createHardLink(QFileInfo(path + ".original").filesystemFilePath(), QFileInfo(path).filesystemFilePath()));
  QVERIFY(!service->policy(a.game));
  QVERIFY(!service->savePolicy(a.game, p));
  QCOMPARE(read(path + ".original"), valid);
}

void AutomationTest::beforeChangeAndRestore() {
  Policy p;
  p.beforeInstall = p.beforeUpdate = p.beforeDisable = true;
  OK(service->savePolicy(a.game, p));
  const auto originalSettings = a.game.filePath("config/options.toml");
  const auto jar = tmp->filePath("demo.jar");
  QVERIFY(put(jar, fixtureJar()));
  QString first;
  {
    auto lock = InstanceModLock::acquire(a.game);
    OK(lock);
    InstanceModManager mods(a.game, ModLibrary(a.root, a.hashes), a.mods);
    OK(mods.reserve(*lock));
    auto install = service->beforeChange(a.game, Change::Install, *lock);
    OK(install);
    QVERIFY(!service->beforeChange(a.game, Change::Install, *lock));
    EXPECT_OUTCOME(a.game, Outcome::Saved);
    auto report = service->history(a.game).first();
    QCOMPARE(report.id, *install);
    QVERIFY(report.mayProceed());
    first = report.snapshot.path;
    QVERIFY(!first.isEmpty());
    QVERIFY(!InstanceModLock::acquire(a.game));
    OK(mods.importLocal(jar));
    QVERIFY(a.game.exists("mods/demo.jar"));
    OK(service->beforeChange(a.game, Change::Update, *lock));
    EXPECT_OUTCOME(a.game, Outcome::Saved);
    QVERIFY(put(originalSettings, "value=2"));
    OK(service->beforeChange(a.game, Change::Disable, *lock));
    EXPECT_OUTCOME(a.game, Outcome::Saved);
    const auto last = service->history(a.game).first().snapshot.path;
    const auto reused = InstanceAutomation::protectChange(profile, a.game, Change::Disable, *lock);
    OK(reused);
    QVERIFY(reused->reused);
    QCOMPARE(reused->path, last);
    QCOMPARE(a.mods.records().size(), 1);
    OK(mods.setEnabled(a.mods.records().first(), false));
    QVERIFY(a.game.exists("zml/disabled-mods/demo.jar"));
  }
  const auto versions = lc::configurationVersions(a.game);
  OK(versions);
  QCOMPARE(versions->size(), 3);
  QCOMPARE(versions->first().source, lc::SnapshotSource::Update);
  QVERIFY(!versions->first().baseline);
  QVERIFY(put(a.game.filePath(level), "current-world"));
  const auto preview = lc::previewRestore(a.game, first);
  OK(preview);
  QVERIFY(preview->configurationOnly());
  OK(lc::restore(*preview));
  QCOMPARE(read(originalSettings), "value=1");
  QVERIFY(!a.game.exists("mods/demo.jar"));
  QVERIFY(!a.game.exists("zml/disabled-mods/demo.jar"));
  QCOMPARE(read(a.game.filePath(level)), "current-world");
}

void AutomationTest::gateCancelFailure() {
  OK(service->savePolicy(a.game, Policy{.beforeUpdate = true}));
  auto held = InstanceModLock::acquire(a.game);
  OK(held);
  QVERIFY(!service->beforeChange(b.game, Change::Update, *held));
  QVERIFY(!service->beforeChange(a.game, Change::Update, {}));
  auto id = service->beforeChange(a.game, Change::Update, *held);
  OK(id);
  QVERIFY(!service->savePolicy(a.game, {}));
  QVERIFY(service->cancel(*id));
  EXPECT_OUTCOME(a.game, Outcome::Cancelled);
  QVERIFY(!service->history(a.game).first().mayProceed());
  QVERIFY(!service->canRetry(a.game));
  QVERIFY(!service->cancel(*id));
  QVERIFY(!a.root.exists("zml/snapshots"));
  auto stop = std::make_shared<std::atomic_bool>(true);
  QVERIFY(!InstanceAutomation::protectChange(profile, a.game, Change::Update, *held, stop));
  QVERIFY(put(a.game.filePath("zml/jvmArgs.json"), R"(["-Dpassword=test-only"])"));
  OK(service->beforeChange(a.game, Change::Update, *held));
  EXPECT_OUTCOME(a.game, Outcome::Failed);
  QVERIFY(!service->history(a.game).first().mayProceed());
  QVERIFY(!service->history(a.game).first().message.contains("test-only"));
  QVERIFY(put(a.game.filePath("zml/jvmArgs.json"), "[]"));
  OK(service->beforeChange(a.game, Change::Update, *held));
  EXPECT_OUTCOME(a.game, Outcome::Saved);
  OK(service->beforeChange(a.game, Change::Update, *held));
  EXPECT_OUTCOME(a.game, Outcome::Unchanged);
  QVERIFY(service->history(a.game).first().mayProceed());
}

void AutomationTest::scheduledExitCoalescing() {
  Policy p;
  p.intervalMinutes = 5;
  p.keepFull = 2;
  OK(service->savePolicy(a.game, p));
  createService();
  OK(service->watch(a.game));
  OK(service->watch(a.game));
  const auto now = QDateTime::currentDateTimeUtc();
  service->checkDue(now.addSecs(298));
  QVERIFY(service->activeJob(a.game).isNull());
  const auto run = QUuid::createUuid();
  emit started(a.game.absolutePath(), run);
  service->checkDue(now.addSecs(301));
  service->checkDue(now.addSecs(601));
  QVERIFY(service->activeJob(a.game).isNull());
  QSignalSpy retention(service.get(), &InstanceAutomation::retentionRequested);
  emit exited(a.game.absolutePath(), QUuid::createUuid(), 0, false);
  QVERIFY(service->activeJob(a.game).isNull());
  emit exited(a.game.absolutePath(), run, 0, false);
  emit exited(a.game.absolutePath(), run, 0, false);
  EXPECT_OUTCOME(a.game, Outcome::Saved);
  QCOMPARE(retention.size(), 0);
  QCOMPARE(service->history(a.game).size(), 1);
  QCOMPARE(lc::snapshots(a.game)->size(), 1);
  service->checkDue(now.addSecs(900));
  EXPECT_OUTCOME(a.game, Outcome::Unchanged);
  QCOMPARE(service->history(a.game).first().trigger, Trigger::Scheduled);
  QCOMPARE(retention.size(), 0);
  QVERIFY(put(a.game.filePath(level), "world"));
  service->checkDue(now.addSecs(1300));
  EXPECT_OUTCOME(a.game, Outcome::Saved);
  QCOMPARE(retention.size(), 0);
  QVERIFY(put(a.game.filePath(level), "world2"));
  service->checkDue(now.addSecs(1700));
  EXPECT_OUTCOME(a.game, Outcome::Saved);
  QTRY_COMPARE(retention.size(), 1);
  QCOMPARE(retention.first().at(1).toInt(), 2);
  QCOMPARE(retention.first().at(2).toString(), service->history(a.game).first().snapshot.path);
  QCOMPARE(lc::snapshots(a.game)->size(), 3); // 发出建议，但不得擅自删除。
  service->forget(a.game);
  service->checkDue(now.addDays(2));
  QVERIFY(service->activeJob(a.game).isNull());
}

void AutomationTest::realProcessExit() {
  OK(service->savePolicy(a.game, Policy{.fullOnExit = true, .intervalMinutes = 1}));
  QProcess process;
  const auto id = QUuid::createUuid();
  auto held = InstanceModLock::acquire(a.game);
  OK(held);
  connect(&process, &QProcess::started, this, [&] {
    emit started(a.game.absolutePath(), id);
    service->checkDue(QDateTime::currentDateTimeUtc().addSecs(90));
    QVERIFY(service->activeJob(a.game).isNull());
  });
  connect(&process, &QProcess::finished, this, [&](int code, QProcess::ExitStatus status) {
    QCOMPARE(status, QProcess::NormalExit);
    held->reset();
    emit exited(a.game.absolutePath(), id, code, false);
    emit exited(a.game.absolutePath(), id, code, false);
  });
  process.setWorkingDirectory(a.game.absolutePath());
  process.start(QCoreApplication::applicationFilePath(), {"--fixture-exit"});
  QTRY_COMPARE_WITH_TIMEOUT(service->history(a.game).size(), 1, 10000);
  EXPECT_OUTCOME(a.game, Outcome::Saved);
  QCOMPARE(service->history(a.game).first().trigger, Trigger::GameExit);
  QCOMPARE(lc::snapshots(a.game)->size(), 1);
  emit started(a.game.absolutePath(), id);
  emit exited(a.game.absolutePath(), id, 0, false);
  emit exited(a.game.absolutePath(), QUuid::createUuid(), -1, false);
  QVERIFY(service->activeJob(a.game).isNull());
  QCOMPARE(service->history(a.game).size(), 1);
}

void AutomationTest::failedSnapshotRetry() {
  bindLocal();
  optIn(a.game, SyncMode::Upload, true);
  QVERIFY(put(a.game.filePath(level), "progress"));
  auto held = InstanceModLock::acquire(a.game);
  OK(held);
  exitGame(a.game);
  EXPECT_OUTCOME(a.game, Outcome::Failed);
  QVERIFY(service->canRetry(a.game));
  QVERIFY(!remote.exists());
  held->reset();
  OK(service->retry(a.game));
  EXPECT_OUTCOME(a.game, Outcome::Synced);
  QCOMPARE(lc::snapshots(a.game)->size(), 1);
  QCOMPARE(revisions(), 1);
  QVERIFY(!service->canRetry(a.game));
  QVERIFY(!service->retry(a.game));
  QVERIFY(put(a.game.filePath(level), "abnormal-exit"));
  exitGame(a.game, 1);
  EXPECT_OUTCOME(a.game, Outcome::NeedsReview);
  QCOMPARE(lc::snapshots(a.game)->size(), 2);
  QCOMPARE(revisions(), 1);
  exitGame(a.game, 0, true);
  EXPECT_OUTCOME(a.game, Outcome::NeedsReview);
  QCOMPARE(lc::snapshots(a.game)->size(), 2);
  QCOMPARE(revisions(), 1);
}

void AutomationTest::replacedInstance() {
  bindLocal();
  optIn(a.game, SyncMode::Upload, true);
  const auto id = QUuid::createUuid();
  emit started(a.game.absolutePath(), id);
  QVERIFY(QDir().rename(a.game.absolutePath(), tmp->filePath("previous")));
  QVERIFY(put(a.game.filePath("zml/config.json"), R"({"minecraftVersion":"1.21.5"})"));
  QVERIFY(put(a.game.filePath(level), "different-instance"));
  emit exited(a.game.absolutePath(), id, 0, false);
  EXPECT_OUTCOME(a.game, Outcome::Failed);
  QCOMPARE(service->policy(a.game).value(), Policy{});
  QVERIFY(!remote.exists());
  QVERIFY(!a.root.exists("zml/snapshots"));
}
