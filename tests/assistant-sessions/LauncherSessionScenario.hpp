#pragma once
#include "../agent/Server.hpp"
#include "Gui/ChatSessionList.hpp"

// 由 tests/offline
// 的合成实例、下载器和回环认证夹具调用，走生产页面注册和真实顶栏。
namespace launcher_test {
inline void chatSessions(Scenario &scenario) {
  scenario.context.OnlineProfiles.clear();
  QVERIFY(scenario.seed() && scenario.open());
  auto *page = scenario.window->findChild<ChatPage *>();
  auto &settings = scenario.context.assistantSettings();
  QVERIFY(page &&
          settings.state() == zml::agent::AssistantSettings::State::Unloaded);
  QVERIFY(scenario.visit(page));
  QTRY_COMPARE(settings.state(), zml::agent::AssistantSettings::State::Ready);
  auto *input = page->findChild<QPlainTextEdit *>();
  auto *picker = page->findChild<QComboBox *>("chatInstance");
  auto *history = page->findChild<QPushButton *>("chatSessions");
  auto *clear = page->findChild<QPushButton *>("newConversation");
  auto *send = page->findChild<QPushButton *>("send");
  QVERIFY(input && picker && history && clear && send);
  QCOMPARE(picker->currentData().toString(), scenario.game.absolutePath());

  Server server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  server.replies = {
      R"({"status":"completed","output":[{"type":"message","content":[{"type":"output_text","text":"local answer"}]}]})"};
  QVERIFY(settings.apply({server.model(), false, 5}, true));
  history->click();
  QPointer<ChatSessionList> dialog = page->findChild<ChatSessionList *>();
  QVERIFY(dialog && dialog->isVisible());
  auto *days = dialog->findChild<QComboBox *>("chatSessionRetention");
  auto *drafts = dialog->findChild<QCheckBox *>("chatSessionDrafts");
  auto *apply = dialog->findChild<QPushButton *>("chatSessionApply");
  QVERIFY(days && days->isEnabled() && drafts && apply);
  days->setCurrentIndex(days->findData(7));
  drafts->click();
  QTimer::singleShot(0, qApp, [] {
    auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
    QVERIFY(box);
    box->button(QMessageBox::Yes)->click();
  });
  apply->click();
  QVERIFY(!apply->isEnabled());
  dialog->reject();
  QTRY_VERIFY(!dialog);

  input->setPlainText("launcher question");
  QTest::keyClick(input, Qt::Key_Return);
  QTRY_COMPARE(server.requests.size(), 1);
  QTRY_VERIFY(history->isEnabled());
  input->setPlainText("launcher draft");
  clear->click();
  QVERIFY(input->toPlainText().isEmpty());
  history->click();
  dialog = page->findChild<ChatSessionList *>();
  QVERIFY(dialog);
  dialog->findChild<QLineEdit *>("chatSessionSearch")
      ->setText("launcher question");
  auto *preview = dialog->findChild<QTextEdit *>("chatSessionPreview");
  QVERIFY(preview && preview->toPlainText().contains("local answer"));
  dialog->findChild<QPushButton *>("chatSessionOpen")->click();
  QTRY_VERIFY(!dialog);
  QCOMPARE(input->toPlainText(), "launcher draft");
  QCOMPARE(picker->currentData().toString(), scenario.game.absolutePath());
  QCOMPARE(server.requests.size(), 1);
  QVERIFY(scenario.downloads.attempts.isEmpty());
  const auto data = read(
      scenario.context.launcherProfileDir.filePath("assistant-sessions.json"));
  QVERIFY(data.contains("launcher draft") && !data.contains("dummy") &&
          !data.contains(scenario.game.absolutePath().toUtf8()));
}
} // namespace launcher_test
