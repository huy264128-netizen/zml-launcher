#include "ProviderTest.hpp"
#include "Agent/ModelFetcher.hpp"
#include "Agent/ProviderOptions.hpp"
#include "Agent/Stream.hpp"
#include "ProviderServer.hpp"
#include "ProviderTestHome.hpp"
#include <QtTest>
#include <atomic>

using namespace zml::agent;

namespace {
const ToolDefinition inspect{
    "inspect", "read",
    R"({"type":"object","properties":{"id":{"type":"integer"}}})"};
const QByteArray calls =
    R"({"choices":[{"index":0,"finish_reason":"tool_calls","message":{"role":"assistant","content":null,"tool_calls":[{"type":"function","id":"a","function":{"name":"inspect","arguments":"{\"id\":1}"}},{"type":"function","id":"b","function":{"name":"inspect","arguments":"{\"id\":2}"}}]}}]})";
const QByteArray answer =
    R"({"choices":[{"index":0,"finish_reason":"stop","message":{"role":"assistant","content":"完成"}}]})";
const QByteArray streamCalls =
    R"(data: {"choices":[{"index":0,"delta":{"role":"assistant","content":null},"finish_reason":null}]}

data: {"choices":[{"index":0,"delta":{"tool_calls":[{"index":1,"type":"function","id":"b","function":{"name":"inspect","arguments":"{\"id\":"}},{"index":0,"id":"a","type":"function","function":{"name":"ins","arguments":""}}]}}]}

data: {"choices":[{"index":0,"delta":{"tool_calls":[{"index":0,"function":{"name":"pect","arguments":"{\"id\":1"}},{"index":1,"function":{"arguments":"2}"}}]}}]}

data: {"choices":[{"index":0,"delta":{"tool_calls":[{"index":0,"function":{"arguments":"}"}}]}}]}

data: {"choices":[{"index":0,"delta":{},"finish_reason":"tool_calls"}]}

data: {"choices":[],"usage":{"total_tokens":84}}

data: [DONE]

)";
const QByteArray streamAnswer =
    R"(: keepalive

data: {"choices":[{"index":0,"delta":{"role":"assistant","reasoning_content":"not-visible"}}]}

data: {"choices":[{"index":0,"delta":{"content":"完"}}]}

data: {"choices":[{"index":0,"delta":{"content":"成"},"finish_reason":"stop"}]}

data: [DONE]

)";
History history() {
  History result;
  if (!result.append({Role::User, "check"}))
    qFatal("could not prepare history");
  return result;
}
} // namespace

void ProviderTest::protocolProfiles() {
  for (auto p : {Protocol::Responses, Protocol::Gemini, Protocol::ChatGpt,
                 Protocol::ChatCompletions}) {
    QVERIFY(parseProtocol(protocolId(p)) == p);
    Model model{p, Model::defaultBaseUrl(p), "mock-model"};
    QVERIFY(model.capabilities().requiresKey);
    QCOMPARE(model.capabilities().requiresStream, p == Protocol::ChatGpt);
    QVERIFY(model.capabilities().supportsNamedTool);
  }
  QVERIFY(!parseProtocol(u"other"));
  QCOMPARE(protocolId(Protocol::ChatCompletions), "chat-completions");
  const auto presets = Model::chatPresets();
  QCOMPARE(presets.size(), 2);
  QCOMPARE(presets.first().baseUrl, QUrl("https://api.openai.com/v1"));
  QCOMPARE(presets.last().title, "DeepSeek");
  Model model{Protocol::ChatCompletions, presets.last().baseUrl,
              presets.last().suggestedModel};
  QVERIFY(model.validate());
  QVERIFY(model.capabilities().requiresKey);
  QCOMPARE(model.endpoint(), QUrl("https://api.deepseek.com/chat/completions"));
  QCOMPARE(model.modelsEndpoint(), QUrl("https://api.deepseek.com/models"));
  auto req =
      history().buildContext({.tools = {inspect}, .requiredTool = "inspect"});
  QVERIFY(req);
  auto encoded = model.encode(*req);
  QVERIFY(encoded);
  QCOMPARE(encoded->value("thinking").toObject()["type"].toString(),
           "disabled");
  model.baseUrl = QUrl("http://127.0.0.1:5555/v1///");
  QVERIFY(!model.capabilities().requiresKey);
  QCOMPARE(model.endpoint(true).path(), "/v1/chat/completions");
  QCOMPARE(model.modelsEndpoint().path(), "/v1/models");
  QVERIFY(!model.encode(*req)->contains("thinking"));
  model.toolMode = ToolMode::Automatic;
  QVERIFY(!model.encode(*req));
  req->requiredTool.clear();
  QVERIFY(model.encode(*req));
  model.toolMode = ToolMode::Disabled;
  QVERIFY(!model.encode(*req));
  req->tools.clear();
  QVERIFY(model.encode(*req));
  model.toolMode = ToolMode(-1);
  QVERIFY(!model.validate());
  for (auto url :
       {"http://example.invalid", "http://localhost", "https://u@a.test",
        "https://a.test/v1/chat/completions/", "https://a.test/v1?k=v",
        "https://a.test/../v1", "https://a.test/#fragment"}) {
    model.baseUrl = QUrl(url, QUrl::StrictMode);
    QVERIFY2(!model.validateService(), url);
  }
}

