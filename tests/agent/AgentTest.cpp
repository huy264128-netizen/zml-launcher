#include "Agent/Agent.hpp"
#include "Agent/Stream.hpp"
#include "Gui/AssistantSettingsDialog.hpp"
#include "Gui/ChatPage.hpp"
#include "Gui/MainWindow.hpp"
#include "Gui/TabManager.hpp"
#include <QTcpServer>
#include <QTcpSocket>
#include <QtTest>

using namespace zml::agent;

namespace {
const QByteArray calls = R"({"status":"completed","error":null,"output":[
{"type":"function_call","name":"inspect","call_id":"a","arguments":"{\"id\":1}"},
{"type":"function_call","name":"inspect","call_id":"b","arguments":"{\"id\":2}"}]})";
const QByteArray answer =
    R"({"status":"completed","error":null,"output":[{"type":"message","content":[{"type":"output_text","text":"done"}]}]})";
const ToolDefinition inspect{"inspect", "read", "{}"};

class Server : public QTcpServer {
public:
  QList<QByteArray> replies, headers;
  QList<QJsonObject> requests;

  Server() {
    connect(this, &QTcpServer::newConnection, this, [this] {
      auto *socket = nextPendingConnection();
      connect(socket, &QTcpSocket::readyRead, this,
              [this, socket, data = QByteArray{}]() mutable {
                data += socket->readAll();
                auto pos = data.indexOf("\r\n\r\n");
                if (pos < 0)
                  return;
                auto header = data.left(pos).toLower();
                int length = 0;
                for (auto line : header.split('\n'))
                  if (line.startsWith("content-length:"))
                    length = line.mid(15).trimmed().toInt();
                if (data.size() < pos + 4 + length)
                  return;
                headers.append(header);
                requests.append(
                    QJsonDocument::fromJson(data.mid(pos + 4)).object());
                if (replies.isEmpty())
                  return;
                auto body = replies.takeFirst();
                socket->write(
                    "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Type: "
                    "application/json\r\nContent-Length: " +
                    QByteArray::number(body.size()) + "\r\n\r\n" + body);
                socket->disconnectFromHost();
              });
    });
  }
  Model model(Protocol protocol = Protocol::Responses) {
    return {protocol, QUrl(QString("http://127.0.0.1:%1/v1").arg(serverPort())),
            "test", "dummy"};
  }
};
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
    for (auto url : {"", "ftp://localhost/v1", "http://localhost/v1",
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
    model.apiKey = "bad\r\nvalue";
    QVERIFY(!model.validate());
    model.apiKey = {};
    model.protocol = Protocol::Gemini;
    model.name = "models/bad/name";
    QVERIFY(!model.validate());
    model.name = "models/test-1.2";
    QVERIFY(model.validate());
    QCOMPARE(model.endpoint(true).path(), "/v1/models/test-1.2:streamGenerateContent");
    AssistantConfig config{model};
    config.timeoutSeconds = 0;
    QVERIFY(!config.validate());
    config.timeoutSeconds = AssistantConfig::maxTimeoutSeconds + 1;
    QVERIFY(!config.validate());
  }

  void settingsFailureAndRecovery() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto path = dir.filePath("assistant.json");
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("[broken");
    file.close();
    AssistantSettings settings(QDir(dir.path()));
    AssistantSettingsDialog dialog(settings);
    dialog.show();
    QCOMPARE(settings.state(), AssistantSettings::State::LoadError);
    auto *retry = dialog.findChild<QPushButton *>("retryAssistantSettings");
    auto *save = dialog.findChild<QPushButton *>("saveAssistantSettings");
    auto *model = dialog.findChild<QLineEdit *>("assistantModelId");
    auto *key = dialog.findChild<QLineEdit *>("assistantApiKey");
    auto *url = dialog.findChild<QLineEdit *>("assistantBaseUrl");
    auto *once = dialog.findChild<QPushButton *>("useAssistantOnce");
    QVERIFY(retry && save && model && key && url && once);
    model->setText("valid");
    key->setText("session-token");
    QVERIFY(once->isEnabled());
    QVERIFY(!save->isEnabled() && retry->isVisible());
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(file.readAll(), "[broken");
    file.close();
    QVERIFY(file.remove());
    retry->click();
    QCOMPARE(settings.state(), AssistantSettings::State::Ready);
    QVERIFY(key->text().isEmpty());
    QVERIFY(model->text().isEmpty());
    url->setText("http://127.0.0.1:7777/v1");
    model->setText("local");
    QVERIFY(save->isEnabled());
    QVERIFY(QDir().mkdir(path));
    save->click();
    QVERIFY(dialog.isVisible());
    QVERIFY(!settings.configured());
    QVERIFY(dialog.findChild<QLabel *>("assistantSettingsStatus")->text().contains("失败"));
    QCOMPARE(model->text(), "local");
    QVERIFY(QDir().rmdir(path));
    key->setText("session-token");
    once->click();
    QVERIFY(settings.configured() && settings.temporary());
    QCOMPARE(settings.current().model.apiKey, "session-token");
    QVERIFY(!file.exists());
  }

  void testConnection() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    Server server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    AssistantSettings settings(QDir(dir.path()));
    AssistantSettingsDialog dialog(settings);
    dialog.show();
    auto *protocol = dialog.findChild<QComboBox *>("assistantProtocol");
    auto *url = dialog.findChild<QLineEdit *>("assistantBaseUrl");
    auto *name = dialog.findChild<QLineEdit *>("assistantModelId");
    auto *key = dialog.findChild<QLineEdit *>("assistantApiKey");
    auto *check = dialog.findChild<QPushButton *>("testAssistantConnection");
    auto *save = dialog.findChild<QPushButton *>("saveAssistantSettings");
    auto *status = dialog.findChild<QLabel *>("assistantSettingsStatus");
    auto *stream = dialog.findChild<QCheckBox *>("assistantStream");
    QVERIFY(protocol && url && name && key && check && save && status && stream);
    QVERIFY(stream->isChecked());
    QVERIFY(!check->isEnabled());
    key->setText("old");
    url->setText("http://example.org/v1");
    QVERIFY(key->text().isEmpty());
    name->setText("model");
    QVERIFY(!save->isEnabled() && !check->isEnabled());
    url->setText(server.model().baseUrl.toString());
    key->setText("probe-key");
    server.replies = {"data: {\"type\":\"response.completed\",\"response\":" + answer + "}\n\n"};
    QVERIFY(server.requests.isEmpty());
    check->click();
    QVERIFY(!save->isEnabled() && !url->isEnabled());
    QTRY_VERIFY(status->text().contains("成功"));
    QCOMPARE(server.requests.size(), 1);
    QVERIFY(server.headers.first().contains("authorization: bearer probe-key"));
    const auto request = server.requests.first();
    QVERIFY(request["stream"].toBool());
    QCOMPARE(request["input"].toArray().size(), 1);
    QCOMPARE(request["input"].toArray().first().toObject()["content"].toString(), "请只回复 OK");
    QVERIFY(!request.contains("tools"));
    QVERIFY(!settings.configured());
    QVERIFY(!QFile::exists(dir.filePath("assistant.json")));

    protocol->setCurrentIndex(1);
    QCOMPARE(url->text(), Model::defaultBaseUrl(Protocol::Gemini).toString());
    QVERIFY(name->text().isEmpty() && key->text().isEmpty());
    QVERIFY(!status->text().contains("成功"));
    url->setText(server.model().baseUrl.toString());
    name->setText("wrong/id");
    QVERIFY(!check->isEnabled() && !save->isEnabled());
    name->setText("models/demo");
    stream->setChecked(false);
    server.replies = {R"({"candidates":[{"finishReason":"STOP","content":{"parts":[{"text":"ok"}]}}]})"};
    check->click();
    QTRY_VERIFY(status->text().contains("成功"));
    QCOMPARE(server.requests.size(), 2);
    QVERIFY(server.headers.last().contains("/v1/models/demo:generatecontent "));
    QVERIFY(!server.headers.last().contains("probe-key"));
    QVERIFY(!server.requests.last().contains("tools"));
    server.replies = {R"({"error":"probe-key"})"};
    check->click();
    QTRY_VERIFY(status->text().contains("失败"));
    QVERIFY(!status->text().contains("probe-key"));
    check->click();
    QTRY_COMPARE(server.requests.size(), 4);
    check->click();
    QVERIFY(save->isEnabled() && status->text().contains("停止"));
    check->click();
    QTRY_COMPARE(server.requests.size(), 5);
    dialog.reject();
    QVERIFY(!settings.configured());
    QVERIFY(!QFile::exists(dir.filePath("assistant.json")));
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
    auto *output = page.findChild<QTextEdit *>();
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

    // 已有凭据不能回填到输入控件。相同服务仅调整超时时保留密钥和历史。
    choose->click();
    QPointer<QDialog> dialog = page.findChild<QDialog *>("assistantSettingsDialog");
    QVERIFY(dialog && dialog->isVisible());
    auto *key = dialog->findChild<QLineEdit *>("assistantApiKey");
    QVERIFY(key->text().isEmpty() && key->placeholderText().contains("沿用"));
    dialog->findChild<QSpinBox *>("assistantTimeout")->setValue(2);
    dialog->findChild<QPushButton *>("useAssistantOnce")->click();
    QTRY_VERIFY(!dialog);
    QCOMPARE(settings.current().model.apiKey, "dummy");
    QVERIFY(output->toPlainText().contains("private"));

    input->setPlainText("pending");
    send->click();
    QTRY_COMPARE(first.requests.size(), 2);
    QVERIFY(!choose->isEnabled());
    QCOMPARE(first.requests.last()["input"].toArray().size(), 3);
    input->setPlainText("draft");
    AssistantSettingsDialog editor(settings);
    editor.show();
    editor.findChild<QLineEdit *>("assistantBaseUrl")->setText(second.model().baseUrl.toString());
    editor.findChild<QLineEdit *>("assistantModelId")->setText("second-model");
    editor.findChild<QPushButton *>("useAssistantOnce")->click();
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
    QVERIFY(settings.clear());
    QVERIFY(!settings.configured() && output->toPlainText().isEmpty());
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
    MainWindow window(tabs);
    window.show();
    auto *bar = window.findChild<QTabBar *>("launcherTabs");
    QVERIFY(bar);
    bar->setCurrentIndex(1);
    QTRY_VERIFY(page->isVisible());
    auto *input = page->findChild<QPlainTextEdit *>();
    auto *messages = page->findChild<QTextEdit *>();
    auto *button = page->findChild<QPushButton *>("send");
    auto *model = page->findChild<QPushButton *>("chooseModel");
    QVERIFY(input && messages && button && model);
    QVERIFY(!button->isEnabled());
    model->click();
    auto *dialog = page->findChild<QDialog *>("assistantSettingsDialog");
    QVERIFY(dialog && dialog->isVisible());
    dialog->findChild<QLineEdit *>("assistantBaseUrl")->setText(server.model().baseUrl.toString());
    dialog->findChild<QLineEdit *>("assistantModelId")->setText("test");
    QCOMPARE(dialog->findChild<QLineEdit *>("assistantApiKey")->echoMode(), QLineEdit::Password);
    dialog->findChild<QPushButton *>("saveAssistantSettings")->click();
    QVERIFY(settings.configured());
    QVERIFY(model->text().contains("test"));
    input->setPlainText("test");
    QTest::keyClick(input, Qt::Key_Return, Qt::ShiftModifier);
    QVERIFY(input->toPlainText().contains('\n'));
    QTest::keyClick(input, Qt::Key_Return);
    QTRY_VERIFY(messages->toPlainText().endsWith("done"));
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
    auto *quick = page->findChild<QPushButton *>("instance_info");
    QVERIFY(quick && quick->isVisible());
    QCOMPARE(input->toPlainText(), "another");
    QVERIFY(!quick->isEnabled());
    input->clear();
    QVERIFY(quick->isEnabled());
    quick->click();
    QVERIFY(!input->toPlainText().isEmpty());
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
    QCOMPARE(request["tools"].toArray().size(), 5);
    QCOMPARE(request["tool_choice"].toObject()["name"].toString(),
             "instance_info");
    QCOMPARE(request["input"].toArray().size(), 2);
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
    auto controls =
        top->findChildren<QToolButton *>(Qt::FindDirectChildrenOnly);
    QCOMPARE(controls.size(), 2);
    QTest::mousePress(top, Qt::LeftButton);
    QTest::mouseRelease(top, Qt::LeftButton);
    controls.first()->click();
    QVERIFY(window.isMinimized());
    window.showNormal();
    controls.last()->click();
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
