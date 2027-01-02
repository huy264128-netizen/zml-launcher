#include "../assistant-entry/AssistantUi.hpp"
#include "Gui/SettingsPage.hpp"
#include "Gui/TopBar.hpp"
#include <QCheckBox>
#include <QLineEdit>
#include <QLockFile>
#include <QTabBar>
#include <QToolButton>
#include <qt6keychain/keychain.h>

using namespace launcher_test;

class ConfigEntryTest final : public QObject {
  Q_OBJECT
private slots:
  void assistant();
};

static void driveConfigLauncher() {
  const auto home = qEnvironmentVariable("ZML_TEST_HOME");
  if (home.isEmpty() || home != QDir::homePath() ||
      home + "/config" != qEnvironmentVariable("XDG_CONFIG_HOME") ||
      !QFileInfo::exists(home + "/.config-fixture"))
    qFatal("Only run this test with the disposable configuration fixture");
  QTimer::singleShot(0, QCoreApplication::instance(), [] {
    QApplication::setQuitOnLastWindowClosed(false);
    ConfigEntryTest test;
    QCoreApplication::exit(
        QTest::qExec(&test, QStringList{"assistant-config-entry"}));
  });
}
Q_COREAPP_STARTUP_FUNCTION(driveConfigLauncher)

namespace {
QByteArray get(const QString &path) {
  QFile in(path);
  return in.open(QIODevice::ReadOnly) ? in.readAll() : QByteArray{};
}
bool writeFixture(const QString &path, const QByteArray &data) {
  QFile out(path);
  return out.open(QIODevice::WriteOnly) && out.write(data) == data.size() &&
         out.flush();
}
QString preview(AssistantUi &ui) {
  auto *field = ui.card()
                    ? ui.card()->findChild<QPlainTextEdit *>("changePreview")
                    : nullptr;
  return field ? field->toPlainText() : QString{};
}
} // namespace

