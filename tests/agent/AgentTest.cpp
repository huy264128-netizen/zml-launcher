#include "Agent/Agent.hpp"
#include "Agent/Stream.hpp"
#include "Gui/ChatPage.hpp"
#include "Gui/AssistantTranscript.hpp"
#include "Gui/MainWindow.hpp"
#include "Gui/SettingsPage.hpp"
#include "Gui/TabManager.hpp"
#include "Server.hpp"
#include <QtTest>
#include <atomic>

using namespace zml::agent;

namespace {
const QByteArray calls =
    "{\"status\":\"completed\",\"error\":null,\"output\":["
    "{\"type\":\"function_call\",\"name\":\"inspect\",\"call_id\":\"a\","
    "\"arguments\":\"{\\\"id\\\":1}\"},"
    "{\"type\":\"function_call\",\"name\":\"inspect\",\"call_id\":\"b\","
    "\"arguments\":\"{\\\"id\\\":2}\"}]}";
const QByteArray answer =
    R"({"status":"completed","error":null,"output":[{"type":"message","content":[{"type":"output_text","text":"done"}]}]})";
const ToolDefinition inspect{"inspect", "read", "{}"};

} // namespace

class AgentTest : public QObject {
  Q_OBJECT
private slots:
  void responses() {
    Server server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    server.replies = {calls, answer};
    Agent agent(server.model());
    Tool handler = [](const QJsonObject &args, std::stop_token) {
      if (args["id"] == 1)
        QThread::msleep(20);
      return QString::number(args["id"].toInt());
    };
    QVERIFY(agent.addTool(inspect, handler));
    QVERIFY(!agent.addTool(inspect, handler));
    QSignalSpy done(&agent, &Agent::finished);
    History h;
    QVERIFY(h.append({Role::User, "test"}));
    QVERIFY(agent.start(h, {{.requiredTool = "inspect"}}));
    QVERIFY(!agent.start(h));
    QTRY_COMPARE(done.size(), 1);
    QCOMPARE(done.first().first().toString(), "done");
    QCOMPARE(server.requests.size(), 2);
    QVERIFY(server.headers.first().startsWith("post /v1/responses "));
    QVERIFY(server.headers.first().contains("authorization: bearer dummy"));
    QVERIFY(server.requests.first().contains("tool_choice"));
    QVERIFY(!server.requests.last().contains("tool_choice"));
    auto input = server.requests.last()["input"].toArray();
    QCOMPARE(input.size(), 5);
    QCOMPARE(input.at(3).toObject()["output"].toString(), "1");
    QCOMPARE(input.at(4).toObject()["call_id"].toString(), "b");
    QCOMPARE(agent.history().messages().size(), 5);
  }

  void approvalQueue() {
    Server server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    Agent agent(server.model());
    std::atomic_int reads = 0;
    QVERIFY(agent.addTool(
        inspect,
        [&](const QJsonObject &args, auto) {
          ++reads;
          return QString("result-%1").arg(args["id"].toInt());
        },
        [](const auto &) { return true; }));
    QSignalSpy finished(&agent, &Agent::finished);
    QSignalSpy canceled(&agent, &Agent::canceled);
    QSignalSpy failed(&agent, &Agent::failed);
    History history;
    QVERIFY(history.append({Role::User, "inspect"}));
    server.replies = {calls, answer};
    QVERIFY(agent.start(history));
    QTRY_COMPARE(finished.size(), 1);
    QCOMPARE(reads.load(), 0);
    QVERIFY(
        !QJsonDocument(server.requests.last()).toJson().contains("result-"));

    QList<ApprovalReply> pending;
    bool selected = true;
    RunOptions options{.timeoutMs = 650,
                       .stillSelected = [&] { return selected; },
                       .authorize =
                           [&](const QString &name, const QJsonObject &args,
                               ApprovalReply reply) {
                             QCOMPARE(name, "inspect");
                             QCOMPARE(args["id"].toInt(), pending.size() + 1);
                             pending.append(std::move(reply));
                           }};
    server.replies = {calls, answer};
    QVERIFY(agent.start(history, options));
    QTRY_COMPARE(pending.size(), 1);
    QTest::qWait(options.timeoutMs + 60);
    QCOMPARE(failed.size(), 0);
    const auto first = pending.first();
    first(true);
    first(false);
    QCOMPARE(pending.size(), 2);
    QCOMPARE(reads.load(), 0);
    pending.last()(false);
    pending.last()(true);
    QTRY_COMPARE(finished.size(), 2);
    QCOMPARE(reads.load(), 1);
    auto input = server.requests.last()["input"].toArray();
    QCOMPARE(input.at(3).toObject()["output"].toString(), "result-1");
    QVERIFY(input.at(4).toObject()["output"].toString().contains("declined"));

    pending.clear();
    server.replies = {calls};
    QVERIFY(agent.start(history, options));
    QTRY_COMPARE(pending.size(), 1);
    const auto stale = pending.first();
    agent.cancel();
    pending.clear();
    server.replies = {calls};
    QVERIFY(agent.start(history, options));
    QTRY_COMPARE(pending.size(), 1);
    stale(true);
    QCOMPARE(pending.size(), 1);
    selected = false;
    pending.first()(true);
    QCOMPARE(canceled.size(), 2);
    QCOMPARE(reads.load(), 1);
    QCOMPARE(server.requests.size(), 6);
    QVERIFY(agent.history().buildContext());
  }