void ProviderTest::reasoningEffort() {
  const auto request = history().buildContext();
  QVERIFY(request);
  for (auto protocol : {Protocol::Responses, Protocol::ChatGpt,
                        Protocol::ChatCompletions, Protocol::Gemini}) {
    Model model{protocol, Model::defaultBaseUrl(protocol), "mock-model"};
    auto automatic = model.encode(*request);
    QVERIFY(automatic);
    for (auto key :
         {"reasoning", "reasoning_effort", "generationConfig", "thinking"})
      QVERIFY(!automatic->contains(key));
    QVERIFY(!model.encode(*request, "invalid"));
    const auto encoded = model.encode(*request, "high");
    QVERIFY(encoded);
    if (protocol == Protocol::Gemini)
      QCOMPARE(encoded->value("generationConfig")
                   .toObject()["thinkingConfig"]
                   .toObject()["thinkingLevel"]
                   .toString(),
               "HIGH");
    else if (protocol == Protocol::ChatCompletions)
      QCOMPARE(encoded->value("reasoning_effort").toString(), "high");
    else
      QCOMPARE(encoded->value("reasoning").toObject()["effort"].toString(),
               "high");
  }
  Model gemini{Protocol::Gemini, Model::defaultBaseUrl(Protocol::Gemini),
               "models/gemini-2.5-flash"};
  QVERIFY(gemini.reasoningEfforts().isEmpty());
  QVERIFY(!gemini.encode(*request, "high"));
  QVERIFY(gemini.encode(*request));
  const auto preset = Model::chatPresets().last();
  Model deepSeek{Protocol::ChatCompletions, preset.baseUrl,
                 preset.suggestedModel};
  auto body = deepSeek.encode(*request, "max");
  QVERIFY(body);
  QCOMPARE(body->value("reasoning_effort").toString(), "max");
  QCOMPARE(body->value("thinking").toObject()["type"].toString(), "enabled");
  body = deepSeek.encode(*request, "none");
  QVERIFY(body && !body->contains("reasoning_effort"));
  QCOMPARE(body->value("thinking").toObject()["type"].toString(), "disabled");
  const auto tools = history().buildContext({.tools = {inspect}});
  QVERIFY(tools);
  body = deepSeek.encode(*tools, "high");
  QVERIFY(body && !body->contains("reasoning_effort"));
  QCOMPARE(body->value("thinking").toObject()["type"].toString(), "disabled");
}

