#include "../agent/Server.hpp"
#include "Gui/AssistantApprovalMenu.hpp"
#include "Gui/AssistantTranscript.hpp"
#include "Gui/ChatPage.hpp"
#include "Gui/MainWindow.hpp"
#include "Gui/TabManager.hpp"
#include <QMenu>
#include <QNetworkProxy>
#include <QtTest>
#include <qt6keychain/keychain.h>

using namespace zml::agent;
using State = AssistantTranscript::ToolState;

namespace {
QJsonObject call(QString name, QString id, QJsonObject args = {}) {
  return {{"type", "function_call"},
          {"name", name},
          {"call_id", id},
          {"arguments", QString::fromUtf8(QJsonDocument(args).toJson(
                            QJsonDocument::Compact))}};
}

QByteArray reply(const QJsonArray &output) {
  return QJsonDocument(QJsonObject{{"status", "completed"}, {"output", output}})
      .toJson(QJsonDocument::Compact);
}

QJsonObject textMessage(const QString &text) {
  return {{"type", "message"},
          {"content",
           QJsonArray{QJsonObject{{"type", "output_text"}, {"text", text}}}}};
}

QByteArray answer() {
  return reply(
      {textMessage("### 实例检查完成\n\n"
                   "| 项目 | 结果 |\n| --- | --- |\n| 游戏版本 | 1.21 |\n\n"
                   "```text\nrenderDistance:12\n```")});
}

struct Ui {
  QTemporaryDir profile, instance;
  Server server;
  AssistantSettings settings{QDir(profile.path())};
  InstanceTarget target;
  TabManager tabs;
  ChatPage *page = new ChatPage(settings);
  std::unique_ptr<MainWindow> window;
  AssistantTranscript *view = page->findChild<AssistantTranscript *>();
  AssistantApprovalMenu *approvals = page->findChild<AssistantApprovalMenu *>();
  QComboBox *mode = page->findChild<QComboBox *>("approvalMode");
  QPlainTextEdit *input = page->findChild<QPlainTextEdit *>();
  QPushButton *send = page->findChild<QPushButton *>("send");

  bool open(bool stream = false) {
    if (!profile.isValid() || !instance.isValid() ||
        !server.listen(QHostAddress::LocalHost))
      return false;
    target.directory = instance.path();
    target.name = "测试实例";
    target.minecraft = "1.21";
    target.info = {{"minecraft", "1.21"}};
    const auto id =
        directoryIdentity(QFileInfo(instance.path()).filesystemFilePath());
    if (!id)
      return false;
    target.identity = *id;
    settings.ensureLoaded();
    if (!settings.apply({server.model(), stream, 5}, true))
      return false;
    page->setInstanceSource([this] { return QList{target}; });
    tabs.createTab("首页", new QWidget);
    tabs.createTab("助手", page);
    window = std::make_unique<MainWindow>(tabs);
    window->resize(1000, 760);
    window->show();
    auto *bar = window->findChild<QTabBar *>("launcherTabs");
    if (!bar || bar->count() != 2 || bar->currentIndex() != 0)
      return false;
    QTest::mouseClick(bar, Qt::LeftButton, Qt::NoModifier,
                      bar->tabRect(1).center());
    QCoreApplication::processEvents();
    return view && approvals && mode && input && send && page->isVisible();
  }

  void ask(QList<QByteArray> responses) {
    server.replies = std::move(responses);
    input->setPlainText("帮我检查这个实例的配置");
    QTest::keyClick(input, Qt::Key_Return);
  }

  AssistantCard *review() const {
    for (auto *card : page->findChildren<AssistantCard *>("approvalCard"))
      if (card->isVisible())
        return card;
    return nullptr;
  }

  QFrame *row(const QString &id) const {
    for (auto *item : view->findChildren<QFrame *>("toolCall"))
      if (item->property("toolCallId").toString() == id)
        return item;
    return nullptr;
  }

