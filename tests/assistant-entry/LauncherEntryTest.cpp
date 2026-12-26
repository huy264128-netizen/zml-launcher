#include "AssistantUi.hpp"
#include "Gui/SettingsPage.hpp"
#include <QCheckBox>
#include <QLineEdit>
#include <QTabBar>
#include <qt6keychain/keychain.h>

using namespace launcher_test;

class LauncherEntryTest final : public QObject {
  Q_OBJECT

private slots:
  void assistant() {
    const bool english = qEnvironmentVariable("ZML_TEST_LANG") == "en";
    const QString root = qEnvironmentVariable("ZML_TEST_HOME");
    QWidget *window = nullptr;
    for (auto *widget : QApplication::topLevelWidgets())
      if (widget->isVisible() && widget->findChild<ChatPage *>())
        window = widget;
    QVERIFY(window);
    window->resize(1280, 820);
    auto *tabs = window->findChild<QTabBar *>("launcherTabs");
    auto *page = window->findChild<ChatPage *>();
    auto *settings = window->findChild<SettingsPage *>();
    QVERIFY(tabs && page && settings);
    QVERIFY(!page->isVisible());
    int index = -1;
    for (int i = 0; i < tabs->count(); ++i)
      if (tabs->tabText(i) == (english ? "Assistant" : "助手"))
        index = i;
    QVERIFY(index >= 0);
    auto visit = [tabs, index] {
      QTest::mouseClick(tabs, Qt::LeftButton, Qt::NoModifier,
                        tabs->tabRect(index).center());
    };
    visit();
    QTRY_VERIFY(page->isVisible());
    AssistantUi ui{page};
    QTRY_VERIFY(ui.ready() && ui.choose->isEnabled());
    QCOMPARE(ui.picker->currentData().toString(),
             root + "/game/instances/Solo");
    QCOMPARE(ui.sessions->text(), english ? "Conversations" : "会话");
    if (qEnvironmentVariable("ZML_TEST_PHASE") == "create") {
      QCOMPARE(ui.choose->text(), english ? "Select model  ▾" : "选择模型  ▾");
      ui.choose->click();
      QTRY_VERIFY(settings->isVisible() &&
                  settings->currentPageKey() == "assistant");
      auto *url = settings->findChild<QLineEdit *>("assistantBaseUrl");
      auto *stream = settings->findChild<QCheckBox *>("assistantStream");
      auto *models = settings->findChild<QComboBox *>("assistantModelCombo");
      auto *save = settings->findChild<QPushButton *>("saveAssistantSettings");
      QVERIFY(url && stream && models && save);
      const auto port = qEnvironmentVariable("ZML_TEST_PORT").toUShort();
      QVERIFY(port);
      url->setText(QString("http://127.0.0.1:%1/v1").arg(port));
      stream->setChecked(false);
      QTRY_COMPARE(models->count(), 2);
      models->setCurrentIndex(models->findText("test-model"));
      QVERIFY(save->isEnabled());
      save->click();
      QVERIFY(confirmProfile(settings, true));
      QTRY_COMPARE(ui.choose->text(), "test-model  ▾");
      visit();
      QTRY_VERIFY(page->isVisible());
      auto dialog = ui.conversations();
      QVERIFY(dialog && dialog->isVisible());
      auto *days = dialog->findChild<QComboBox *>("chatSessionRetention");
      auto *drafts = dialog->findChild<QCheckBox *>("chatSessionDrafts");
      auto *apply = dialog->findChild<QPushButton *>("chatSessionApply");
      QVERIFY(days && drafts && apply);
      QCOMPARE(days->currentData().toInt(), 0);
      days->setCurrentIndex(days->findData(7));
      drafts->click();
      answerConversationDialog(true);
      apply->click();
      QVERIFY(!apply->isEnabled());
      dialog->reject();
      QTRY_VERIFY(!dialog);
      ui.ask("first launch");
      QTRY_VERIFY(ui.view->toPlainText().endsWith("first answer"));
      QTRY_VERIFY(ui.sessions->isEnabled());
      ui.ask("inspect failure");
      QTRY_VERIFY(ui.card());
      QCOMPARE(ui.badge("read"), english ? "Awaiting approval" : "等待批准");
      QVERIFY(ui.respond(true));
      QTRY_VERIFY(ui.sessions->isEnabled());
      QCOMPARE(ui.badge("read"), english ? "Succeeded" : "成功");
      QVERIFY(ui.view->toPlainText().endsWith("private reply"));
      ui.input->setPlainText("saved draft");
    } else {
      QCOMPARE(ui.choose->text(), "test-model  ▾");
      QCOMPARE(ui.input->toPlainText(), "saved draft");
      QVERIFY(ui.view->toPlainText().contains("first launch"));
      QVERIFY(ui.view->toPlainText().contains("first answer"));
      QVERIFY(ui.view->toPlainText().contains("inspect failure"));
      QVERIFY(ui.view->toPlainText().contains(
          english ? "[Omitted for privacy or length]"
                  : "〔因隐私或长度限制已省略〕"));
      QVERIFY(!ui.view->toPlainText().contains("private reply"));
      QVERIFY(!ui.card() && !ui.row("read"));
      ui.send->click();
      QTRY_VERIFY(ui.view->toPlainText().endsWith("second answer"));
    }
    QCOMPARE(QKeychain::fixture.reads, 0);
    QCOMPARE(QKeychain::fixture.writes, 0);
    QVERIFY(window->close());
  }
};

// This source is linked only by tests/assistant-entry. Fail before main() can
// construct an AppContext if the disposable test profile is missing.
static void driveLauncher() {
  const auto root = qEnvironmentVariable("ZML_TEST_HOME");
  if (root.isEmpty() || root != QDir::homePath() ||
      root + "/config" != qEnvironmentVariable("XDG_CONFIG_HOME") ||
      !QFileInfo::exists(root + "/.entry-test"))
    qFatal("Launch this test via CTest with a disposable profile");
  QTimer::singleShot(0, QCoreApplication::instance(), [] {
    QApplication::setQuitOnLastWindowClosed(false);
    LauncherEntryTest test;
    QCoreApplication::exit(QTest::qExec(&test, QStringList{"assistant-entry"}));
  });
}
Q_COREAPP_STARTUP_FUNCTION(driveLauncher)

#include "LauncherEntryTest.moc"