  void lateChangeCompletion() {
    Server server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    const auto steps =
        QJsonDocument::fromJson(calls).object()["output"].toArray();
    for (const auto &step : steps)
      server.replies.append(
          QJsonDocument(QJsonObject{{"status", "completed"},
                                    {"output", QJsonArray{step}}})
              .toJson());
    server.replies.append(answer);
    Agent agent(server.model());
    QList<ToolCompletion> callbacks;
    QVERIFY(agent.addReviewedTool(inspect, [&](const auto &, auto) {
      return ToolReview{"step", "local", "ok",
                        [&](QObject *, std::stop_token, ToolCompletion done) {
                          callbacks.append(std::move(done));
                        }};
    }));
    connect(&agent, &Agent::reviewRequested, &agent,
            [&] { agent.decideReview(true); });
    QSignalSpy finished(&agent, &Agent::finished);
    QSignalSpy committed(&agent, &Agent::reviewFinished);
    History history;
    QVERIFY(history.append({Role::User, "two changes"}));
    QVERIFY(agent.start(history));
    QTRY_COMPARE(callbacks.size(), 1);
    const auto first = callbacks.first();
    first({{"status", "applied"}, {"step", 1}});
    QTRY_COMPARE(callbacks.size(), 2);
    first({{"status", "failed"}, {"error", "stale"}});
    QCOMPARE(committed.size(), 1);
    callbacks.last()({{"status", "applied"}, {"step", 2}});
    QTRY_COMPARE(finished.size(), 1);
    QCOMPARE(committed.size(), 2);
    QCOMPARE(server.requests.size(), 3);
    const auto output = server.requests.last()["input"]
                            .toArray()
                            .last()
                            .toObject()["output"]
                            .toString();
    QCOMPARE(QJsonDocument::fromJson(output.toUtf8()).object()["step"].toInt(),
             2);
  }

  void gemini() {
    Server server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    server.replies = {
        R"({"candidates":[{"finishReason":"STOP","content":{"parts":[{"functionCall":{"name":"inspect","args":{}},"thoughtSignature":"opaque"},{"functionCall":{"name":"missing","id":"x","args":{}}}]}}]})",
        R"({"candidates":[{"finishReason":"STOP","content":{"parts":[{"text":"done"}]}}]})"};
    Agent agent(server.model(Protocol::Gemini));
    QVERIFY(agent.addTool(inspect, [](auto, auto) -> QString { throw 1; }));
    QSignalSpy done(&agent, &Agent::finished);
    History h;
    QVERIFY(h.append({Role::User, "test"}));
    QVERIFY(
        agent.start(h, {{.foreground = "rules", .requiredTool = "inspect"}}));
    QTRY_COMPARE(done.size(), 1);
    QVERIFY(server.headers.first().startsWith(
        "post /v1/models/test:generatecontent "));
    QVERIFY(server.headers.first().contains("x-goog-api-key: dummy"));
    QVERIFY(server.requests.first().contains("toolConfig"));
    QVERIFY(!server.requests.last().contains("toolConfig"));
    QVERIFY(server.requests.last().contains("systemInstruction"));
    const auto contents = server.requests.last()["contents"].toArray();
    QCOMPARE(contents.size(), 3);
    QCOMPARE(contents.at(1)
                 .toObject()["parts"]
                 .toArray()
                 .first()
                 .toObject()["thoughtSignature"]
                 .toString(),
             "opaque");
    const auto results = contents.last().toObject()["parts"].toArray();
    QCOMPARE(results.size(), 2);
    QVERIFY(!results.first().toObject()["functionResponse"].toObject().contains(
        "id"));
    QCOMPARE(results.last()
                 .toObject()["functionResponse"]
                 .toObject()["id"]
                 .toString(),
             "x");
    for (const auto &result : results)
      QVERIFY(result.toObject()["functionResponse"]
                  .toObject()["response"]
                  .toObject()["output"]
                  .toString()
                  .contains("error"));
  }