  QAction *category(InstanceApproval approval) const {
    for (auto *item : approvals->menu()->actions())
      if (item->data().isValid() && item->data().toInt() == int(approval))
        return item;
    return nullptr;
  }

  bool screenshot(const QString &name) const {
    const auto path = qEnvironmentVariable("ZML_TRANSCRIPT_SHOTS");
    if (path.isEmpty())
      return true;
    QCoreApplication::processEvents();
    return window->grab().save(QDir(path).filePath(name + ".png"));
  }
};

State state(const QFrame *row) {
  return State(row->property("toolState").toInt());
}
} // namespace

class ChatPageTranscriptTest final : public QObject {
  Q_OBJECT
private slots:
  void initTestCase() {
    QNetworkProxy::setApplicationProxy(QNetworkProxy::NoProxy);
    QCOMPARE(QGuiApplication::platformName(), "offscreen");
  }

  void cleanup() {
    QCOMPARE(QKeychain::fixture.reads, 0);
    QCOMPARE(QKeychain::fixture.writes, 0);
    QCOMPARE(QKeychain::fixture.deletions, 0);
  }

  void parallelApprovals() {
    Ui ui;
    QVERIFY(ui.open());
    QCOMPARE(ui.mode->currentIndex(), 0);
    QVERIFY(ui.approvals->isVisible());
    ui.ask({reply({textMessage("先核对两项请求。"),
                   call("list_config", "first"), call("list_config", "second"),
                   call("instance_info", "info"), call("unknown", "bad")}),
            answer()});
    QTRY_VERIFY(ui.review());
    QCOMPARE(ui.view->findChildren<QFrame *>("toolCall").size(), 4);
    QVERIFY(ui.row("first") && ui.row("second") && ui.row("info") &&
            ui.row("bad"));
    QCOMPARE(state(ui.row("first")), State::AwaitingApproval);
    QCOMPARE(state(ui.row("second")), State::Queued);
    QVERIFY(ui.screenshot("approval"));
    QTest::keyClick(ui.page, Qt::Key_Escape);
    QTRY_VERIFY(ui.review());
    QCOMPARE(state(ui.row("first")), State::Declined);
    QCOMPARE(state(ui.row("second")), State::AwaitingApproval);
    auto *remember = ui.review()->findChild<QCheckBox *>("rememberApproval");
    QVERIFY(remember && !remember->isChecked());
    remember->click();
    ui.review()->findChild<QPushButton *>("applyInstanceChange")->click();
    QTRY_VERIFY(ui.view->toPlainText().contains("renderDistance:12"));
    QCOMPARE(state(ui.row("first")), State::Declined);
    QCOMPARE(state(ui.row("second")), State::Succeeded);
    QCOMPARE(state(ui.row("info")), State::Succeeded);
    QCOMPARE(state(ui.row("bad")), State::Failed);
    QCOMPARE(ui.view->toPlainText().count("先核对两项请求。"), 1);
    QCOMPARE(ui.server.requests.size(), 2);
    const auto requests = QJsonDocument(ui.server.requests.first()).toJson();
    for (const auto &tool : instanceTools(ui.target))
      QVERIFY2(requests.contains(tool.name.toUtf8()), qPrintable(tool.name));
    QVERIFY(requests.contains("ask_user"));
    QVERIFY(!QJsonDocument(ui.server.requests.last())
                 .toJson()
                 .contains(ui.instance.path().toUtf8()));
    QVERIFY(ui.screenshot("result"));
    auto *details =
        ui.row("info")->findChild<QToolButton *>("toggleToolResult");
    QVERIFY(details && details->isEnabled());
    auto *scroll = ui.view->verticalScrollBar();
    const auto before = scroll->value();
    details->click();
    auto *tree = ui.row("info")->findChild<QTreeWidget *>("toolResult");
    QVERIFY(tree && tree->isVisible());
    QCOMPARE(tree->topLevelItem(0)->text(0), "minecraft");
    QTRY_VERIFY(scroll->maximum() > before);
    QCOMPARE(scroll->value(), before);
    QVERIFY(ui.screenshot("expanded"));
    auto *revoke = ui.category(InstanceApproval::ReadFiles);
    QVERIFY(revoke && revoke->isEnabled());
    ui.input->setPlainText("未发送内容");
    const auto transcript = ui.view->toPlainText();
    revoke->trigger();
    QVERIFY(!ui.category(InstanceApproval::ReadFiles)->isEnabled());
    QCOMPARE(ui.input->toPlainText(), "未发送内容");
    QCOMPARE(ui.view->toPlainText(), transcript);
    ui.ask({reply({call("list_config", "again")}), answer()});
    QTRY_VERIFY(ui.review());
    ui.send->click();
    QTRY_VERIFY(!ui.review());
    QCOMPARE(state(ui.row("again")), State::Canceled);
    QVERIFY(ui.view->toPlainText().contains("本轮未加入上下文"));
    QCOMPARE(ui.input->toPlainText(), "帮我检查这个实例的配置");
  }