void ConfigEntryTest::assistant() {
  const auto home = qEnvironmentVariable("ZML_TEST_HOME");
  const bool en = qEnvironmentVariable("ZML_TEST_LANG") == "en";
  const bool first = qEnvironmentVariable("ZML_TEST_PHASE") == "create";
  QWidget *window = nullptr;
  for (auto *candidate : QApplication::topLevelWidgets())
    if (candidate->isVisible() && candidate->findChild<ChatPage *>())
      window = candidate;
  QVERIFY(window);
  window->resize(1280, 830);
  auto *tabs = window->findChild<QTabBar *>("launcherTabs");
  auto *page = window->findChild<ChatPage *>();
  auto *settings = window->findChild<SettingsPage *>("settingsPage");
  auto *top = window->findChild<TopBar *>();
  QVERIFY(tabs && page && settings && top);
  int index = -1;
  for (int i = 0; i < tabs->count(); ++i)
    if (tabs->tabText(i) == (en ? "Assistant" : "助手"))
      index = i;
  QVERIFY(index >= 0);
  const auto visit = [&] {
    QTest::mouseClick(tabs->window()->findChildren<QToolButton *>("dockButton").at(index), Qt::LeftButton);
  };
  visit();
  QTRY_VERIFY(page->isVisible());
  AssistantUi ui{page};
  QTRY_VERIFY(ui.ready() && ui.choose->isEnabled());
  const auto solo = home + "/game/instances/Solo";
  const auto json = solo + "/config/display.json";
  const auto toml = solo + "/defaultconfigs/visual.toml";
  const auto journal = solo + "/zml/assistant-config-undo.json";
  const QByteArray before =
      "{\"video\":{\"distance\":8},\"other\":\"not-for-model\"}\n";
  const QByteArray after = QByteArray(before).replace(":8", ":12");
  const QByteArray original = "[graphics]\r\nbloom = false # retained\r\n";
  const QByteArray changed = QByteArray(original).replace("false", "true");
  QCOMPARE(ui.picker->currentData().toString(), solo);
  auto *result = page->findChild<QLabel *>("instanceActionResult");
  auto *undo = page->findChild<QPushButton *>("undoConfigEdit");
  auto *approval = page->findChild<QComboBox *>("approvalMode");
  QVERIFY(result && undo && approval);
  if (first) {
    ui.choose->click();
    QTRY_VERIFY(settings->isVisible() &&
                settings->currentPageKey() == "assistant");
    auto *url = settings->findChild<QLineEdit *>("assistantBaseUrl");
    auto *stream = settings->findChild<QCheckBox *>("assistantStream");
    auto *models = settings->findChild<QComboBox *>("assistantModelCombo");
    auto *save = settings->findChild<QPushButton *>("saveAssistantSettings");
    QVERIFY(url && stream && models && save);
    const auto port = qEnvironmentVariable("ZML_TEST_PORT").toUShort();
    QVERIFY(port > 0);
    url->setText(QString("http://127.0.0.1:%1/v1").arg(port));
    stream->setChecked(false);
    QTRY_COMPARE(models->count(), 2);
    models->setCurrentIndex(models->findText("config-model"));
    QVERIFY(save->isEnabled());
    save->click();
    QVERIFY(confirmProfile(settings, true));
    QTRY_COMPARE(ui.choose->text(), "config-model  ▾");
    visit();
    QTRY_VERIFY(page->isVisible());

    ui.ask("decline a field read");
    QTRY_VERIFY(ui.card());
    QVERIFY(preview(ui).contains("other"));
    QVERIFY(ui.respond(false));
    QTRY_VERIFY(ui.view->toPlainText().endsWith("read declined"));
    QCOMPARE(get(json), before);
    QCOMPARE(get(toml), original);
    QVERIFY(!QFileInfo::exists(journal));

    ui.ask("inspect a field");
    QTRY_VERIFY(ui.card());
    QVERIFY(preview(ui).contains(en ? "editable keys" : "可编辑的配置键"));
    QVERIFY(preview(ui).contains("video.distance"));
    QVERIFY(ui.respond(true));
    QTRY_VERIFY(ui.view->toPlainText().endsWith("field checked"));
    QCOMPARE(ui.badge("inspect"), en ? "Succeeded" : "成功");

    for (const auto &id :
         QStringList{"decline", "busy", "stale", "accept", "again"}) {
      if (id == "accept") {
        approval->setCurrentIndex(1);
        QVERIFY(
            approval->toolTip().contains(en ? "Batch edits" : "批量配置变更"));
      }
      QCOMPARE(get(json), before);
      QCOMPARE(get(toml), original);
      QVERIFY(!QFileInfo::exists(journal));
      ui.ask("apply " + id);
      QTRY_VERIFY(ui.card());
      QCOMPARE(ui.badge(id), en ? "Awaiting approval" : "等待批准");
      QVERIFY(!ui.card()->findChild<QCheckBox *>("rememberApproval"));
      const auto text = preview(ui);
      QVERIFY(text.contains(en ? "plain text" : "明文保留"));
      QVERIFY(text.contains("config/display.json  [JSON]"));
      QVERIFY(text.contains("defaultconfigs/visual.toml  [TOML]"));
      QVERIFY(text.contains("video.distance  (integer)   8 → 12"));
      QVERIFY(text.contains("graphics.bloom  (bool)   false → true"));
      QCOMPARE(text.count("SHA-256"), 4);
      QVERIFY(!text.contains("not-for-model"));
      QLockFile lease(solo + "/zml/cloud-sync.lock");
      if (id == "busy")
        QVERIFY(lease.tryLock(0));
      if (id == "stale")
        QVERIFY(writeFixture(toml, original + "# external\n"));
      QVERIFY(ui.respond(id != "decline"));
      QTRY_VERIFY(ui.view->toPlainText().endsWith(id + " checked"));
      QTRY_VERIFY(ui.sessions->isEnabled());
      if (id == "busy")
        lease.unlock();
      if (id == "stale") {
        QCOMPARE(get(toml), original + "# external\n");
        QVERIFY(writeFixture(toml, original));
      }
      if (id == "accept" || id == "again") {
        QCOMPARE(ui.badge(id), en ? "Succeeded" : "成功");
        QCOMPARE(get(json), after);
        QCOMPARE(get(toml), changed);
        QVERIFY(!get(journal).isEmpty());
        QVERIFY(result->text().contains(en ? "Configuration files saved: 2" : "已保存 2"));
        QVERIFY(undo->isVisible() && undo->isEnabled());
        if (id == "accept") {
          undo->click();
          QTRY_VERIFY(ui.card());
          QVERIFY(preview(ui).contains("12 → 8"));
          QVERIFY(ui.respond(false));
          QCOMPARE(get(json), after);
          undo->click();
          QTRY_VERIFY(ui.card());
          QVERIFY(ui.respond(true));
          QTRY_VERIFY(!undo->isVisible());
          QCOMPARE(get(json), before);
          QCOMPARE(get(toml), original);
          QVERIFY(result->text().contains(en ? "Files restored: 2" : "恢复了 2"));
          QCOMPARE(approval->currentIndex(), 0);
        }
      } else {
        QCOMPARE(get(json), before);
        QCOMPARE(get(toml), original);
        QVERIFY(!QFileInfo::exists(journal));
        QVERIFY(!undo->isVisible());
      }
    }
  } else {
    QTRY_COMPARE(ui.choose->text(), "config-model  ▾");
    QTRY_VERIFY(undo->isVisible() && undo->isEnabled());
    QVERIFY(!ui.card() && ui.input->toPlainText().isEmpty());
    QVERIFY(undo->text().contains(en ? "Review and undo" : "核对并撤销"));
    QCOMPARE(get(json), after);
    QCOMPARE(get(toml), changed);
    // 重启后第一次点击只做本机预览。拒绝不能消耗持久化记录。
    undo->click();
    QTRY_VERIFY(ui.card());
    QVERIFY(preview(ui).contains("12 → 8"));
    QVERIFY(ui.respond(false));
    QTRY_VERIFY(undo->isEnabled());
    QCOMPARE(get(json), after);
    if (qEnvironmentVariable("ZML_TEST_PHASE") == "local") {
      undo->click();
      QTRY_VERIFY(ui.card());
      QVERIFY(preview(ui).contains("true → false"));
      QVERIFY(ui.respond(true));
      QTRY_VERIFY(!undo->isVisible());
      QCOMPARE(get(json), before);
      QCOMPARE(get(toml), original);
      QVERIFY(!QFileInfo::exists(journal));
    } else {
      ui.ask("undo last configuration batch");
      QTRY_VERIFY(ui.card());
      QVERIFY(preview(ui).contains(en ? "latest configuration batch"
                                      : "最近一批配置"));
      QVERIFY(ui.respond(true));
      QTRY_VERIFY(ui.card());
      QVERIFY(preview(ui).contains("12 → 8"));
      QVERIFY(preview(ui).contains("true → false"));
      QCOMPARE(ui.badge("restore"), en ? "Awaiting approval" : "等待批准");
      QVERIFY(ui.respond(true));
      QTRY_VERIFY(ui.view->toPlainText().endsWith("restored after restart"));
      QCOMPARE(ui.badge("restore"), en ? "Succeeded" : "成功");
      QCOMPARE(get(json), before);
      QCOMPARE(get(toml), original);
      QVERIFY(!QFileInfo::exists(journal));
      QVERIFY(!undo->isVisible());
      ui.ask("save again for local restore");
      QTRY_VERIFY(ui.card());
      QVERIFY(ui.respond(true));
      QTRY_VERIFY(ui.sessions->isEnabled() && undo->isVisible() && undo->isEnabled());
      QCOMPARE(ui.badge("forlocal"), en ? "Succeeded" : "成功");
      QVERIFY(ui.input->toPlainText().isEmpty() && !ui.card());
      QVERIFY(ui.view->toPlainText().contains(en ? "next request" : "未加入上下文"));
      QCOMPARE(get(json), after);
      QCOMPARE(get(toml), changed);
    }
  }
  QCOMPARE(QKeychain::fixture.reads, 0);
  QCOMPARE(QKeychain::fixture.writes, 0);
  auto *minimize = top->findChild<QToolButton *>("windowMinimizeButton");
  auto *close = top->findChild<QToolButton *>("windowCloseButton");
  QVERIFY(minimize && close);
  QTest::mousePress(top, Qt::LeftButton, {}, QPoint(5, 5));
  QTest::mouseMove(top, QPoint(21, 11));
  QTest::mouseRelease(top, Qt::LeftButton, {}, QPoint(21, 11));
  minimize->click();
  QVERIFY(window->isMinimized());
  window->showNormal();
  close->click();
  QVERIFY(!window->isVisible());
}

#include "ConfigEntryTest.moc"