  void limitsAndCancel() {
    Server server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    server.replies = {calls, answer};
    Agent agent(server.model());
    QSignalSpy failed(&agent, &Agent::failed),
        canceled(&agent, &Agent::canceled), done(&agent, &Agent::finished);
    History h;
    QVERIFY(h.append({Role::User, "test"}));
    QVERIFY(agent.start(h, {.maxToolRounds = 0}));
    QTRY_COMPARE(failed.size(), 1);
    QVERIFY(agent.history().buildContext());
    QCOMPARE(agent.history().messages().size(), 4);
    QVERIFY(agent.start(h));
    agent.cancel();
    QCOMPARE(canceled.size(), 1);
    QVERIFY(agent.start(h));
    QTRY_COMPARE(done.size(), 1);
    QVERIFY(agent.start(h, {.timeoutMs = 100}));
    QTRY_COMPARE(failed.size(), 2);
    QCOMPARE(done.size(), 1);
    QCOMPARE(server.requests.size(), 3);
  }

  void cancelRunningTools() {
    Server server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    server.replies = {calls, answer};
    Agent agent(server.model());
    auto started = std::make_shared<std::atomic_bool>(false);
    auto stopped = std::make_shared<std::atomic_bool>(false);
    QVERIFY(
        agent.addTool(inspect, [started, stopped](auto, std::stop_token token) {
          *started = true;
          while (!token.stop_requested())
            QThread::msleep(1);
          *stopped = true;
          return QStringLiteral("late");
        }));
    QSignalSpy done(&agent, &Agent::finished);
    History h;
    QVERIFY(h.append({Role::User, "test"}));
    QVERIFY(agent.start(h));
    QTRY_VERIFY(started->load());
    agent.cancel();
    QVERIFY(agent.history().buildContext());
    QCOMPARE(agent.history().messages().size(), 4);
    QVERIFY(agent.start(h));
    QTRY_VERIFY(stopped->load());
    QTRY_COMPARE(done.size(), 1);
    QCOMPARE(agent.history().messages().size(), 2);
    QCOMPARE(agent.history().messages().last().text, "done");
    QCOMPARE(server.requests.size(), 2);
  }