  void revokeFromAll() {
    Ui ui;
    QVERIFY(ui.open());
    auto *read = ui.category(InstanceApproval::ReadFiles);
    QVERIFY(read && !read->isEnabled());
    QVERIFY(!ui.category(InstanceApproval::Online));
    ui.mode->setCurrentIndex(1);
    auto *revoke = ui.category(InstanceApproval::ReadFiles);
    QVERIFY(revoke && revoke->isEnabled());
    auto *list = ui.approvals->menu();
    connect(list, &QMenu::aboutToShow, list, [list, revoke] {
      QTimer::singleShot(0, list, [list, revoke] {
        QTest::mouseClick(list, Qt::LeftButton, Qt::NoModifier,
                          list->actionGeometry(revoke).center());
      });
    });
    QTimer::singleShot(1000, list, &QMenu::close);
    QTest::mouseClick(ui.approvals, Qt::LeftButton);
    QTRY_COMPARE(ui.mode->currentIndex(), 0);
    QVERIFY(!ui.category(InstanceApproval::ReadFiles)->isEnabled());
    QVERIFY(ui.category(InstanceApproval::Logs)->isEnabled());
    QVERIFY(ui.category(InstanceApproval::DeleteFile)->isEnabled());
    ui.ask({reply({call("list_config", "read")}), answer()});
    QTRY_VERIFY(ui.review());
    QVERIFY(
        !ui.review()->findChild<QCheckBox *>("rememberApproval")->isChecked());
    auto *old = ui.review()->findChild<QPushButton *>("applyInstanceChange");
    ui.send->click();
    old->click();
    QTRY_VERIFY(!ui.review());
    QCOMPARE(ui.server.requests.size(), 1);
    QCOMPARE(state(ui.row("read")), State::Canceled);
    auto *reset = ui.page->findChild<QPushButton *>("newConversation");
    QVERIFY(reset->isEnabled());
    reset->click();
    QVERIFY(!ui.category(InstanceApproval::Logs)->isEnabled());
    QVERIFY(ui.view->isEmpty());
    ui.page->findChild<QComboBox *>("chatInstance")->setCurrentIndex(0);
    QVERIFY(!ui.approvals->isVisible() && !ui.mode->isVisible());
  }

