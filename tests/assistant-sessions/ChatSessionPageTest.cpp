#include "../agent/Server.hpp"
#include "Fixture.hpp"
#include "Gui/ChatPage.hpp"
#include "Gui/ChatSessionList.hpp"
#include <QCheckBox>
#include <QComboBox>
#include <QLineEdit>
#include <QListWidget>
#include <QLockFile>
#include <QMessageBox>
#include <QNetworkProxy>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTextEdit>
#include <QtTest>
using namespace session_fixture;

namespace {
const QByteArray answer =
    R"({"status":"completed","output":[{"type":"message","content":[{"type":"output_text","text":"fixture answer"}]}]})";
const QByteArray readCall =
    R"({"status":"completed","output":[{"type":"function_call","name":"read_log_errors","call_id":"demo-call","arguments":"{}"}]})";

struct Page {
  ChatPage widget;
  QComboBox *picker = widget.findChild<QComboBox *>("chatInstance");
  QComboBox *approval = widget.findChild<QComboBox *>("approvalMode");
  QPlainTextEdit *input = widget.findChild<QPlainTextEdit *>();
  QWidget *messages = widget.findChild<QWidget *>("chatMessages");
  QString transcript() const {
    if (auto *legacy = qobject_cast<QTextEdit *>(messages))
      return legacy->toPlainText();
    QStringList rows;
    for (auto *body :
         messages->findChildren<QTextEdit *>("assistantMessageBody"))
      rows << body->toPlainText();
    return rows.join("\n");
  }
  QPushButton *send = widget.findChild<QPushButton *>("send");
  QPushButton *fresh = widget.findChild<QPushButton *>("newConversation");
  QPushButton *history = widget.findChild<QPushButton *>("chatSessions");

  Page(AssistantSettings &settings, const QDir &profile,
       const QList<InstanceTarget> &targets = {})
      : widget(settings) {
    widget.setInstanceSource([targets] { return targets; });
    widget.setSessionDirectory(profile);
    widget.resize(950, 660);
    widget.show();
  }
  void persist() {
    history->click();
    QPointer<ChatSessionList> dialog = widget.findChild<ChatSessionList *>();
    QVERIFY(dialog && dialog->isVisible());
    auto *days = dialog->findChild<QComboBox *>("chatSessionRetention");
    auto *drafts = dialog->findChild<QCheckBox *>("chatSessionDrafts");
    auto *apply = dialog->findChild<QPushButton *>("chatSessionApply");
    QVERIFY(days && drafts && apply);
    days->setCurrentIndex(days->findData(30));
    drafts->setChecked(true);
    QTimer::singleShot(0, qApp, [] {
      auto *box =
          qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
      QVERIFY(box);
      box->button(QMessageBox::Yes)->click();
    });
    apply->click();
    QVERIFY(!apply->isEnabled());
    dialog->reject();
    QTRY_VERIFY(!dialog);
  }
  void openRecord(const QString &term) {
    history->click();
    QPointer<ChatSessionList> dialog = widget.findChild<ChatSessionList *>();
    QVERIFY(dialog && dialog->isVisible());
    dialog->findChild<QLineEdit *>("chatSessionSearch")->setText(term);
    QCOMPARE(dialog->findChild<QListWidget *>("chatSessionRows")->count(), 1);
    auto *open = dialog->findChild<QPushButton *>("chatSessionOpen");
    QVERIFY(open->isEnabled());
    open->click();
    QTRY_VERIFY(!dialog);
  }
  void ask(const QString &text) {
    input->setPlainText(text);
    QVERIFY(send->isEnabled());
    send->click();
  }
};
} // namespace

class ChatSessionPageTest final : public QObject {
  Q_OBJECT
private slots:
  void initTestCase() {
    QNetworkProxy::setApplicationProxy(QNetworkProxy::NoProxy);
  }