  void asyncToolLifetime() {
    Server server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    Agent agent(server.model());
    QMap<int, ToolCompletion> pending;
    QList<QPointer<QObject>> owners;
    QVERIFY(
        agent.addAsyncTool(inspect, [&](QObject *owner, const QJsonObject &args,
                                        std::stop_token, ToolCompletion done) {
          QCOMPARE(QThread::currentThread(), agent.thread());
          owners.append(owner);
          pending.insert(args["id"].toInt(), std::move(done));
        }));
    QSignalSpy finished(&agent, &Agent::finished),
        cancelled(&agent, &Agent::canceled), failed(&agent, &Agent::failed);
    History history;
    QVERIFY(history.append({Role::User, "query"}));
    server.replies = {calls, answer};
    QVERIFY(agent.start(history));
    QTRY_COMPARE(pending.size(), 2);
    pending.value(2)({{"value", 2}});
    pending.value(2)({{"value", "duplicate"}});
    QCOMPARE(server.requests.size(), 1);
    pending.value(1)({{"value", QString(25000, 'x')}});
    QTRY_COMPARE(finished.size(), 1);
    const auto results = server.requests.last()["input"].toArray();
    QCOMPARE(results.size(), 5);
    QVERIFY(results.at(3).toObject()["output"].toString().contains("error"));
    QCOMPARE(results.at(4).toObject()["output"].toString(), R"({"value":2})");
    QTRY_VERIFY(owners.first().isNull() && owners.last().isNull());

    pending.clear();
    server.replies = {calls, answer};
    QVERIFY(agent.start(history));
    QTRY_COMPARE(pending.size(), 2);
    agent.cancel();
    QCOMPARE(cancelled.size(), 1);
    QVERIFY(agent.history().buildContext());
    QVERIFY(agent.start(history));
    for (const auto &late : std::as_const(pending))
      late({{"value", "late"}});
    QTRY_COMPARE(finished.size(), 2);
    QCOMPARE(agent.history().messages().size(), 2);
    QVERIFY(!QJsonDocument(server.requests.last()).toJson().contains("late"));

    pending.clear();
    bool selected = true;
    server.replies = {calls};
    QVERIFY(agent.start(history, {.stillSelected = [&] { return selected; }}));
    QTRY_COMPARE(pending.size(), 2);
    selected = false;
    for (const auto &result : std::as_const(pending))
      result({{"value", "stale"}});
    QCOMPARE(cancelled.size(), 2);
    QCOMPARE(server.requests.size(), 5);
    pending.clear();
    server.replies = {calls};
    QVERIFY(agent.start(history, {.timeoutMs = 500}));
    QTRY_COMPARE(pending.size(), 2);
    QTRY_COMPARE(failed.size(), 1);
    QTRY_VERIFY(owners.last().isNull());
    QVERIFY(agent.history().buildContext());
    QCOMPARE(server.requests.size(), 6);
  }

  void replayScope() {
    Model model{Protocol::Responses, QUrl("https://example.org/v1"), "test"};
    auto response = QJsonDocument::fromJson(calls).object();
    auto items = response["output"].toArray();
    items.prepend(
        QJsonObject{{"type", "reasoning"}, {"encrypted_content", "opaque"}});
    response["output"] = items;
    auto message = model.decode(response);
    QVERIFY(message);
    History history;
    QVERIFY(history.append(*message));
    QVERIFY(history.append({Role::Tool, "1", {}, "a"}));
    QVERIFY(history.append({Role::Tool, "2", {}, "b"}));
    auto request = history.buildContext();
    QVERIFY(request);
    auto body = model.encode(*request);
    QVERIFY(body);
    QCOMPARE(body->value("input").toArray().size(), 5);
    model.name = "another";
    body = model.encode(*request);
    QVERIFY(body);
    QCOMPARE(body->value("input").toArray().size(), 4);
    QVERIFY(!QJsonDocument(*body).toJson().contains("opaque"));
  }

  void fragmented() {
    Stream stream(Protocol::Responses);
    const QByteArray event =
        ":ping\r\nevent: response.output_text.delta\r\ndata: "
        "{\"type\":\"response.output_text.delta\",\r\ndata: "
        "\"delta\":\"你好\"}\r\n\r\n";
    QString text;
    for (char byte : event) {
      auto part = stream.feed(QByteArray(1, byte));
      QVERIFY(part);
      text += *part;
    }
    QCOMPARE(text, "你好");
    QVERIFY(!stream.feed({}, true));
    Stream invalid(Protocol::Gemini);
    QVERIFY(!invalid.feed("data: broken\n\n"));
  }

  void streamedTools() {
    Server server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    server.replies = {
        "data: {\"type\":\"response.completed\",\"response\":" +
            calls.simplified() + "}\n\n",
        "data: "
        "{\"type\":\"response.output_text.delta\",\"delta\":\"done\"}\n\ndata: "
        "{\"type\":\"response.completed\",\"response\":" +
            answer + "}\n\n"};
    Agent agent(server.model());
    QVERIFY(agent.addTool(inspect,
                          [](auto, auto) { return QStringLiteral("result"); }));
    History h;
    QVERIFY(h.append({Role::User, "test"}));
    QSignalSpy done(&agent, &Agent::finished), delta(&agent, &Agent::textDelta);
    QVERIFY(agent.start(h, {.stream = true}));
    QTRY_COMPARE(done.size(), 1);
    QCOMPARE(delta.size(), 1);
    QCOMPARE(delta.first().first().toString(), "done");
    QCOMPARE(server.requests.size(), 2);
    QVERIFY(server.requests.first()["stream"].toBool());
    QVERIFY(server.requests.last()["stream"].toBool());
    QCOMPARE(agent.history().messages().size(), 5);
  }