  void streamAndRepeatedId() {
    Ui ui;
    QVERIFY(ui.open(true));
    const auto stream = [](const QByteArray &part, const QByteArray &final) {
      return "data: " +
             QJsonDocument(QJsonObject{{"type", "response.output_text.delta"},
                                       {"delta", QString::fromUtf8(part)}})
                 .toJson(QJsonDocument::Compact) +
             "\n\ndata: {\"type\":\"response.completed\",\"response\":" +
             final + "}\n\n";
    };
    ui.ask({stream("pref",
                   reply({textMessage("preface"), call("instance_info", "x")})),
            stream("later", reply({textMessage("next"), call("unknown", "x")})),
            stream("fin", reply({textMessage("**final**")}))});
    QTRY_VERIFY(ui.mode->isEnabled());
    const auto text = ui.view->toPlainText();
    QCOMPARE(text, "帮我检查这个实例的配置\n\npreface\n\nnext\n\nfinal");
    const auto calls = ui.view->findChildren<QFrame *>("toolCall");
    QCOMPARE(calls.size(), 2);
    QCOMPARE(calls.first()->property("toolCallId"),
             calls.last()->property("toolCallId"));
    QCOMPARE(state(calls.first()), State::Succeeded);
    QCOMPARE(state(calls.last()), State::Failed);
    QCOMPARE(ui.server.requests.size(), 3);
    auto *reset = ui.page->findChild<QPushButton *>("newConversation");
    reset->click();
    QCoreApplication::processEvents();
    QVERIFY(ui.view->isEmpty());
  }

  void asyncStopAndSwitch() {
    ToolCompletion late;
    Ui ui;
    ui.target.runStatus = [&late](QObject *, const QJsonObject &,
                                  std::stop_token, ToolCompletion complete) {
      late = std::move(complete);
    };
    QVERIFY(ui.open());
    ui.ask({reply({call("run_status", "r")})});
    QTRY_VERIFY(bool(late));
    QVERIFY(ui.row("r"));
    QCOMPARE(state(ui.row("r")), State::Running);
    ui.input->setPlainText("新草稿");
    ui.send->click();
    QCOMPARE(state(ui.row("r")), State::Canceled);
    late({{"phase", "late completion"}});
    QCoreApplication::processEvents();
    QCOMPARE(state(ui.row("r")), State::Canceled);
    QCOMPARE(ui.input->toPlainText(), "新草稿");
    QCOMPARE(ui.server.requests.size(), 1);
    ui.mode->setCurrentIndex(1);
    auto other = ui.server.model();
    other.name = "another-model";
    QVERIFY(ui.settings.apply({other, false, 5}, true));
    QVERIFY(ui.view->isEmpty());
    QCOMPARE(ui.input->toPlainText(), "新草稿");
    QCOMPARE(ui.mode->currentIndex(), 0);
    late({{"phase", "stale after reset"}});
    QCoreApplication::processEvents();
    QVERIFY(ui.view->isEmpty());
    QCOMPARE(ui.server.requests.size(), 1);
  }

  void sameToolCompletesOutOfOrder() {
    Ui ui;
    QHash<int, ToolCompletion> pending;
    ui.target.jniMetrics = [&pending](QObject *, const QJsonObject &args,
                                      std::stop_token, ToolCompletion done) {
      pending.insert(args["seconds"].toInt(), std::move(done));
    };
    QVERIFY(ui.open());
    ui.mode->setCurrentIndex(1);
    ui.ask({reply({call("jni_metrics", "one", {{"seconds", 1}}),
                   call("jni_metrics", "two", {{"seconds", 2}})}),
            answer()});
    QTRY_COMPARE(pending.size(), 2);
    QVERIFY(ui.row("one") && ui.row("two"));
    QCOMPARE(state(ui.row("one")), State::Running);
    QCOMPARE(state(ui.row("two")), State::Running);
    pending.take(2)({{"samples", 20}});
    QCOMPARE(state(ui.row("two")), State::Succeeded);
    QCOMPARE(state(ui.row("one")), State::Running);
    pending.take(1)({{"samples", 10}});
    QTRY_VERIFY(ui.mode->isEnabled());
    QCOMPARE(state(ui.row("one")), State::Succeeded);
    for (auto id : {"one", "two"}) {
      auto *row = ui.row(id);
      row->findChild<QToolButton *>("toggleToolResult")->click();
      auto *tree = row->findChild<QTreeWidget *>();
      QVERIFY(tree && tree->topLevelItemCount() == 1);
      QCOMPARE(tree->topLevelItem(0)->text(1),
               QString(id) == "one" ? "10" : "20");
    }
  }