void ProviderTest::budget() {
  ProviderOptions limits;
  QCOMPARE(limits.window, 65536);
  QCOMPARE(limits.reserve, 0);
  QCOMPARE(limits.maxToolRounds, 8);
  QVERIFY(limits.validate());
  limits = {128, 15, 2};
  auto opts = limits.options(true, 5);
  QCOMPARE(opts.timeoutMs, 5000);
  QVERIFY(opts.stream);
  QCOMPARE(opts.maxToolRounds, 2);
  History h;
  QVERIFY(h.append({Role::System, "protected"}));
  QVERIFY(h.append({Role::User, "old"}));
  QVERIFY(h.append({Role::Assistant, {}, {{"a", "inspect", "{}"}}}));
  QVERIFY(h.append({Role::Tool, QString(500, 'x'), {}, "a"}));
  QVERIFY(h.append({Role::User, "latest"}));
  opts.context.foreground = "instance";
  auto r = h.buildContext(opts.context);
  QVERIFY(r);
  QCOMPARE(r->omittedMessages, 3);
  QCOMPARE(r->messages.size(), 3);
  QCOMPARE(r->messages.at(0).text, "protected");
  QCOMPARE(r->messages.at(1).text, "instance");
  QCOMPARE(r->messages.at(2).text, "latest");
  QCOMPARE(h.messages().size(), 5);
  opts.context.tools = {{"inspect", "read", QString(500, 'x')}};
  QCOMPARE(h.buildContext(opts.context).error(), ContextError::TooLarge);
  for (auto bad :
       QList<ProviderOptions>{{0, 0, 1},
                              {-1, 0, 1},
                              {10, -1, 1},
                              {10, 10, 1},
                              {10, 0, -1},
                              {10, 0, ProviderOptions::maxRounds + 1}})
    QVERIFY(!bad.validate());
  limits = {10, 2, 1};
  ProviderServer server;
  Agent agent(server.model());
  QSignalSpy failed(&agent, &Agent::failed);
  QVERIFY(agent.start(h, limits.options(false, 1)));
  QTRY_COMPARE(failed.size(), 1);
  QVERIFY(server.requests.isEmpty());
}

void ProviderTest::trimmedLoop() {
  ProviderServer server;
  server.replies = {{answer}};
  Agent agent(server.model());
  auto h = history();
  QVERIFY(h.append(
      {Role::Assistant, {}, {{"a", "inspect", "{}"}, {"b", "inspect", "{}"}}}));
  QVERIFY(h.append({Role::Tool, "old-return", {}, "a"}));
  QVERIFY(h.append({Role::Tool, QString(1024, 'x'), {}, "b"}));
  QVERIFY(h.append({Role::User, "current"}));
  RunOptions opts = ProviderOptions{256, 64, 3}.options(false, 2);
  opts.context.foreground = "trusted";
  QSignalSpy done(&agent, &Agent::finished);
  QVERIFY(agent.start(h, opts));
  QTRY_COMPARE(done.size(), 1);
  const auto messages = server.requests.first()["messages"].toArray();
  QCOMPARE(messages.size(), 2);
  QCOMPARE(messages.first().toObject()["content"].toString(), "trusted");
  QCOMPARE(messages.last().toObject()["content"].toString(), "current");
  QVERIFY(!QJsonDocument(messages).toJson().contains("old-return"));
  QCOMPARE(agent.history().messages().size(), 6);
}

void ProviderTest::mixedToolAndText() {
  auto payload = calls;
  payload.replace(R"("content":null)", R"("content":"working")");
  Model model{Protocol::ChatCompletions};
  auto out = model.decode(QJsonDocument::fromJson(payload).object());
  QVERIFY(out);
  auto h = history();
  QVERIFY(h.append(*out));
  QVERIFY(h.append({Role::Tool, "first", {}, "b"}));
  QVERIFY(h.append({Role::Tool, "second", {}, "a"}));
  const auto request = h.buildContext();
  QVERIFY(request);
  const auto body = model.encode(*request);
  QVERIFY(body);
  const auto messages = body->value("messages").toArray();
  QCOMPARE(messages.at(1).toObject()["content"].toString(), "working");
  QCOMPARE(messages.at(1).toObject()["tool_calls"].toArray().size(), 2);
  QCOMPARE(messages.at(2).toObject()["tool_call_id"].toString(), "b");
  QCOMPARE(messages.at(3).toObject()["tool_call_id"].toString(), "a");
  auto fragment = streamCalls;
  fragment.replace(
      R"("index":0,"function":{"name":"pect")",
      R"("index":0,"type":null,"id":null,"function":{"name":"pect")");
  Stream stream(model.protocol);
  QVERIFY(stream.feed(fragment, true));
  auto merged = model.decode(stream.response());
  QVERIFY(merged);
  QCOMPARE(merged->calls.first().name, "inspect");
}

void ProviderTest::chatLoop_data() {
  QTest::addColumn<bool>("stream");
  QTest::newRow("json") << false;
  QTest::newRow("sse") << true;
}