  void switchSameNameAndSend() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QDir profile(dir.path());
    QVERIFY(profile.mkpath("one/world") && profile.mkpath("two/world"));
    const auto a = instance(QDir(dir.filePath("one/world")));
    const auto b = instance(QDir(dir.filePath("two/world")));
    Server server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    server.replies = {answer, answer, answer, answer};
    AssistantSettings settings(profile);
    settings.ensureLoaded();
    QVERIFY(settings.apply({server.model(), false, 5}, true));
    Page page(settings, profile, {a, b});
    QCOMPARE(page.picker->currentIndex(), 1);
    page.persist();
    page.approval->setCurrentIndex(1);
    page.ask("alpha question");
    QTRY_VERIFY(page.transcript().endsWith("fixture answer"));
    page.ask("alpha continuation");
    QTRY_COMPARE(server.requests.size(), 2);
    QTRY_VERIFY(page.send->text() != "停止");
    QVERIFY(QJsonDocument(server.requests.last())
                .toJson()
                .contains("alpha question"));
    QVERIFY(!server.requests.last().value("tools").toArray().isEmpty());
    page.input->setPlainText("first draft");
    page.picker->setCurrentIndex(2);
    QCOMPARE(page.approval->currentIndex(), 0);
    QVERIFY(page.input->toPlainText().isEmpty());
    page.ask("beta question");
    QTRY_VERIFY(page.transcript().endsWith("fixture answer"));
    QCOMPARE(server.requests.size(), 3);
    QVERIFY(!QJsonDocument(server.requests.last())
                 .toJson()
                 .contains("alpha question"));
    page.input->setPlainText("second draft");
    page.approval->setCurrentIndex(1);
    page.openRecord("alpha question");
    QCOMPARE(page.approval->currentIndex(), 0);
    QCOMPARE(page.picker->currentData().toString(), a.directory);
    QCOMPARE(page.input->toPlainText(), "first draft");
    QVERIFY(page.transcript().contains("alpha continuation"));
    QVERIFY(!page.transcript().contains("beta question"));
    QCOMPARE(server.requests.size(), 3);
    page.send->click();
    QTRY_COMPARE(server.requests.size(), 4);
    QTRY_VERIFY(page.send->text() != "停止");
    auto sent = QJsonDocument(server.requests.last()).toJson();
    QVERIFY(sent.contains("first draft") && !sent.contains("fixture answer") &&
            !sent.contains("alpha question") &&
            !sent.contains("beta question"));
    QVERIFY(!sent.contains(dir.path().toUtf8()));
    const auto data = read(dir);
    QVERIFY(!data.contains(dir.path().toUtf8()) && !data.contains("dummy"));
    QVERIFY(data.contains("second draft"));
    page.openRecord("beta question");
    QCOMPARE(page.picker->currentData().toString(), b.directory);
    QCOMPARE(page.input->toPlainText(), "second draft");
    page.fresh->click();
    QVERIFY(page.transcript().isEmpty());
    QVERIFY(page.input->toPlainText().isEmpty());
  }

  void storageFailureDoesNotSend() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QDir profile(dir.path());
    Server server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    server.replies = {answer};
    AssistantSettings settings(profile);
    settings.ensureLoaded();
    QVERIFY(settings.apply({server.model(), false, 5}, true));
    Page page(settings, profile);
    page.persist();
    const auto before = read(dir);
    QLockFile lock(path(dir) + ".lock");
    QVERIFY(lock.tryLock(0));
    page.ask("retry message");
    QVERIFY(page.history->text().contains("⚠"));
    QCOMPARE(page.input->toPlainText(), "retry message");
    QVERIFY(page.send->isEnabled() && page.transcript().isEmpty());
    QCOMPARE(read(dir), before);
    QVERIFY(server.requests.isEmpty());
    page.fresh->click();
    QVERIFY(!page.input->isReadOnly());
    QCOMPARE(page.input->toPlainText(), "retry message");
    QCOMPARE(read(dir), before);
    QVERIFY(server.requests.isEmpty());
    lock.unlock();
    page.send->click();
    QTRY_VERIFY(page.transcript().endsWith("fixture answer"));
    QCOMPARE(server.requests.size(), 1);
    QVERIFY(!page.history->text().contains("⚠"));
    QVERIFY(read(dir).contains("retry message"));
    QVERIFY(lock.tryLock(0));
    page.fresh->click();
    QVERIFY(page.history->text().contains("⚠"));
    QVERIFY(page.transcript().contains("fixture answer"));
    QVERIFY(!page.input->isReadOnly());
    lock.unlock();
    page.fresh->click();
    QVERIFY(page.transcript().isEmpty() && !page.input->isReadOnly());
    QCOMPARE(server.requests.size(), 1);
  }

  void changeServiceDoesNotReplay() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QDir profile(dir.path());
    Server first, second;
    QVERIFY(first.listen(QHostAddress::LocalHost));
    QVERIFY(second.listen(QHostAddress::LocalHost));
    first.replies = {answer};
    second.replies = {answer};
    AssistantSettings settings(profile);
    settings.ensureLoaded();
    QVERIFY(settings.apply({first.model(), false, 5}, true));
    Page page(settings, profile);
    page.persist();
    page.ask("original conversation");
    QTRY_VERIFY(page.transcript().endsWith("fixture answer"));
    page.input->setPlainText("typed now");
    QVERIFY(settings.apply({second.model(), false, 5}, true));
    QCOMPARE(page.input->toPlainText(), "typed now");
    QVERIFY(page.transcript().isEmpty() && second.requests.isEmpty());
    page.send->click();
    QTRY_VERIFY(page.transcript().endsWith("fixture answer"));
    QCOMPARE(second.requests.size(), 1);
    QCOMPARE(second.requests.first()["input"].toArray().size(), 1);
    QVERIFY(!QJsonDocument(second.requests.first())
                 .toJson()
                 .contains("original conversation"));
    page.openRecord("original conversation");
    QVERIFY(page.transcript().contains("original conversation"));
    QVERIFY(page.input->isReadOnly() && !page.send->isEnabled());
    QCOMPARE(second.requests.size(), 1);
    page.fresh->click();
    QVERIFY(!page.input->isReadOnly() && page.transcript().isEmpty());
    QCOMPARE(first.requests.size(), 1);
  }

  void temporaryProfileHasIndependentScope() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QDir profile(dir.path());
    Server server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    server.replies = {answer, answer, answer};
    auto local = server.model();
    local.apiKey.clear();
    AssistantSettings settings(profile);
    settings.ensureLoaded();
    QVERIFY(settings.apply({local, false, 5}));
    QTRY_VERIFY(settings.configured());
    const auto savedId = settings.activeProfileId();
    QVERIFY(!savedId.isNull());
    Page page(settings, profile);
    page.persist();
    page.ask("saved context");
    QTRY_VERIFY(page.transcript().endsWith("fixture answer"));

    // 切到相同端点与模型的临时配置也更换绑定。不能把上一份历史带到新会话。
    page.input->setPlainText("new draft");
    QVERIFY(settings.apply({local, false, 5}, true));
    QVERIFY(settings.activeProfileId().isNull());
    QVERIFY(page.transcript().isEmpty());
    QCOMPARE(page.input->toPlainText(), "new draft");
    page.send->click();
    QTRY_VERIFY(page.transcript().endsWith("fixture answer"));
    QCOMPARE(server.requests.size(), 2);
    QCOMPARE(server.requests.last()["input"].toArray().size(), 1);
    QVERIFY(!QJsonDocument(server.requests.last()).toJson().contains("saved context"));
    page.openRecord("saved context");
    QVERIFY(page.input->isReadOnly());
    QVERIFY(settings.selectProfile(savedId));
    QTRY_VERIFY(!settings.busy());
    page.openRecord("saved context");
    QVERIFY(!page.input->isReadOnly());
    page.ask("after reopen");
    QTRY_COMPARE(server.requests.size(), 3);
    QTRY_VERIFY(page.transcript().endsWith("fixture answer"));
    QCOMPARE(server.requests.last()["input"].toArray().size(), 1);
  }

  void sensitiveDraftCannotCrossServices() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QDir profile(dir.path());
    Server one, two;
    QVERIFY(one.listen(QHostAddress::LocalHost) &&
            two.listen(QHostAddress::LocalHost));
    auto original = one.model();
    original.apiKey = "fake-unit-k";
    AssistantSettings settings(profile);
    settings.ensureLoaded();
    QVERIFY(settings.apply({original, false, 5}, true));
    Page page(settings, profile);
    page.persist();
    page.input->setPlainText("text fake-unit-k here");
    QVERIFY(settings.apply({two.model(), false, 5}, true));
    QVERIFY(page.input->toPlainText().isEmpty());
    QVERIFY(!read(dir).contains("fake-unit-k"));
    QVERIFY(one.requests.isEmpty() && two.requests.isEmpty());
  }

  void restartDuringReview() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QDir profile(dir.path());
    QVERIFY(profile.mkpath("instances/A"));
    const auto a = instance(QDir(dir.filePath("instances/A")));
    Server server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    server.replies = {readCall};
    auto local = server.model();
    local.apiKey.clear();
    {
      AssistantSettings settings(profile);
      settings.ensureLoaded();
      QVERIFY(settings.apply({local, false, 5}));
      Page page(settings, profile, {a});
      page.persist();
      page.ask("check diagnostics");
      QTRY_VERIFY(page.widget.findChild<AssistantCard *>("approvalCard"));
      QVERIFY(!page.history->isEnabled());
      page.input->setPlainText("next draft");
      QCOMPARE(server.requests.size(), 1);
      // 仍等待审批，读取独立快照模拟进程在此处退出。
      ChatSessions crash;
      QVERIFY(crash.open(profile));
      QVERIFY(crash.selected()->turns.last().interrupted);
      QVERIFY(!read(dir).contains("read_log_errors") &&
              !read(dir).contains("demo-call"));
    }
    {
      AssistantSettings settings(profile);
      Page page(settings, profile, {a});
      QTRY_VERIFY(settings.configured());
      QCOMPARE(page.picker->currentIndex(), 1);
      QVERIFY(page.transcript().contains("中断"));
      QCOMPARE(page.input->toPlainText(), "next draft");
      QCOMPARE(page.approval->currentIndex(), 0);
      QVERIFY(!page.widget.findChild<AssistantCard *>());
      QCOMPARE(server.requests.size(), 1);
      server.replies = {answer};
      page.send->click();
      QTRY_COMPARE(server.requests.size(), 2);
      QTRY_VERIFY(page.transcript().endsWith("fixture answer"));
      const auto sent = QJsonDocument(server.requests.last()).toJson();
      QVERIFY(!sent.contains("check diagnostics") &&
              sent.contains("next draft"));
    }
    QVERIFY(profile.rename("instances/A", "instances/old"));
    QVERIFY(profile.mkpath("instances/A"));
    AssistantSettings settings(profile);
    Page page(settings, profile, {instance(QDir(dir.filePath("instances/A")))});
    QTRY_VERIFY(settings.configured());
    QCOMPARE(page.picker->currentIndex(), 0);
    QVERIFY(page.transcript().contains("check diagnostics"));
    QVERIFY(page.input->isReadOnly() && !page.send->isEnabled());
    QCOMPARE(server.requests.size(), 2);
  }
};

QTEST_MAIN(ChatSessionPageTest)
#include "ChatSessionPageTest.moc"
