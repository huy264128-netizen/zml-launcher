#include "AutomationTest.hpp"
#include "Gui/InstanceAutomationDialog.hpp"
#include "Gui/InstanceSyncDialog.hpp"
#include "../../src/Gui/LauncherStyle_p.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QSpinBox>
#include <QTabWidget>
#include <QTreeWidget>

void AutomationTest::dialogControls() {
  bindLocal();
  {
    InstanceAutomationDialog unsaved(*service, a);
    unsaved.show();
    QVERIFY(QTest::qWaitForWindowExposed(&unsaved));
    auto *onExit = unsaved.findChild<QCheckBox *>("autoOnExit");
    QVERIFY(onExit && !onExit->isChecked());
    onExit->click();
    QTest::keyClick(&unsaved, Qt::Key_Escape);
    QCOMPARE(unsaved.result(), QDialog::Rejected);
    QCOMPARE(service->policy(a.game).value(), Policy{});
  }

  InstanceAutomationDialog dialog(*service, a);
  dialog.setStyleSheet(launcherStyle(dialog.palette()));
  dialog.show();
  QVERIFY(QTest::qWaitForWindowExposed(&dialog));
  auto *before = dialog.findChild<QCheckBox *>("autoBeforeDisable");
  auto *after = dialog.findChild<QCheckBox *>("autoOnExit");
  auto *interval = dialog.findChild<QSpinBox *>("autoInterval");
  auto *keep = dialog.findChild<QSpinBox *>("autoKeepFull");
  auto *sync = dialog.findChild<QComboBox *>("autoSync");
  auto *save = dialog.findChild<QPushButton *>("autoSave");
  auto *review = dialog.findChild<QPushButton *>("autoReview");
  QVERIFY(before && after && interval && keep && sync && save && review);
  before->click();
  after->click();
  interval->setValue(20);
  keep->setValue(7);
  sync->setCurrentIndex(sync->findData(int(SyncMode::Upload)));
  auto *details = dialog.findChild<QLabel *>("autoDestination");
  QVERIFY(details && details->text().contains(binding.channel.toString(QUuid::WithoutBraces)));
  QTRY_VERIFY(details->visibleRegion().boundingRect().height() >= details->fontMetrics().lineSpacing() * 3);
  const auto preview = qEnvironmentVariable("ZML_AUTOMATION_SCREENSHOT");
  if (!preview.isEmpty()) QVERIFY(dialog.grab().save(preview));
  QMessageBox::StandardButton answer = QMessageBox::No;
  int decisions = 0;
  int manual = 0;
  QTimer responses;
  connect(&responses, &QTimer::timeout, this, [&] {
    auto *active = QApplication::activeModalWidget();
    if (auto *box = qobject_cast<QMessageBox *>(active)) {
      const bool expected = box->objectName() == "automationConfirm" &&
                            box->defaultButton() == box->button(QMessageBox::No);
      ++decisions;
      box->button(answer)->click();
      QVERIFY(expected);
    } else if (active && active->objectName() == "instanceSyncDialog") {
      ++manual;
      active->close();
    }
  });
  responses.start(5);
  review->click();
  QTRY_COMPARE(manual, 1);
  QTest::mouseClick(save, Qt::LeftButton);
  QCOMPARE(decisions, 1);
  QVERIFY(dialog.isVisible());
  QCOMPARE(service->policy(a.game).value(), Policy{});
  answer = QMessageBox::Yes;
  QTest::mouseClick(save, Qt::LeftButton);
  QCOMPARE(decisions, 2);
  QCOMPARE(dialog.result(), QDialog::Accepted);
  const auto saved = service->policy(a.game);
  OK(saved);
  QCOMPARE(saved->sync, SyncMode::Upload);
  QVERIFY(saved->fullOnExit && saved->beforeDisable && !saved->beforeInstall);
  QCOMPARE(saved->intervalMinutes, 20);
  QCOMPARE(saved->keepFull, 7);
  QVERIFY(put(a.game.filePath(level), "ui-test-world"));
  exitGame(a.game);
  InstanceAutomationDialog status(*service, a);
  status.show();
  auto *stop = status.findChild<QPushButton *>("autoCancelTask");
  auto *retry = status.findChild<QPushButton *>("autoRetry");
  auto *reset = status.findChild<QPushButton *>("autoReset");
  auto *tabs = status.findChild<QTabWidget *>("automationTabs");
  auto *log = status.findChild<QTreeWidget *>("autoHistory");
  QVERIFY(stop && retry && reset && tabs && log);
  QVERIFY(stop->isVisible());
  stop->click();
  EXPECT_OUTCOME(a.game, Outcome::Cancelled);
  QVERIFY(!remote.exists());
  QVERIFY(retry->isVisible());
  retry->click();
  EXPECT_OUTCOME(a.game, Outcome::Synced);
  tabs->setCurrentIndex(1);
  QCOMPARE(log->topLevelItemCount(), 2);
  QVERIFY(log->topLevelItem(0)->text(2).contains("已同步"));
  answer = QMessageBox::No;
  reset->click();
  QCOMPARE(service->policy(a.game).value(), *saved);
  answer = QMessageBox::Yes;
  reset->click();
  QCOMPARE(service->policy(a.game).value(), Policy{});
  QCOMPARE(lc::snapshots(a.game)->size(), 1);
  QVERIFY(InstanceSync::binding(a.game)->has_value());
  responses.stop();
  status.close();
}

void AutomationTest::manualManifest() {
  bindLocal(false, true);
  a.version.minecraftVersion = "1.21.6";
  optIn(a.game, SyncMode::Upload);
  exitGame(a.game);
  EXPECT_OUTCOME(a.game, Outcome::Synced);
  const auto original = read(b.game.filePath("zml/config.json"));
  InstanceAutomationDialog policy(*service, b);
  QSignalSpy requested(&policy, &InstanceAutomationDialog::versionRequested);
  policy.show();
  auto *review = policy.findChild<QPushButton *>("autoReview");
  QVERIFY(review);
  review->click();
  QTRY_VERIFY(QApplication::activeModalWidget());
  auto *dialog = QApplication::activeModalWidget();
  QCOMPARE(dialog->objectName(), "instanceSyncDialog");
  auto *direction = dialog->findChild<QComboBox *>("syncDirection");
  auto *preview = dialog->findChild<QPushButton *>("previewInstanceSync");
  auto *apply = dialog->findChild<QPushButton *>("applyInstanceSync");
  auto *fill = dialog->findChild<QPushButton *>("useSyncManifest");
  QVERIFY(direction && preview && apply && fill);
  direction->setCurrentIndex(direction->findData(int(SyncDirection::Download)));
  QTRY_VERIFY(preview->isEnabled());
  preview->click();
  QTRY_VERIFY(apply->isEnabled());
  QTimer::singleShot(0, &policy, [] {
    auto *question = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
    QVERIFY(question);
    const auto name = question->objectName();
    question->button(QMessageBox::Yes)->click();
    QCOMPARE(name, "confirmInstanceSync");
  });
  apply->click();
  QTRY_VERIFY(fill->isVisible());
  QCOMPARE(requested.size(), 0);
  fill->click();
  QTRY_COMPARE(requested.size(), 1);
  QCOMPARE(requested.first().first().value<VersionSpec>().minecraftVersion, a.version.minecraftVersion);
  QCOMPARE(read(b.game.filePath("zml/config.json")), original);
  QCOMPARE(service->policy(b.game).value(), Policy{});
  QVERIFY(policy.isVisible());
}