  void geminiStream() {
    Server server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    const QByteArray chunk =
        R"(data: {"candidates":[{"content":{"parts":[{"thought":true,"text":"hidden"},{"text":"答"}]}}]}

data: {"candidates":[{"content":{"parts":[{"text":"案"}]},"finishReason":"STOP"}]}

)";
    server.replies = {chunk, chunk};
    Agent agent(server.model(Protocol::Gemini));
    History h;
    QVERIFY(h.append({Role::User, "test"}));
    QSignalSpy done(&agent, &Agent::finished), cancel(&agent, &Agent::canceled);
    QString text;
    connect(&agent, &Agent::textDelta, this,
            [&](const QString &delta) { text += delta; });
    QVERIFY(agent.start(h, {.stream = true}));
    QTRY_COMPARE(done.size(), 1);
    QCOMPARE(text, "答案");
    QCOMPARE(done.first().first().toString(), "答案");
    QVERIFY(server.headers.first().startsWith(
        "post /v1/models/test:streamgeneratecontent?alt=sse "));
    connect(&agent, &Agent::textDelta, &agent, &Agent::cancel);
    QVERIFY(agent.start(h, {.stream = true}));
    QTRY_COMPARE(cancel.size(), 1);
    QCOMPARE(done.size(), 1);
    QCOMPARE(agent.history().messages().size(), 1);
  }

  void instanceQueries() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    QVERIFY(QDir(temp.path()).mkdir("logs"));
    QFile log(temp.filePath("logs/latest.log"));
    QVERIFY(log.open(QIODevice::WriteOnly));
    log.write("player-PRIVATE ERROR OutOfMemoryError\nERROR\n");
    log.close();
    InstanceTarget target{temp.path(), "demo", "1.20.1"};
    target.mods = [] {
      QList<InstalledModRecord> mods;
      for (int i = 0; i < 25; ++i) {
        InstalledModRecord mod;
        mod.fileName = "PRIVATE.jar";
        mod.modIds = {QString::number(i)};
        mod.displayName = "mod" + QString::number(i);
        mod.version = "1";
        mods.append(mod);
      }
      mods[0].modIds = {"sodium", "Sodium"};
      mods[1].modIds = {"SODIUM"};
      return mods;
    };
    QHash<QString, ToolSpec> tools;
    for (auto tool : instanceTools(target))
      tools.insert(tool.name, tool);
    const auto search = tools.value("search_mods");
    auto first = search.invoke({});
    QCOMPARE(first["total"].toInt(), 25);
    QCOMPARE(first["nextOffset"].toInt(), 20);
    QCOMPARE(search.invoke({{"offset", 20}})["mods"].toArray().size(), 5);
    QCOMPARE(search.invoke({{"query", "Sodium"}})["total"].toInt(), 2);
    QVERIFY(!QJsonDocument(first).toJson().contains("PRIVATE"));
    for (auto bad : QList<QJsonObject>{{{"offset", -1}},
                                       {{"offset", 1.5}},
                                       {{"offset", "3"}},
                                       {{"query", false}},
                                       {{"query", QString(81, 'a')}},
                                       {{"directory", "other"}}})
      QVERIFY(search.invoke(bad).contains("error"));
    const auto repeated = tools["duplicate_mods"].invoke({});
    QCOMPARE(repeated["total"].toInt(), 1);
    QCOMPARE(
        repeated["repeatedIds"].toArray().first().toObject()["files"].toInt(),
        2);
    auto summary = tools["log_summary"].invoke({});
    QCOMPARE(summary["occurrences"].toObject()["ERROR"].toInt(), 2);
    QVERIFY(!QJsonDocument(summary).toJson().contains("PRIVATE"));
    QVERIFY(tools["log_summary"].invoke({{"path", "other"}}).contains("error"));
    QVERIFY(log.remove());
    QVERIFY(tools["log_summary"].invoke({}).contains("error"));
  }

  void modelValidation() {
    Model model{Protocol::Responses, {}, "demo", "token"};
    for (auto url :
         {"", "ftp://localhost/v1", "http://localhost/v1",
          "http://example.org/v1", "https://user:secret@example.org/v1",
          "https://@example.org/v1", "https://example.org/v1?k=v",
          "https://example.org/v1#", "https://example.org:0/",
          "https://example.org/v1/responses/", "https://example.org/../v1",
          "https://example.org/v1/chat/completions"}) {
      model.baseUrl = QUrl(url, QUrl::StrictMode);
      QVERIFY2(!model.validate(), url);
    }
    for (auto url : {"https://example.org/v1", "http://127.0.0.1/v1/",
                     "http://[::1]:7777/v1"}) {
      model.baseUrl = QUrl(url);
      QVERIFY2(model.validate(), url);
    }
    model.baseUrl = QUrl("http://127.0.0.1/");
    QCOMPARE(model.endpoint().path(), "/responses");
    model.baseUrl = QUrl("https://example.org/v1///");
    QCOMPARE(model.endpoint().path(), "/v1/responses");
    model.apiKey = "bad\r\nvalue";
    QVERIFY(!model.validate());
    model.apiKey = {};
    model.protocol = Protocol::Gemini;
    model.name = "models/bad/name";
    QVERIFY(!model.validate());
    model.name = "models/test-1.2";
    QVERIFY(model.validate());
    QCOMPARE(model.endpoint(true).path(),
             "/v1/models/test-1.2:streamGenerateContent");
    AssistantConfig config{model};
    config.timeoutSeconds = 0;
    QVERIFY(!config.validate());
    config.timeoutSeconds = AssistantConfig::maxTimeoutSeconds + 1;
    QVERIFY(!config.validate());
  }

  void switchingModels() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    Server first, second;
    QVERIFY(first.listen(QHostAddress::LocalHost));
    QVERIFY(second.listen(QHostAddress::LocalHost));
    AssistantSettings settings(QDir(dir.path()));
    ChatPage page(settings);
    page.show();
    auto *input = page.findChild<QPlainTextEdit *>();
    auto *output = page.findChild<AssistantTranscript *>();
    auto *choose = page.findChild<QPushButton *>("chooseModel");
    auto *send = page.findChild<QPushButton *>("send");
    QVERIFY(input && output && choose && send);
    AssistantConfig initial{first.model(), false};
    QVERIFY(settings.apply(initial, true));
    first.replies = {answer};
    input->setPlainText("private");
    send->click();
    QTRY_VERIFY(output->toPlainText().endsWith("done"));
    QVERIFY(!first.requests.first().contains("stream"));

    // 相同服务仅调整超时时保留密钥和历史。
    AssistantConfig updated = settings.current();
    updated.timeoutSeconds = 2;
    QVERIFY(settings.apply(updated, true));
    QCOMPARE(settings.current().model.apiKey, "dummy");
    QVERIFY(output->toPlainText().contains("private"));

    input->setPlainText("pending");
    send->click();
    QTRY_COMPARE(first.requests.size(), 2);
    QVERIFY(!choose->isEnabled());
    QCOMPARE(first.requests.last()["input"].toArray().size(), 3);
    input->setPlainText("draft");
    auto next = second.model();
    next.name = "second-model";
    next.apiKey.clear();
    QVERIFY(settings.apply({next, false}, true));
    QVERIFY(settings.current().model.apiKey.isEmpty());
    QVERIFY(choose->isEnabled() && choose->text().contains("second-model"));
    QCOMPARE(input->toPlainText(), "draft");
    QVERIFY(output->toPlainText().isEmpty());
    QVERIFY(second.requests.isEmpty());
    second.replies = {answer};
    send->click();
    QTRY_VERIFY(output->toPlainText().endsWith("done"));
    QCOMPARE(second.requests.size(), 1);
    QVERIFY(!second.headers.first().contains("authorization"));
    const auto sent = second.requests.first()["input"].toArray();
    QCOMPARE(sent.size(), 1);
    QCOMPARE(sent.first().toObject()["content"].toString(), "draft");
    QVERIFY(!QFile::exists(dir.filePath("assistant.json")));
    input->setPlainText("already sent");
    send->click();
    QTRY_COMPARE(second.requests.size(), 2);
    QVERIFY(settings.clear());
    QVERIFY(!settings.configured() && output->toPlainText().isEmpty());
    QVERIFY(input->toPlainText().isEmpty());
    QVERIFY(!QFile::exists(dir.filePath("assistant.json")));
  }

  void chatPage() {
    Server server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    server.replies = {
        "data: "
        "{\"type\":\"response.output_text.delta\",\"delta\":\"do\"}\n\ndata: "
        "{\"type\":\"response.completed\",\"response\":" +
        answer + "}\n\n"};
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    AssistantSettings settings(QDir(directory.path()));
    TabManager tabs;
    tabs.createTab("首页", new QWidget);
    auto *page = new ChatPage(settings);
    tabs.createTab("助手", page);
    auto *settingsPage = new SettingsPage;
    QVERIFY(settingsPage->registerPage(
        {"assistant", "AI 助手", {}, 50, [](QWidget *parent) {
           auto *section =
               new SettingsSection(SettingsSection::SaveMode::Managed, parent);
           section->setObjectName("assistantSettingsSlot");
           return section;
         }}));
    tabs.createTab("设置", settingsPage);
    int settingsOpened = 0;
    page->setSettingsHandler([&] {
      ++settingsOpened;
      if (!settingsPage->selectPage("assistant"))
        return false;
      tabs.selectTab(settingsPage);
      return true;
    });
    MainWindow window(tabs);
    window.show();
    auto *bar = window.findChild<QTabBar *>("launcherTabs");
    QVERIFY(bar);
    bar->setCurrentIndex(1);
    QTRY_VERIFY(page->isVisible());
    auto *input = page->findChild<QPlainTextEdit *>();
    auto *messages = page->findChild<AssistantTranscript *>();
    auto *button = page->findChild<QPushButton *>("send");
    auto *model = page->findChild<QPushButton *>("chooseModel");
    QVERIFY(input && messages && button && model);
    QVERIFY(!button->isEnabled());
    model->click();
    QCOMPARE(settingsOpened, 1);
    QTRY_VERIFY(settingsPage->isVisible());
    QCOMPARE(settingsPage->currentPageKey(), "assistant");
    QVERIFY(settingsPage->findChild<SettingsSection *>("assistantSettingsSlot"));
    QTRY_COMPARE(settings.state(), AssistantSettings::State::Ready);
    QVERIFY(settings.apply({server.model()}, true));
    QVERIFY(settings.configured());
    QTRY_VERIFY(model->text().contains("test"));
    bar->setCurrentIndex(1);
    QTRY_VERIFY(page->isVisible());
    input->setPlainText("test");
    QTest::keyClick(input, Qt::Key_Return, Qt::ShiftModifier);
    QVERIFY(input->toPlainText().contains('\n'));
    QTest::keyClick(input, Qt::Key_Return);
    QTRY_VERIFY2(messages->toPlainText().endsWith("done"),
                 qPrintable(QString("text=%1 requests=%2").arg(
                     messages->toPlainText()).arg(server.requests.size())));
    QVERIFY(!messages->toPlainText().contains("dodone"));
    input->setPlainText("another");
    button->click();
    QTRY_COMPARE(server.requests.size(), 2);
    QCOMPARE(server.requests.last()["input"].toArray().size(), 3);
    button->click();
    QCOMPARE(input->toPlainText(), "another");
    QVERIFY(messages->toPlainText().contains("已停止"));
    QVERIFY(!server.requests.first().contains("tools"));
    QList<InstanceTarget> targets{{"/private/root-a/demo",
                                   "demo",
                                   "1.20.1",
                                   {{"name", "demo"}, {"minecraft", "1.20.1"}}},
                                  {"/private/root-b/demo",
                                   "demo",
                                   "1.21",
                                   {{"name", "demo"}, {"minecraft", "1.21"}}}};
    page->setInstanceSource([&] { return targets; });
    auto *picker = page->findChild<QComboBox *>("chatInstance");
    QVERIFY(picker);
    QCOMPARE(picker->count(), 3);
    QVERIFY(picker->itemText(1) != picker->itemText(2));
    picker->setCurrentIndex(2);
    QVERIFY(messages->toPlainText().isEmpty());
    QCOMPARE(input->toPlainText(), "another");
    input->setPlainText("查看实例信息");
    const QByteArray info =
        R"({"status":"completed","output":[{"type":"function_call","name":"instance_info","call_id":"q","arguments":"{}"}]})";
    server.replies = {
        "data: {\"type\":\"response.completed\",\"response\":" + info + "}\n\n",
        "data: {\"type\":\"response.completed\",\"response\":" + answer +
            "}\n\n"};
    button->click();
    QVERIFY(!picker->isEnabled());
    QTRY_VERIFY(messages->toPlainText().endsWith("done"));
    QCOMPARE(server.requests.size(), 4);
    auto request = server.requests.at(2);
    QSet<QString> names;
    for (const auto &tool : request["tools"].toArray())
      names.insert(tool.toObject()["name"].toString());
    const QSet<QString> expected{
        "ask_user",       "instance_info", "check_java",      "search_mods",
        "duplicate_mods", "log_summary",   "read_log_errors", "list_config",
        "read_config",    "search_files",  "edit_config",     "manage_file"};
    QCOMPARE(names, expected);
    QVERIFY(!request.contains("tool_choice"));
    QCOMPARE(request["input"].toArray().size(), 2);
    const auto rules = request["input"].toArray().first().toObject();
    QCOMPARE(rules["role"].toString(), "developer");
    QCOMPARE(rules["content"].toString(), instanceInstructions());
    QVERIFY(!messages->toPlainText().contains(instanceInstructions()));
    const auto payload = QJsonDocument(server.requests.last()).toJson();
    QVERIFY(payload.contains("1.21"));
    QVERIFY(!payload.contains("/private/"));
    QVERIFY(!payload.contains("1.20.1"));
    targets.swapItemsAt(0, 1);
    page->reloadInstances();
    QCOMPARE(picker->currentIndex(), 1);
    QCOMPARE(picker->currentData().toString(), "/private/root-b/demo");
    targets.removeFirst();
    page->reloadInstances();
    QCOMPARE(picker->currentIndex(), 0);
    QVERIFY(messages->toPlainText().isEmpty());
    QVERIFY(!page->findChild<QPushButton *>("instance_info"));
    auto *top = window.findChild<TopBar *>();
    QVERIFY(top);
    const auto controls =
        top->findChildren<QToolButton *>(Qt::FindDirectChildrenOnly);
    QCOMPARE(controls.size(), 5);
    const auto control = [top](const QString &name) {
      return top->findChild<QToolButton *>(name, Qt::FindDirectChildrenOnly);
    };
    auto *brand = control("launcherBrand");
    QVERIFY(brand && brand->isVisible());
    auto *theme = control("themeButton");
    auto *minimize = control("windowMinimizeButton");
    auto *maximize = control("windowMaximizeButton");
    auto *close = control("windowCloseButton");
    QVERIFY(theme && theme->isHidden());
    QVERIFY(minimize && minimize->isVisible());
    QVERIFY(maximize && maximize->isVisible());
    QVERIFY(close && close->isVisible());
    QTest::mousePress(top, Qt::LeftButton);
    QTest::mouseRelease(top, Qt::LeftButton);
    minimize->click();
    QVERIFY(window.isMinimized());
    window.showNormal();
    maximize->click();
    QVERIFY(window.isMaximized());
    maximize->click();
    QVERIFY(!window.isMaximized());
    close->click();
    QVERIFY(!window.isVisible());
  }

  void malformed() {
    Model model{Protocol::Responses, {}, "test"};
    QVERIFY(!model.decode({}));
    auto duplicate =
        QJsonDocument::fromJson(QByteArray(calls).replace("\"b\"", "\"a\""))
            .object();
    QVERIFY(!model.decode(duplicate));
    duplicate["status"] = "incomplete";
    QVERIFY(!model.decode(duplicate));
  }
};

QTEST_MAIN(AgentTest)
#include "AgentTest.moc"