void ProviderTest::chatLoop() {
  QFETCH(bool, stream);
  ProviderServer server;
  server.replies = {{stream ? streamCalls : calls},
                    {stream ? streamAnswer : answer}};
  Agent agent(server.model());
  QList<ToolCompletion> pending;
  QList<int> seen;
  QVERIFY(agent.addAsyncTool(inspect, [&](QObject *, const QJsonObject &args,
                                          auto, ToolCompletion done) {
    pending.append(std::move(done));
    seen.append(args["id"].toInt());
  }));
  QSignalSpy done(&agent, &Agent::finished), failed(&agent, &Agent::failed);
  QString deltas;
  connect(&agent, &Agent::textDelta, &agent,
          [&](const QString &s) { deltas += s; });
  auto options = ProviderOptions{}.options(stream, 3);
  options.reasoningEffort = "medium";
  options.context.foreground = "trusted rules";
  options.context.requiredTool = "inspect";
  QVERIFY(agent.start(history(), options));
  QTRY_VERIFY(pending.size() == 2 || !failed.isEmpty());
  QVERIFY(failed.isEmpty());
  QCOMPARE(seen, QList<int>({1, 2}));
  pending.last()({{"result", 2}});
  QCOMPARE(server.requests.size(), 1);
  pending.first()({{"result", 1}});
  QTRY_COMPARE(done.size(), 1);
  QCOMPARE(done.first().first().toString(), "完成");
  QCOMPARE(deltas, stream ? QStringLiteral("完成") : QString{});
  QVERIFY(failed.isEmpty());
  QCOMPARE(server.requests.size(), 2);
  for (const auto &header : server.headers) {
    QVERIFY(header.startsWith("post /v1/chat/completions "));
    QVERIFY(header.contains("authorization: bearer mock-key"));
    QCOMPARE(header.contains("accept: text/event-stream"), stream);
    QVERIFY(!header.contains("x-goog-api-key"));
    QVERIFY(!header.contains("chatgpt-account-id"));
  }
  const auto first = server.requests.first(), last = server.requests.last();
  for (const auto &body : server.requests) {
    QVERIFY(!QJsonDocument(body).toJson().contains("mock-key"));
    QCOMPARE(body["model"].toString(), "mock-model");
    QCOMPARE(body["stream"].toBool(), stream);
    QCOMPARE(body["reasoning_effort"].toString(), "medium");
    for (auto key : {"input", "instructions", "include", "store", "thinking"})
      QVERIFY(!body.contains(key));
    const auto tool = body["tools"].toArray().first().toObject();
    QCOMPARE(tool["type"].toString(), "function");
    const auto function = tool["function"].toObject();
    QCOMPARE(function["name"].toString(), "inspect");
    QCOMPARE(function["parameters"].toObject()["type"].toString(), "object");
  }
  QCOMPARE(
      first["tool_choice"].toObject()["function"].toObject()["name"].toString(),
      "inspect");
  QVERIFY(!last.contains("tool_choice"));
  const auto messages = last["messages"].toArray();
  QCOMPARE(messages.size(), 5);
  QCOMPARE(messages.first().toObject()["role"].toString(), "system");
  QCOMPARE(messages.at(1).toObject()["role"].toString(), "user");
  const auto assistant = messages.at(2).toObject();
  QCOMPARE(assistant["role"].toString(), "assistant");
  QVERIFY(assistant["content"].isNull());
  const auto functions = assistant["tool_calls"].toArray();
  QCOMPARE(functions.size(), 2);
  for (int i = 0; i < 2; ++i) {
    const auto fn = functions.at(i).toObject();
    const auto id = i ? "b" : "a";
    QCOMPARE(fn["id"].toString(), id);
    QCOMPARE(fn["function"].toObject()["arguments"].toString(),
             QString(R"({"id":%1})").arg(i + 1));
    const auto result = messages.at(3 + i).toObject();
    QCOMPARE(result["role"].toString(), "tool");
    QCOMPARE(result["tool_call_id"].toString(), id);
    QCOMPARE(result["content"].toString(),
             QString(R"({"result":%1})").arg(i + 1));
  }
  QCOMPARE(agent.history().messages().size(), 5);
  QVERIFY(agent.history().buildContext());
}

