#include "AutomationTest.hpp"

#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QLockFile>
#include <QTimer>

void AutomationTest::rapidRestartAndForget() {
  OK(service->savePolicy(a.game, Policy{.fullOnExit = true}));
  exitGame(a.game);
  const auto first = service->activeJob(a.game);
  QVERIFY(!first.isNull());
  exitGame(a.game); // 前一轮取消回调尚未运行
  QTRY_COMPARE(service->history(a.game).size(), 2);
  EXPECT_OUTCOME(a.game, Outcome::Saved);
  const auto reports = service->history(a.game);
  QCOMPARE(reports.last().id, first);
  QCOMPARE(reports.last().outcome, Outcome::Cancelled);
  QVERIFY(!service->canRetry(a.game));
  QCOMPARE(lc::snapshots(a.game)->size(), 1);
  exitGame(a.game);
  service->forget(a.game);
  EXPECT_OUTCOME(a.game, Outcome::Cancelled);
  QVERIFY(!service->canRetry(a.game));
  QCOMPARE(lc::snapshots(a.game)->size(), 1);
}

void AutomationTest::crossProcessExclusion() {
  bindLocal();
  Policy policy;
  policy.beforeUpdate = true;
  policy.sync = SyncMode::Upload;
  const auto permit = service->approval(a.game, policy.sync);
  OK(permit);
  OK(service->savePolicy(a.game, policy, *permit));
  QVERIFY(put(a.game.filePath(level), "progress"));
  const auto first = lc::createConfigurationVersion(a.game, "manual");
  OK(first);
  const auto relative = a.root.relativeFilePath(a.game.absolutePath()).toUtf8();
  const auto digest = QCryptographicHash::hash(relative, QCryptographicHash::Sha256).toHex();
  QLockFile other(a.root.filePath("zml/.lifecycle-" + QString::fromLatin1(digest) + ".lock"));
  other.setStaleLockTime(0);
  QVERIFY(other.tryLock(0));
  {
    auto held = InstanceModLock::acquire(a.game);
    OK(held);
    OK(service->beforeChange(a.game, Change::Update, *held));
    EXPECT_OUTCOME(a.game, Outcome::Failed);
    QVERIFY(!service->history(a.game).first().mayProceed());
  }
  exitGame(a.game);
  EXPECT_OUTCOME(a.game, Outcome::Failed);
  QVERIFY(!remote.exists());
  other.unlock();
  OK(service->retry(a.game));
  EXPECT_OUTCOME(a.game, Outcome::Synced);
  QCOMPARE(revisions(), 1);
}

void AutomationTest::wallClockSchedule() {
  if (qEnvironmentVariable("ZML_AUTOMATION_TIMER") != "1") QSKIP("Optional wall-clock test.");
  QElapsedTimer elapsed;
  elapsed.start();
  OK(service->savePolicy(a.game, Policy{.intervalMinutes = 1}));
  QTRY_VERIFY_WITH_TIMEOUT(!service->history(a.game).isEmpty(), 75000);
  QVERIFY(elapsed.elapsed() >= 59900);
  EXPECT_OUTCOME(a.game, Outcome::Saved);
  QCOMPARE(service->history(a.game).first().trigger, Trigger::Scheduled);
  QCOMPARE(lc::snapshots(a.game)->size(), 1);
}

void AutomationTest::manualSyncExclusion() {
  bindLocal();
  optIn(a.game, SyncMode::Upload);
  optIn(b.game, SyncMode::Upload);
  QVERIFY(put(a.game.filePath(level), "cancelled"));
  QVERIFY(put(b.game.filePath(level), "active"));
  QObject other;
  int waiting = 0;
  bool checked = false;
  connect(service.get(), &InstanceAutomation::stageChanged, this, [&](QUuid, QDir, Stage stage) {
    if (stage == Stage::WaitingForSync) ++waiting;
    if (stage == Stage::Checking) {
      checked = true;
      QVERIFY(!service->reserveManualSync(other));
    }
  });
  {
    QObject dialog;
    OK(service->reserveManualSync(dialog));
    QVERIFY(!service->reserveManualSync(other));
    exitGame(a.game);
    exitGame(b.game);
    QTRY_COMPARE(waiting, 2);
    QVERIFY(!checked);
    QVERIFY(service->cancel(service->activeJob(a.game)));
    EXPECT_OUTCOME(a.game, Outcome::Cancelled);
    QVERIFY(!remote.exists());
  }
  EXPECT_OUTCOME(b.game, Outcome::Synced);
  QVERIFY(checked);
  QCOMPARE(revisions(), 1);
  OK(service->reserveManualSync(other));
}

void AutomationTest::shutdownDuringSignal() {
  bindLocal();
  optIn(a.game, SyncMode::Upload);
  QVERIFY(put(a.game.filePath(level), "stop before apply"));
  for (const auto step : {Stage::Queued, Stage::WaitingForSync, Stage::Checking,
                          Stage::Previewing, Stage::Applying}) {
    connect(service.get(), &InstanceAutomation::stageChanged, this, [this, step](QUuid, QDir, Stage current) {
      if (current == step) service.reset();
    });
    exitGame(a.game);
    QTRY_VERIFY(!service);
    QTRY_VERIFY(!manager->busy());
    QVERIFY(!remote.exists());
    createService();
  }
  connect(service.get(), &InstanceAutomation::previewReady, this, [this] { service.reset(); });
  exitGame(a.game);
  QTRY_VERIFY(!service);
  QVERIFY(!remote.exists());
  createService();
  exitGame(a.game);
  EXPECT_OUTCOME(a.game, Outcome::Synced);
  QCOMPARE(revisions(), 1);
}

void AutomationTest::serviceShutdown() {
  bindLocal();
  optIn(a.game, SyncMode::Upload);
  QVERIFY(put(a.game.filePath(level), "world"));
  connect(service.get(), &InstanceAutomation::stageChanged, this, [this](QUuid, QDir, Stage stage) {
    if (stage == Stage::Checking)
      QTimer::singleShot(0, this, [this] { service.reset(); });
  });
  exitGame(a.game);
  QTRY_VERIFY(!service);
  QTRY_VERIFY(!manager->busy());
  QVERIFY(!remote.exists());
  createService();
  exitGame(a.game);
  EXPECT_OUTCOME(a.game, Outcome::Synced);
  QCOMPARE(revisions(), 1);
  manager.reset();
  exitGame(a.game);
  EXPECT_OUTCOME(a.game, Outcome::Failed);
  QCOMPARE(revisions(), 1);
}
