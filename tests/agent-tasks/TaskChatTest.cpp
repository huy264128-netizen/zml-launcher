#include "Gui/ChatPage.hpp"
#include "TaskScenario.hpp"
#include <QComboBox>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QtTest>
#include <utility>

using namespace zml::agent;

class TaskChatTest final : public QObject {
  Q_OBJECT
private slots:
  void throughComposerAndApprovalCard_data() {
    QTest::addColumn<bool>("stream");
    QTest::newRow("json") << false;
    QTest::newRow("sse") << true;
  }

  void throughComposerAndApprovalCard() {
    QFETCH(bool, stream);
    QNetworkProxy::setApplicationProxy(QNetworkProxy::NoProxy);
    QTemporaryDir profile, root;
    QVERIFY(profile.isValid() && root.isValid());
    const QDir game(root.filePath("instances/demo"));
    QVERIFY(game.mkpath("."));
    Server server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    Scheduler scheduler;
    InstanceTarget target{game.absolutePath(), "demo", "1.21"};
    target.identity =
        directoryIdentity(QFileInfo(game.path()).filesystemFilePath()).value();
    target.jniMetrics = scheduler.sample();
    int submissions = 0;
    target.controlRun = [&](const QJsonObject &, std::stop_token) {
      return ToolReview{"启动请求", "只在本机显示", "确认",
                        [&](QObject *, std::stop_token, ToolCompletion done) {
                          ++submissions;
                          done({{"status", "applied"},
                                {"kind", "run"},
                                {"action", "start"},
                                {"requestSubmitted", true}});
                        }};
    };
    AssistantSettings settings(QDir(profile.path()));
    settings.ensureLoaded();
    QTRY_COMPARE(settings.state(), AssistantSettings::State::Ready);
    QVERIFY(settings.apply({server.model(), stream, 5}, true));
    ChatPage page(settings);
    page.setInstanceSource([&] { return QList<InstanceTarget>{target}; });
    page.resize(1000, 690);
    page.show();
    auto *composer = page.findChild<QWidget *>("composer");
    QVERIFY(composer);
    auto *input = composer->findChild<QPlainTextEdit *>();
    auto *picker = page.findChild<QComboBox *>("chatInstance");
    auto *send = page.findChild<QPushButton *>("send");
    auto *receipt = page.findChild<QLabel *>("instanceActionResult");
    QVERIFY(input && picker && send && receipt);
    auto *messages = page.findChild<QWidget *>("chatMessages");
    QVERIFY(messages);
    // 接入 01 后，同一用例还核对实际工具卡上的提交、等待和完成状态。
    const bool transcript = messages->inherits("AssistantTranscript");
    const auto state = [&](const QString &id) -> QString {
      for (auto *row : messages->findChildren<QWidget *>("toolCall")) {
        if (row->property("toolCallId").toString() != id)
          continue;
        if (auto *badge = row->findChild<QLabel *>("toolCallState"))
          return badge->text();
      }
      return {};
    };
    QCOMPARE(picker->currentIndex(), 1);
    const auto ask = [&](QList<QByteArray> replies) {
      if (stream) {
        for (auto &body : replies) {
          // 流中的半条调用没有执行权，只有完整响应中的工具才可进入审批。
          const QByteArray delta =
              body == answer
                  ? R"({"type":"response.output_text.delta","delta":"done"})"
                  : R"({"type":"response.output_item.added","item":{"type":"function_call","name":"control_run","call_id":"partial","arguments":""}})";
          body = "data: " + delta +
                 "\n\ndata: {\"type\":\"response.completed\",\"response\":" +
                 body + "}\n\n";
        }
      }
      server.replies = std::move(replies);
      input->setPlainText("请采样当前实例");
      QTest::keyClick(input, Qt::Key_Return);
    };
    const auto review = [&]() -> AssistantCard * {
      for (auto *card : page.findChildren<AssistantCard *>("approvalCard"))
        if (card->isVisible())
          return card;
      return nullptr;
    };
    const auto decide = [&](bool accepted) {
      auto *button = review()->findChild<QPushButton *>(
          accepted ? "applyInstanceChange" : "declineInstanceChange");
      QVERIFY(button);
      button->click();
    };

    const auto sample = call("jni_metrics_async", "sample", {{"seconds", 3}});
    ask({batch({sample}), answer});
    QTRY_VERIFY(review());
    QCOMPARE(server.requests.first().value("stream").toBool(), stream);
    QCOMPARE(server.headers.first().contains("accept: text/event-stream"),
             stream);
    QVERIFY(scheduler.pending.isEmpty());
    auto *preview = review()->findChild<QPlainTextEdit *>("changePreview");
    QVERIFY(preview && preview->toPlainText().contains("采样秒数"));
    const auto definitions = server.requests.first()["tools"].toArray();
    QSet<QString> names;
    for (const auto &item : definitions)
      names.insert(item.toObject().value("name").toString());
    for (auto name : {"jni_metrics", "jni_metrics_async", "monitor", "wait",
                      "yield", "control_run"})
      QVERIFY(names.contains(name));
    QVERIFY(!names.contains("control_run_async"));
    QVERIFY(!names.contains("ask_user_async"));
    decide(false);
    QTRY_VERIFY(picker->isEnabled());
    QCOMPARE(output(server, "sample").value("status"), "declined");
    QVERIFY(scheduler.pending.isEmpty());

    const auto metrics = call("jni_metrics_async", "metrics", {{"seconds", 3}});
    ask({batch({metrics}), batch({call("yield", "collect")}), answer});
    QTRY_VERIFY(review());
    decide(true);
    QTRY_COMPARE(scheduler.pending.size(), 1);
    QTRY_COMPARE(server.requests.size(), 4);
    QVERIFY(!picker->isEnabled());
    QCOMPARE(output(server, "metrics").value("status"), "submitted");
    if (transcript) {
      QTRY_COMPARE(state("metrics"), "已提交");
      QTRY_COMPARE(state("collect"), "等待结果");
    }
    scheduler.pending.first().done({{"samples", 3}});
    QTRY_VERIFY(picker->isEnabled());
    const auto ready = output(server, "collect").value("results").toArray();
    QCOMPARE(ready.size(), 1);
    if (transcript) {
      QCOMPARE(state("metrics"), "成功");
      QCOMPARE(state("collect"), "成功");
    }
    QCOMPARE(
        ready.first().toObject().value("result").toObject().value("samples"),
        3);

    ask({batch({sample, call("yield", "pending")})});
    QTRY_VERIFY(review());
    decide(true);
    QTRY_COMPARE(scheduler.pending.size(), 2);
    const auto count = server.requests.size();
    send->click();
    QVERIFY(picker->isEnabled());
    QVERIFY(scheduler.pending.last().token.stop_requested());
    scheduler.pending.last().done({{"samples", "late-wave03-result-7cde"}});

    ask({batch({call("control_run", "launch", {{"action", "start"}})}),
         answer});
    QTRY_VERIFY(review());
    QCOMPARE(server.requests.size(), count + 1);
    QCOMPARE(submissions, 0);
    decide(true);
    QTRY_VERIFY(picker->isEnabled());
    QCOMPARE(submissions, 1);
    QCOMPARE(output(server, "launch").value("status"), "submitted");
    QVERIFY(receipt->text().contains("提交"));
    if (transcript)
      QCOMPARE(state("launch"), "已提交");
    const auto sent = QJsonDocument(server.requests.last()).toJson();
    QVERIFY(!sent.contains(root.path().toUtf8()));
    QVERIFY(!sent.contains("late-wave03-result-7cde"));
    QVERIFY(!sent.contains("只在本机显示"));

    picker->setCurrentIndex(0);
    ask({answer});
    QTRY_VERIFY(picker->isEnabled());
    QVERIFY(!server.requests.last().contains("tools"));
    QCOMPARE(submissions, 1);
    for (const auto &message : std::as_const(server.requests))
      QVERIFY(!QJsonDocument(message).toJson().contains("\"partial\""));
  }
};

QTEST_MAIN(TaskChatTest)
#include "TaskChatTest.moc"