void ProviderTest::fragmented() {
  Model model{Protocol::ChatCompletions};
  for (const auto &payload : {streamAnswer, streamCalls}) {
    Stream stream(model.protocol);
    QString visible;
    auto wire = payload;
    wire.replace("\n", "\r\n");
    for (char c : std::as_const(wire)) {
      auto delta = stream.feed(QByteArray(1, c));
      QVERIFY(delta);
      visible += *delta;
      QVERIFY(stream.response().isEmpty());
    }
    QVERIFY(stream.feed({}, true));
    auto out = model.decode(stream.response());
    QVERIFY(out);
    QCOMPARE(visible, out->text);
    QVERIFY(!visible.contains("not-visible"));
    if (payload == streamCalls) {
      QCOMPARE(out->calls.size(), 2);
      QCOMPARE(out->calls.first().arguments, R"({"id":1})");
    } else
      QCOMPARE(out->text, "完成");
  }
  Stream text(model.protocol);
  QVERIFY(
      text.feed(streamAnswer.left(streamAnswer.indexOf("data: [DONE]")), true));
  QCOMPARE(model.decode(text.response())->text, "完成");
}

void ProviderTest::rejectedStream_data() {
  QTest::addColumn<QByteArray>("wire");
  const auto modified = [](QByteArray before, QByteArray after) {
    return QByteArray(streamCalls).replace(before, after);
  };
  QTest::newRow("missing-finish")
      << modified(R"("finish_reason":"tool_calls")", R"("finish_reason":null)");
  QTest::newRow("truncated")
      << streamCalls.left(streamCalls.indexOf("data: [DONE]"));
  QTest::newRow("negative") << modified(R"("index":1,)", R"("index":-1,)");
  QTest::newRow("overflow")
      << modified(R"("index":1,)", R"("index":100000000,)");
  QTest::newRow("sparse") << modified(R"("index":1,)", R"("index":2,)");
  QTest::newRow("clashing-index") << modified(R"("index":1,)", R"("index":0,)");
  QTest::newRow("clashing-id") << modified(R"("id":"b")", R"("id":"a")");
  QTest::newRow("unfinished-args")
      << modified(R"("arguments":"}")", R"("arguments":"")");
  QTest::newRow("changed-id")
      << modified(R"("function":{"name":"pect")",
                  R"("id":"new","function":{"name":"pect")");
  QTest::newRow("token-limit") << modified(R"("finish_reason":"tool_calls")",
                                           R"("finish_reason":"length")");
  QTest::newRow("filtered") << modified(R"("finish_reason":"tool_calls")",
                                        R"("finish_reason":"content_filter")");
  QTest::newRow("bad-json") << QByteArray("data: {}\n\ndata: broken\n\n");
  QTest::newRow("provider-error")
      << QByteArray("data: {\"error\":{\"message\":\"mock-secret\"}}\n\n");
  QTest::newRow("extra-event") << streamCalls + streamAnswer;
}

void ProviderTest::rejectedStream() {
  QFETCH(QByteArray, wire);
  ProviderServer server;
  server.replies = {{wire}};
  Agent agent(server.model());
  std::atomic_int invoked = 0;
  QVERIFY(agent.addTool(inspect, [&](auto, auto) {
    ++invoked;
    return QStringLiteral("should not run");
  }));
  QSignalSpy failed(&agent, &Agent::failed);
  QVERIFY(agent.start(history(), {.timeoutMs = 1000, .stream = true}));
  QTRY_COMPARE(failed.size(), 1);
  QVERIFY(!failed.first().first().toString().contains("mock-secret"));
  QCOMPARE(invoked.load(), 0);
  QCOMPARE(server.requests.size(), 1);
  QCOMPARE(agent.history().messages().size(), 1);
}

