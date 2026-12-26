#include "Fixture.hpp"
#include "Gui/ChatPage.hpp"
#include <QComboBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QtTest>
#include <atomic>

using namespace crash_test;

namespace {
struct Chat {
  QTemporaryDir profile;
  Server server;
  AssistantSettings settings{QDir(profile.path())};
  InstanceTarget target;
  ChatPage page{settings};
  QComboBox *picker = page.findChild<QComboBox *>("chatInstance");
  QPlainTextEdit *input = page.findChild<QPlainTextEdit *>();
  QPushButton *send = page.findChild<QPushButton *>("send");

  bool start(const InstanceTarget &item) {
    if (!profile.isValid() || !server.listen(QHostAddress::LocalHost) ||
        !picker || !input || !send)
      return false;
    settings.ensureLoaded();
    if (!settings.apply({server.model(), false, 8}, true))
      return false;
    target = item;
    page.setInstanceSource([this] { return QList<InstanceTarget>{target}; });
    page.resize(960, 680);
    page.show();
    return picker->currentIndex() == 1;
  }

  void ask(QList<QByteArray> responses) {
    server.replies = std::move(responses);
    input->setPlainText("分析这个合成实例的失败证据");
    send->click();
  }

  AssistantCard *review() const {
    for (auto *card : page.findChildren<AssistantCard *>("approvalCard"))
      if (card->isVisible())
        return card;
    return nullptr;
  }

  QString preview() const {
    const auto *text =
        review() ? review()->findChild<QPlainTextEdit *>("changePreview")
                 : nullptr;
    return text ? text->toPlainText() : QString{};
  }

  void decide(bool accept) {
    QVERIFY(review());
    auto *button = review()->findChild<QPushButton *>(
        accept ? "applyInstanceChange" : "declineInstanceChange");
    QVERIFY(button);
    button->click();
  }
};
} // namespace