  void themeAndNarrowWindow() {
    const auto original = QApplication::palette();
    const auto restore =
        qScopeGuard([&] { QApplication::setPalette(original); });
    Ui ui;
    QVERIFY(ui.open());
    ui.ask({reply({call("instance_info", "info")}), answer()});
    QTRY_VERIFY(ui.mode->isEnabled());
    ui.window->resize(720, 540);
    auto dark = original;
    dark.setColor(QPalette::Window, QColor("#20242b"));
    dark.setColor(QPalette::Base, QColor("#15181d"));
    dark.setColor(QPalette::AlternateBase, QColor("#343b45"));
    dark.setColor(QPalette::Button, QColor("#232831"));
    dark.setColor(QPalette::Text, QColor("#f1f3f5"));
    dark.setColor(QPalette::WindowText, QColor("#f1f3f5"));
    dark.setColor(QPalette::ButtonText, QColor("#f1f3f5"));
    dark.setColor(QPalette::Highlight, QColor("#6aafff"));
    dark.setColor(QPalette::Mid, QColor("#5b6674"));
    QApplication::setPalette(dark);
    // 滚动容器在正式 QSS 中是透明的，核对真正绘制的代码块和表格。
    QCoreApplication::processEvents();
    QVERIFY(ui.screenshot("dark-narrow"));
    auto *body =
        ui.view->findChildren<QTextEdit *>("assistantMessageBody").last();
    auto *doc = body->document();
    auto codeFill = dark.color(QPalette::AlternateBase);
    codeFill.setAlpha(156);
    QTRY_COMPARE(doc->find("renderDistance:12").blockFormat().background().color(), codeFill);
    QVERIFY(doc->find("1.21").currentTable());
    QCOMPARE(doc->find("1.21").currentTable()->format().borderBrush().color(),
             dark.color(QPalette::Mid));
    QTRY_COMPARE(ui.view->horizontalScrollBar()->maximum(), 0);
    QTRY_COMPARE(body->verticalScrollBar()->maximum(), 0);
    ui.window->resize(940, 870);
    QCoreApplication::processEvents();
    QVERIFY(ui.screenshot("dark-complete"));
  }

  void confirmSubmittedOnly() {
    int changes = 0;
    Ui ui;
    ui.target.controlRun = [&](const QJsonObject &, std::stop_token) {
      return ToolReview{"确认提交", "仅本机可见的预览", "确认",
                        [&](QObject *, std::stop_token, ToolCompletion done) {
                          ++changes;
                          done({{"status", "applied"},
                                {"requestSubmitted", true},
                                {"kind", "run"},
                                {"action", "start"}});
                        }};
    };
    QVERIFY(ui.open());
    ui.ask(
        {reply({call("control_run", "r", {{"action", "start"}})}), answer()});
    QTRY_VERIFY(ui.review());
    QVERIFY(ui.row("r"));
    QCOMPARE(state(ui.row("r")), State::AwaitingApproval);
    QCOMPARE(changes, 0);
    ui.review()->findChild<QPushButton *>("applyInstanceChange")->click();
    QTRY_VERIFY(ui.mode->isEnabled());
    QCOMPARE(changes, 1);
    QCOMPARE(state(ui.row("r")), State::Submitted);
    auto *receipt = ui.page->findChild<QLabel *>("instanceActionResult");
    QVERIFY(receipt->isVisible() && receipt->text().contains("提交"));
    const auto data = QJsonDocument(ui.server.requests.last()).toJson();
    QVERIFY(!data.contains(QString("仅本机可见的预览").toUtf8()));
    QVERIFY(!data.contains(ui.instance.path().toUtf8()));
    QVERIFY(!ui.view->toPlainText().contains("仅本机可见的预览"));
  }
};

QTEST_MAIN(ChatPageTranscriptTest)
#include "ChatPageTranscriptTest.moc"