void ProviderTest::malformedResponseAndPairing() {
  Model model{Protocol::ChatCompletions};
  for (auto payload : QList<QByteArray>{
           {},
           R"({"error":{"message":"mock-secret"}})",
           QByteArray(calls).replace(R"("id":"b")", R"("id":"a")"),
           QByteArray(calls).replace(R"("role":"assistant")",
                                     R"("role":"tool")"),
           QByteArray(calls).replace(R"("type":"function")",
                                     R"("type":"unknown")"),
           QByteArray(calls).replace(R"("finish_reason":"tool_calls")",
                                     R"("finish_reason":"stop")"),
           QByteArray(calls).replace(R"("arguments":"{\"id\":1}")",
                                     R"("arguments":{})"),
           QByteArray(answer).replace(R"("stop")", R"("length")")}) {
    const auto decoded =
        model.decode(QJsonDocument::fromJson(payload).object());
    QVERIFY(!decoded);
    QVERIFY(!decoded.error().contains("mock-secret"));
  }
  Stream oversized(model.protocol);
  QVERIFY(!oversized.feed(QByteArray(8 * 1024 * 1024 + 1, 'x')));
  auto longArgs = calls;
  longArgs.replace(R"(\"id\":1)", QByteArray(32768, ' '));
  QVERIFY(!model.decode(QJsonDocument::fromJson(longArgs).object()));
  auto refusal = model.decode(
      QJsonDocument::fromJson(
          R"({"choices":[{"finish_reason":"stop","message":{"role":"assistant","content":null,"refusal":"no"}}]})")
          .object());
  QVERIFY(refusal);
  QCOMPARE(refusal->text, "no");
  Request request;
  const auto call = ToolCall{"t", "inspect", "{}"};
  request.messages = {{Role::Assistant, {}, {call}}};
  QVERIFY(!model.encode(request));
  request.messages.append({Role::Tool, "result", {}, "wrong"});
  QVERIFY(!model.encode(request));
  request.messages.last().resultFor = "t";
  QVERIFY(model.encode(request));
  request.messages.append(request.messages.last());
  QVERIFY(!model.encode(request));
  request.messages = {{Role::Assistant, {}, {call, call}}};
  QVERIFY(!model.encode(request));
}

void ProviderTest::approvalsAndLimit() {
  ProviderServer server;
  server.replies = {{calls}, {answer}, {calls}};
  Agent agent(server.model());
  std::atomic_int invoked = 0;
  QVERIFY(agent.addTool(
      inspect,
      [&](auto, auto) {
        ++invoked;
        return QStringLiteral("approved");
      },
      [](auto) { return true; }));
  RunOptions options;
  int asked = 0;
  options.authorize = [&](auto, const QJsonObject &args, ApprovalReply decide) {
    ++asked;
    decide(args["id"] == 1);
  };
  QSignalSpy finished(&agent, &Agent::finished), failed(&agent, &Agent::failed);
  QVERIFY(agent.start(history(), options));
  QTRY_COMPARE(finished.size(), 1);
  QCOMPARE(asked, 2);
  QCOMPARE(invoked.load(), 1);
  const auto paired = server.requests.last()["messages"].toArray();
  QCOMPARE(paired.at(2).toObject()["content"].toString(), "approved");
  QVERIFY(paired.last().toObject()["content"].toString().contains("declined"));
  options.maxToolRounds = 0;
  QVERIFY(agent.start(history(), options));
  QTRY_COMPARE(failed.size(), 1);
  QCOMPARE(asked, 2);
  QCOMPARE(invoked.load(), 1);
  QVERIFY(agent.history().buildContext());
  QCOMPARE(server.requests.size(), 3);
}

void ProviderTest::capabilityErrors() {
  ProviderServer server;
  server.replies = {{answer}, {answer}};
  auto model = server.model();
  for (auto mode : {ToolMode::Disabled, ToolMode::Automatic}) {
    model.toolMode = mode;
    Agent agent(model);
    QSignalSpy failed(&agent, &Agent::failed);
    QSignalSpy done(&agent, &Agent::finished);
    QVERIFY(agent.addTool(inspect, [](auto, auto) { return QString{}; }));
    RunOptions opts;
    if (mode == ToolMode::Automatic)
      opts.context.requiredTool = "inspect";
    QVERIFY(agent.start(history(), opts));
    QTRY_COMPARE(failed.size(), 1);
    QVERIFY(!failed.first().first().toString().isEmpty());
    QVERIFY(server.requests.isEmpty());
    if (mode == ToolMode::Automatic) {
      QVERIFY(agent.start(history()));
      QTRY_COMPARE(done.size(), 1);
      const auto request = server.requests.first();
      QVERIFY(!request.contains("tool_choice"));
      QCOMPARE(request["tools"].toArray().size(), 1);
    }
  }
  model.toolMode = ToolMode::Disabled;
  Agent chat(model);
  QSignalSpy done(&chat, &Agent::finished);
  QVERIFY(chat.start(history()));
  QTRY_COMPARE(done.size(), 1);
  QCOMPARE(server.requests.size(), 2);
  QVERIFY(!server.requests.last().contains("tools"));
}