class ChatDiagnosisTest : public QObject {
  Q_OBJECT
private slots:
  void approvedSummaryOnly() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QDir game(dir.filePath("instances/demo"));
    QVERIFY(put(game, report,
                header + "java.lang.OutOfMemoryError: Java heap space\nJVM "
                         "Flags: NEVER_SEND\n"));
    QVERIFY(
        put(game, "logs/latest.log",
            "[main/ERROR] MixinApplyError\nERROR --accessToken NEVER_SEND\n"));
    const auto run = failedRun();
    auto target = targetFor(game);
    std::atomic_int checks = 0;
    int sessions = 0, samples = 0;
    target.java = [&] {
      ++checks;
      return QJsonObject{{"matchedMajor", 21}};
    };
    target.diagnosticRun = [&] {
      ++sessions;
      return run;
    };
    target.jniMetrics = [&](QObject *, const auto &, auto,
                            ToolCompletion done) {
      ++samples;
      done({});
    };
    Chat chat;
    QVERIFY(chat.start(target));
    QVERIFY(queryApproval("diagnose_crash", {}) == InstanceApproval::Logs);
    QVERIFY(!changeApproval("diagnose_crash", {}));
    chat.ask({call(), answer});
    QTRY_VERIFY(chat.review());
    QCOMPARE(chat.server.requests.size(), 1);
    const auto definitions =
        QJsonDocument(chat.server.requests.first()["tools"].toArray()).toJson();
    QVERIFY(definitions.contains("diagnose_crash") &&
            definitions.contains("read_log_errors") &&
            definitions.contains("log_summary") &&
            definitions.contains("jni_metrics"));
    for (const auto *term : {"latest.log", "crash-reports", "hs_err_pid",
                             "launcher_log.txt", "127.0.0.1"})
      QVERIFY2(chat.preview().contains(term), term);
    QCOMPARE(checks.load(), 0);
    QCOMPARE(sessions, 0);
    chat.decide(false);
    QTRY_COMPARE(chat.server.requests.size(), 2);
    QTRY_VERIFY(chat.picker->isEnabled());
    QCOMPARE(output(chat.server)["status"], "declined");
    QCOMPARE(checks.load(), 0);
    QCOMPARE(sessions, 0);
    chat.ask({call(), answer});
    QTRY_VERIFY(chat.review());
    chat.decide(true);
    QTRY_COMPARE(chat.server.requests.size(), 4);
    QTRY_VERIFY(chat.picker->isEnabled());
    const auto result = output(chat.server);
    QCOMPARE(checks.load(), 1);
    QCOMPARE(sessions, 2);
    QCOMPARE(samples, 0);
    QCOMPARE(result["sources"].toObject()["correlation"], "processWindow");
    QCOMPARE(result["currentChecks"]
                 .toObject()["check_java"]
                 .toObject()["matchedMajor"]
                 .toInt(),
             21);
    QVERIFY(result["findings"].toObject().contains("mixin"));
    QVERIFY(result["findings"].toObject().contains("outOfMemory"));
    const auto body = compact(chat.server.requests.last());
    for (const auto &forbidden :
         QList<QByteArray>{"NEVER_SEND", "Java heap space", "412365",
                           run.id.toString(QUuid::WithoutBraces).toUtf8(),
                           game.path().toUtf8()})
      QVERIFY(!body.contains(forbidden));
  }

  void neoForgeSequenceThroughChat() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QDir game(dir.filePath("instances/neo"));
    QVERIFY(put(
        game, "logs/latest.log",
        "[10:10:18] [main/ERROR] OutOfMemoryError\n"
        "[10:20:24] [main/ERROR] Failed to initialize LWJGL\n"
        "[10:20:27] [main/ERROR] java.lang.NullPointerException: NEVER_SEND\n"
        "    at "
        "net.neoforged.fml.earlydisplay.DisplayWindow.showError(DisplayWindow."
        "java:42)\n"));
    QVERIFY(put(game, "launcher_log.txt", "Process exited with code 1\n"));
    auto run = failedRun();
    run.status["mode"] = "graalvm";
    run.nativeImageExecuted = true;
    auto target = targetFor(game);
    target.info["loaders"] = QJsonObject{{"NeoForge", "21.1.62"}};
    target.diagnosticRun = [&] { return run; };
    Chat chat;
    QVERIFY(chat.start(target));
    chat.ask({call(), answer});
    QTRY_VERIFY(chat.review());
    chat.decide(true);
    QTRY_COMPARE(chat.server.requests.size(), 2);
    QTRY_VERIFY(chat.picker->isEnabled());
    const auto summary = output(chat.server);
    QCOMPARE(summary["assessment"], "orderedSignals");
    const auto order =
        summary["failureSequence"].toObject()["latestLog"].toObject();
    QCOMPARE(order["firstLine"].toInt(), 2);
    QCOMPARE(order["laterLine"].toInt(), 3);
    QVERIFY(!summary["findings"].toObject().contains("outOfMemory"));
    QVERIFY(compact(summary).contains("普通 JVM") &&
            !compact(summary).contains("NEVER_SEND"));
    run.nativeImageExecuted = false;
    chat.ask({call(), answer});
    QTRY_VERIFY(chat.review());
    chat.decide(true);
    QTRY_COMPARE(chat.server.requests.size(), 4);
    QTRY_VERIFY(chat.picker->isEnabled());
    const auto training = output(chat.server);
    QCOMPARE(training["run_status"].toObject()["nativeImageExecuted"], false);
    QVERIFY(!compact(training).contains("普通 JVM"));
  }

  void runtimeApprovalIsIndependent() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QDir game(dir.path());
    auto target = targetFor(game);
    auto run = failedRun();
    run.status = {{"phase", "Running"},
                  {"active", true},
                  {"processStarted", true},
                  {"elapsedMs", 12000},
                  {"jniMonitorActive", true}};
    target.diagnosticRun = [&] { return run; };
    int samples = 0;
    target.jniMetrics = [&](QObject *, const auto &, auto,
                            ToolCompletion done) {
      ++samples;
      done({{"samples", 1},
            {"windowMs", 0},
            {"latest", QJsonObject{{"heapUsed", 7800}, {"threads", 9}}}});
    };
    Chat chat;
    QVERIFY(chat.start(target));
    chat.ask({call("jni_metrics"), call(), answer});
    QTRY_VERIFY(chat.preview().contains("垃圾回收"));
    QCOMPARE(samples, 0);
    chat.decide(true);
    QTRY_VERIFY(chat.preview().contains("crash-reports"));
    QCOMPARE(samples, 1);
    chat.decide(true);
    QTRY_COMPARE(chat.server.requests.size(), 3);
    QTRY_VERIFY(chat.picker->isEnabled());
    const auto first = output(chat.server);
    QCOMPARE(first["jni_metrics"]
                 .toObject()["latest"]
                 .toObject()["heapUsed"]
                 .toInt(),
             7800);
    QVERIFY(first["findings"].toObject().isEmpty());
    // 下一条用户消息重建工具表，不能复用上一次批准的指标。
    chat.ask({call("jni_metrics"), call(), answer});
    QTRY_VERIFY(chat.preview().contains("垃圾回收"));
    chat.decide(false);
    QTRY_VERIFY(chat.preview().contains("crash-reports"));
    chat.decide(true);
    QTRY_COMPARE(chat.server.requests.size(), 6);
    QTRY_VERIFY(chat.picker->isEnabled());
    QCOMPARE(samples, 1);
    QVERIFY(!output(chat.server).contains("jni_metrics"));
    QCOMPARE(output(chat.server)["run_status"].toObject()["state"], "active");
  }

  void restoreRebindsCurrentChecks() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    auto target = targetFor(QDir(dir.path()));
    Chat chat;
    auto run = failedRun();
    run.status = {{"phase", "Running"},
                  {"active", true},
                  {"jniMonitorActive", true},
                  {"processStarted", true},
                  {"elapsedMs", 12000}};
    target.diagnosticRun = [&] { return run; };
    target.java = [] { return QJsonObject{{"requiredMajor", 17}}; };
    target.jniMetrics = [](QObject *, const auto &, auto, ToolCompletion done) {
      done({{"samples", 1}, {"latest", QJsonObject{{"heapUsed", 100}}}});
    };
    // 仅在确认卡片通过后替换内存里的合成设置，不写入或还原任何实际文件。
    target.changeInstance = [&](const QJsonObject &, std::stop_token) {
      return ToolReview{"合成恢复", "synthetic-restore", "确认",
                        [&](QObject *, std::stop_token, ToolCompletion done) {
                          chat.target.java = [] {
                            return QJsonObject{{"requiredMajor", 21}};
                          };
                          done({{"status", "applied"},
                                {"kind", "instance"},
                                {"action", "restore"}});
                        }};
    };
    QVERIFY(chat.start(target));
    chat.ask(
        {call("jni_metrics"),
         call("manage_instance", {{"action", "restore"}, {"from", "s123"}}),
         call(), answer});
    QTRY_VERIFY(chat.preview().contains("垃圾回收"));
    chat.decide(true);
    QTRY_VERIFY(chat.preview().contains("synthetic-restore"));
    chat.decide(true);
    QTRY_VERIFY(chat.preview().contains("crash-reports"));
    chat.decide(true);
    QTRY_COMPARE(chat.server.requests.size(), 4);
    QTRY_VERIFY(chat.picker->isEnabled());
    const auto result = output(chat.server);
    QCOMPARE(result["currentChecks"]
                 .toObject()["check_java"]
                 .toObject()["requiredMajor"]
                 .toInt(),
             21);
    QVERIFY(!result.contains("jni_metrics"));
  }

  void changedInstanceWhileReviewing() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QDir root(dir.path());
    const QDir game(dir.filePath("instances/demo"));
    QVERIFY(put(game, "logs/latest.log", "ERROR MixinApplyError\n"));
    auto target = targetFor(game);
    std::atomic_int checks = 0;
    target.java = [&] {
      ++checks;
      return QJsonObject{};
    };
    Chat chat;
    QVERIFY(chat.start(target));
    chat.ask({call(), answer});
    QTRY_VERIFY(chat.review());
    QVERIFY(root.rename("instances/demo", "instances/previous"));
    QVERIFY(put(game, "logs/latest.log", "ERROR OutOfMemoryError\n"));
    chat.target = targetFor(game);
    chat.page.reloadInstances();
    QTRY_VERIFY(!chat.review());
    QCOMPARE(checks.load(), 0);
    QCOMPARE(chat.server.requests.size(), 1);
    QVERIFY(!compact(chat.server.requests.last()).contains("OutOfMemoryError"));
  }
};

QTEST_MAIN(ChatDiagnosisTest)
#include "ChatDiagnosisTest.moc"