void ProviderTest::catalogCancellation() {
  ProviderServer oldServer, newServer;
  oldServer.catalog = {R"({"data":[{"id":"old"}]})"};
  newServer.catalog = {R"({"data":[{"id":"new"}]})"};
  ModelFetcher fetch;
  QSignalSpy fetched(&fetch, &ModelFetcher::fetched);
  QSignalSpy failed(&fetch, &ModelFetcher::failed);
  QVERIFY(fetch.fetch(oldServer.model()));
  fetch.cancel();
  QVERIFY(!fetch.busy());
  QVERIFY(fetch.fetch(oldServer.model()));
  auto model = newServer.model();
  model.apiKey = "new-mock-key";
  QVERIFY(fetch.fetch(model));
  QTRY_COMPARE(fetched.size(), 1);
  QCOMPARE(fetched.first().first().toStringList(), QStringList{"new"});
  QVERIFY(failed.isEmpty());
  QCOMPARE(newServer.catalogHeaders.size(), 1);
  QVERIFY(newServer.catalogHeaders.first().contains(
      "authorization: bearer new-mock-key"));
  QVERIFY(!newServer.catalogHeaders.first().contains(
      "authorization: bearer mock-key"));
  QVERIFY(!fetch.busy());
}

void ProviderTest::catalog() {
  ProviderServer server, other;
  server.catalog = {
      R"({"data":[{"id":"z"},{"id":"a"},{"id":"a"},{"id":"bad model"},"b"]})"};
  ModelFetcher fetch;
  QSignalSpy fetched(&fetch, &ModelFetcher::fetched),
      failed(&fetch, &ModelFetcher::failed);
  QVERIFY(fetch.fetch(server.model()));
  QTRY_COMPARE(fetched.size(), 1);
  QCOMPARE(fetched.first().first().toStringList(),
           QStringList({"a", "b", "z"}));
  QCOMPARE(server.catalogHeaders.size(), 1);
  QVERIFY(server.catalogHeaders.first().startsWith("get /v1/models "));
  QVERIFY(
      server.catalogHeaders.first().contains("authorization: bearer mock-key"));
  QVERIFY(!server.catalogHeaders.first().contains("chatgpt-account-id"));
  server.catalog = {R"({"error":{"message":"mock-secret"}})"};
  QVERIFY(fetch.fetch(server.model()));
  QTRY_COMPARE(failed.size(), 1);
  QVERIFY(!failed.last().first().toString().contains("mock-secret"));
  server.catalog = {{}, 307, other.model().modelsEndpoint().toEncoded()};
  QVERIFY(fetch.fetch(server.model()));
  QTRY_COMPARE(failed.size(), 2);
  QVERIFY(other.catalogHeaders.isEmpty());
  QVERIFY(!fetch.busy());
  QCOMPARE(
      ModelFetcher::parseModels(
          Protocol::ChatGpt,
          R"({"models":[{"slug":"b","visibility":"list","supported_in_api":false},{"slug":"x","visibility":"hide"},{"slug":"a"}]})"),
      QStringList({"b", "a"}));
  QVERIFY(server.model(Protocol::ChatGpt)
              .modelsEndpoint()
              .query()
              .startsWith("client_version="));
  QCOMPARE(ModelFetcher::parseModels(
               Protocol::ChatGpt,
               R"({"data":[{"id":"fallback","supported_in_api":false}]})"),
           QStringList{"fallback"});
  QString token;
  QCOMPARE(
      ModelFetcher::parseModels(
          Protocol::Gemini,
          R"({"models":[{"name":"models/generate"},{"name":"models/embed","supportedGenerationMethods":["embedContent"]}],"nextPageToken":"page2"})",
          &token),
      QStringList({"generate"}));
  QCOMPARE(token, "page2");
}

void ProviderTest::catalogStates() {
  ProviderServer server;
  ModelFetcher fetch;
  QSignalSpy fetched(&fetch, &ModelFetcher::fetched),
      failed(&fetch, &ModelFetcher::failed);
  auto model = server.model(Protocol::ChatGpt);
  model.accountId = "mock-account";
  server.catalog = {
      R"({"models":[{"slug":"login-only","visibility":"list","supported_in_api":false},{"slug":"hidden","visibility":"hide","supported_in_api":true},{"slug":"legacy"}]})"};
  QVERIFY(fetch.fetch(model));
  QTRY_COMPARE(fetched.size(), 1);
  QVERIFY(server.catalogHeaders.first().startsWith(
      "get /v1/models?client_version=0.180.0 "));
  QVERIFY(server.catalogHeaders.first().contains(
      "chatgpt-account-id: mock-account"));
  QCOMPARE(fetched.takeFirst().first().toStringList(),
           QStringList({"login-only", "legacy"}));
  for (const auto &payload : QList<QByteArray>{
           R"({"models":[]})",
           R"({"models":[{"slug":"hidden","visibility":"hide"}]})"}) {
    server.catalog = {payload};
    QVERIFY(fetch.fetch(model));
    QTRY_COMPARE(fetched.size(), 1);
    QVERIFY(fetched.takeFirst().first().toStringList().isEmpty());
    QVERIFY(failed.isEmpty());
  }
  for (const auto &payload :
       QList<QByteArray>{R"({})", R"({"models":[{},42]})",
                         R"({"data":"wrong"})", "not-json"}) {
    server.catalog = {payload};
    QVERIFY(fetch.fetch(model));
    QTRY_COMPARE(failed.size(), 1);
    QVERIFY(!failed.takeFirst().first().toString().isEmpty());
    QVERIFY(fetched.isEmpty());
  }
}

void ProviderTest::httpErrors() {
  ProviderServer server, other;
  Agent agent(server.model());
  QSignalSpy failed(&agent, &Agent::failed);
  for (int status : {401, 403, 429, 307}) {
    server.replies = {{R"({"error":"mock-secret"})", status,
                       other.model().endpoint().toEncoded()}};
    QVERIFY(agent.start(history()));
    QTRY_COMPARE(failed.size(), 1);
    const auto error = failed.takeFirst().first().toString();
    QVERIFY(error.contains(QString::number(status)));
    QVERIFY(!error.contains("mock-secret") && !error.contains("mock-key"));
    QVERIFY(other.requests.isEmpty());
  }
  server.replies = {{R"({"error":"mock-secret"})", 400}};
  QVERIFY(agent.start(history(), {.reasoningEffort = "high"}));
  QTRY_COMPARE(failed.size(), 1);
  const auto message = failed.takeFirst().first().toString();
  QVERIFY(message.contains("400") && message.contains("思考强度"));
  QVERIFY(!message.contains("mock-secret"));
}

void ProviderTest::existingProtocols() {
  ProviderServer server;
  const QByteArray response =
      R"({"status":"completed","output":[{"type":"message","content":[{"type":"output_text","text":"ok"}]}]})";
  const QByteArray gemini =
      R"({"candidates":[{"finishReason":"STOP","content":{"parts":[{"text":"ok"}]}}]})";
  server.replies = {{response},
                    {gemini},
                    {"data: {\"type\":\"response.completed\",\"response\":" +
                     response + "}\n\n"}};
  for (auto protocol :
       {Protocol::Responses, Protocol::Gemini, Protocol::ChatGpt}) {
    auto model = server.model(protocol);
    if (protocol == Protocol::ChatGpt)
      model.accountId = "mock-id";
    Agent agent(model);
    QSignalSpy done(&agent, &Agent::finished);
    QVERIFY(agent.start(history(), {{.foreground = "instructions"}}));
    QTRY_COMPARE(done.size(), 1);
    QCOMPARE(done.first().first().toString(), "ok");
    const auto header = server.headers.last();
    const auto request = server.requests.last();
    QVERIFY(!request.contains("messages"));
    if (protocol == Protocol::Gemini) {
      QVERIFY(header.startsWith("post /v1/models/mock-model:generatecontent "));
      QVERIFY(header.contains("x-goog-api-key: mock-key"));
      QVERIFY(request.contains("systemInstruction"));
    } else {
      QVERIFY(header.startsWith("post /v1/responses "));
      QVERIFY(header.contains("authorization: bearer mock-key"));
      if (protocol == Protocol::ChatGpt) {
        QVERIFY(header.contains("chatgpt-account-id: mock-id"));
        QVERIFY(request["stream"].toBool());
        QCOMPARE(request["instructions"].toString(), "instructions");
      } else
        QVERIFY(!request.contains("stream"));
    }
  }
}

int main(int argc, char **argv) {
  return runProviderTests<QCoreApplication, ProviderTest>(argc, argv);
}
