#include "Agent/Model.hpp"
#include <QCoreApplication>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <algorithm>

namespace zml::agent {
namespace {
using Object = QJsonObject;
using Array = QJsonArray;

QString scope(const Model &model) {
  return QString::number(int(model.protocol)) + "|" +
         model.endpoint().toString(QUrl::FullyEncoded) + "|" + model.name;
}

QString roleName(Role role) {
  switch (role) {
  case Role::System:
    return "system";
  case Role::Developer:
    return "developer";
  case Role::User:
    return "user";
  case Role::Assistant:
    return "assistant";
  case Role::Tool:
    return "tool";
  }
  Q_UNREACHABLE();
}

void appendContent(Array &contents, const QString &role, Array parts) {
  // Gemini 的同批工具结果必须在同一条 user 消息中。
  if (!contents.isEmpty() && contents.last().toObject()["role"] == role) {
    auto previous =
        contents.takeAt(contents.size() - 1).toObject()["parts"].toArray();
    for (const auto &part : std::as_const(parts))
      previous.append(part);
    parts = previous;
  }
  contents.append(Object{{"role", role}, {"parts", parts}});
}

bool deepSeek(const Model &model) {
  return model.protocol == Protocol::ChatCompletions &&
         model.baseUrl.host() == "api.deepseek.com";
}

bool validFunctionName(const QString &name) {
  static const QRegularExpression valid(R"(\A[a-zA-Z0-9_-]{1,64}\z)");
  return valid.match(name).hasMatch();
}

std::expected<Message, QString> decodeChat(const Object &response) {
  const auto choices = response["choices"].toArray();
  const auto choice = choices.at(0).toObject();
  const auto message = choice["message"].toObject();
  const auto reason = choice["finish_reason"].toString();
  if ((!response["error"].isUndefined() && !response["error"].isNull()) ||
      choices.size() != 1 ||
      (choice.contains("index") && choice["index"].toInt(-1) != 0))
    return std::unexpected(QCoreApplication::translate(
        "Agent", "Chat Completions 未返回有效的单条回复，请检查模型和连接方式。"));
  if (reason == "length")
    return std::unexpected(QCoreApplication::translate(
        "Agent",
        "回复达到长度上限，本轮未执行工具。请缩小问题范围或为回复预留更多空间。"));
  if (reason == "content_filter")
    return std::unexpected(QCoreApplication::translate(
        "Agent", "模型服务过滤了本次回复，未执行本轮工具。"));
  if (reason != "stop" && reason != "tool_calls")
    return std::unexpected(QCoreApplication::translate(
        "Agent", "Chat Completions 回复未正常结束，未执行本轮工具。"));
  const auto content = message["content"], refusal = message["refusal"];
  const auto calls = message["tool_calls"];
  const bool hasCalls = !calls.toArray().isEmpty();
  if (message["role"] != "assistant" ||
      (!content.isUndefined() && !content.isNull() && !content.isString()) ||
      (!refusal.isUndefined() && !refusal.isNull() && !refusal.isString()) ||
      (!calls.isUndefined() && !calls.isNull() && !calls.isArray()) ||
      message["function_call"].isObject() ||
      (reason == "tool_calls") != hasCalls ||
      (!refusal.toString().isEmpty() && hasCalls))
    return std::unexpected(QCoreApplication::translate(
        "Agent", "Chat Completions 回复格式或工具结束标记无效。"));

  if (calls.toArray().size() > 16)
    return std::unexpected(QCoreApplication::translate(
        "Agent", "单轮工具请求过多，请缩小问题范围。"));
  Message out{Role::Assistant};
  out.text = content.toString() + refusal.toString();
  QSet<QString> ids;
  for (const auto &value : calls.toArray()) {
    const auto item = value.toObject();
    const auto function = item["function"].toObject();
    ToolCall call{item["id"].toString(), function["name"].toString(),
                  function["arguments"].toString()};
    if (item["type"] != "function" || call.id.isEmpty() ||
        call.id.size() > 256 ||
        std::ranges::any_of(
            call.id, [](QChar c) { return c.isSpace() || !c.isPrint(); }) ||
        ids.contains(call.id) || !validFunctionName(call.name))
      return std::unexpected(
          QCoreApplication::translate("Agent", "工具调用无效或 ID 重复"));
    if (call.arguments.size() > 32768 ||
        !QJsonDocument::fromJson(call.arguments.toUtf8()).isObject())
      return std::unexpected(QCoreApplication::translate(
          "Agent", "工具参数必须是完整的 JSON 对象，且不超过 32768 个字符。"));
    ids.insert(call.id);
    out.calls.append(std::move(call));
  }
  if (out.text.isEmpty() && out.calls.isEmpty())
    return std::unexpected(
        QCoreApplication::translate("Agent", "模型未返回文本或工具调用"));
  return out;
}
} // namespace

QString protocolId(Protocol protocol) {
  switch (protocol) {
  case Protocol::Responses:
    return QStringLiteral("responses");
  case Protocol::Gemini:
    return QStringLiteral("gemini");
  case Protocol::ChatGpt:
    return QStringLiteral("chatgpt");
  case Protocol::ChatCompletions:
    return QStringLiteral("chat-completions");
  }
  return {};
}

std::optional<Protocol> parseProtocol(QStringView id) {
  for (const auto protocol : {Protocol::Responses, Protocol::Gemini,
                              Protocol::ChatGpt, Protocol::ChatCompletions})
    if (id == protocolId(protocol))
      return protocol;
  return {};
}

QList<ServicePreset> Model::chatPresets() {
  return {{"OpenAI", defaultBaseUrl(Protocol::ChatCompletions), {}},
          {"DeepSeek", QUrl("https://api.deepseek.com"), "deepseek-flash"}};
}

ModelCapabilities Model::capabilities() const {
  return {.requiresKey = protocol == Protocol::ChatGpt || deepSeek(*this) ||
                         baseUrl.host() == defaultBaseUrl(protocol).host(),
          .requiresStream = protocol == Protocol::ChatGpt,
          .supportsTools = toolMode != ToolMode::Disabled,
          .supportsNamedTool = toolMode == ToolMode::Named};
}

QStringList Model::reasoningEfforts(bool withTools) const {
  if (deepSeek(*this))
    return withTools ? QStringList{"none"}
                     : QStringList{"none", "low", "high", "max"};
  if (protocol == Protocol::Gemini) {
    const auto id = name.startsWith("models/") ? name.mid(7) : name;
    // 早期 Gemini 使用 token 预算，不能传 thinkingLevel。
    if (id.startsWith("gemini-1") || id.startsWith("gemini-2"))
      return {};
    if (id.startsWith("gemini-3-pro"))
      return {"low", "high"};
    if (id.startsWith("gemini-3-flash") || id.startsWith("gemini-3.1-flash") ||
        id.startsWith("gemini-3.5-flash") || id.startsWith("gemini-3.6-flash"))
      return {"minimal", "low", "medium", "high"};
    return {"low", "medium", "high"};
  }
  if (protocol == Protocol::ChatGpt)
    return {"low", "medium", "high", "xhigh"};
  return {"none", "minimal", "low", "medium", "high", "xhigh", "max"};
}

std::expected<void, QString>
Model::validateReasoningEffort(const QString &effort) const {
  if (!effort.isEmpty() && !reasoningEfforts().contains(effort))
    return std::unexpected(QCoreApplication::translate(
        "Agent", "此连接方式不支持所选思考强度，请改用默认值。"));
  return {};
}

QUrl Model::defaultBaseUrl(Protocol protocol) {
  switch (protocol) {
  case Protocol::Gemini:
    return QUrl("https://generativelanguage.googleapis.com/v1beta");
  case Protocol::ChatGpt:
    return QUrl("https://chatgpt.com/backend-api/codex");
  case Protocol::Responses:
  case Protocol::ChatCompletions:
    return QUrl("https://api.openai.com/v1");
  }
  return QUrl("https://api.openai.com/v1");
}

QUrl Model::normalizedBaseUrl() const {
  if (!baseUrl.isValid())
    return baseUrl;
  auto root = baseUrl.adjusted(QUrl::StripTrailingSlash);
  // Qt 会保留站点根目录的 /，追加接口路径前统一移除。
  if (root.path(QUrl::FullyEncoded) == "/")
    root.setPath({});
  return root;
}

std::expected<void, QString> Model::validateService() const {
  if (protocolId(protocol).isEmpty())
    return std::unexpected(QCoreApplication::translate("Agent", "请在「AI 助手」设置中选择支持的连接方式。"));
  static const QRegularExpression invalidPath(
      R"((^|/)\.{1,2}(/|$)|[\x00-\x1f\x7f])");
  const auto path = normalizedBaseUrl().path();
  if (!baseUrl.isValid() || baseUrl.host().isEmpty() || baseUrl.port() == 0 ||
      baseUrl.authority().contains('@') || baseUrl.hasQuery() ||
      baseUrl.hasFragment() || path.contains('\\') ||
      path.contains(invalidPath))
    return std::unexpected(QCoreApplication::translate("Agent",
        "请填写完整的 API 根地址，不含账号、密码、查询参数或片段。"));
  if (baseUrl.scheme() != "https" &&
      !(baseUrl.scheme() == "http" &&
        QHostAddress(baseUrl.host()).isLoopback()))
    return std::unexpected(QCoreApplication::translate("Agent",
        "请使用 HTTPS。仅 127.0.0.1、[::1] 等数字回环地址允许 HTTP。"));
  if (path.endsWith("/responses") || path.endsWith("/chat/completions") ||
      path.endsWith(":generateContent") ||
      path.endsWith(":streamGenerateContent") ||
      (protocol == Protocol::Gemini && path.endsWith("/models")))
    return std::unexpected(QCoreApplication::translate("Agent",
        "请只填写带版本的 API 根地址，启动器会自动补全请求路径。"));
  if (std::ranges::any_of(apiKey,
                          [](unsigned char c) { return c < 0x21 || c > 0x7e; }))
    return std::unexpected(
        QCoreApplication::translate("Agent", "密钥含有空白或无效字符，请只粘贴密钥本身。"));
  if (protocol == Protocol::ChatGpt &&
      std::ranges::any_of(refreshToken,
                          [](unsigned char c) { return c < 0x21 || c > 0x7e; }))
    return std::unexpected(QCoreApplication::translate("Agent", "登录凭据无效，请重新登录 ChatGPT。"));
  return {};
}

std::expected<void, QString> Model::validate() const {
  if (auto service = validateService(); !service)
    return service;
  if (toolMode != ToolMode::Named && toolMode != ToolMode::Automatic &&
      toolMode != ToolMode::Disabled)
    return std::unexpected(
        QCoreApplication::translate("Agent", "所选模型的工具调用方式无效，请检查 AI 助手设置。"));
  if (name.isEmpty())
    return std::unexpected(QCoreApplication::translate("Agent", "请填写模型 ID。"));
  if (std::ranges::any_of(name,
                          [](QChar c) { return c.isSpace() || !c.isPrint(); }))
    return std::unexpected(QCoreApplication::translate("Agent", "模型 ID 不能包含空格或控制字符。"));
  if (!endpoint().isValid())
    return std::unexpected(QCoreApplication::translate("Agent",
        "Gemini 模型 ID 只能包含字母、数字、点、下划线和短横线，可带 models/ "
        "前缀。"));
  return {};
}

QUrl Model::endpoint(bool stream) const {
  auto url = normalizedBaseUrl();
  QString id = name;
  if (id.startsWith("models/"))
    id.remove(0, 7);
  static const QRegularExpression geminiId(
      R"(\A[a-zA-Z0-9_-][a-zA-Z0-9._-]*\z)");
  if (protocol == Protocol::Gemini && !geminiId.match(id).hasMatch())
    return {};
  QString suffix = QStringLiteral("/responses");
  if (protocol == Protocol::Gemini)
    suffix = "/models/" + id +
             (stream ? ":streamGenerateContent" : ":generateContent");
  else if (protocol == Protocol::ChatCompletions)
    suffix = QStringLiteral("/chat/completions");
  url.setPath(url.path(QUrl::FullyEncoded) + suffix, QUrl::StrictMode);
  return url;
}

QUrl Model::modelsEndpoint() const {
  if (!validateService())
    return {};
  auto url = normalizedBaseUrl();
  url.setPath(url.path(QUrl::FullyEncoded) + QStringLiteral("/models"),
              QUrl::StrictMode);
  if (protocol == Protocol::Gemini)
    url.setQuery(QStringLiteral("pageSize=200"));
  else if (protocol == Protocol::ChatGpt)
    // Codex 按客户端版本下发模型目录。更新协议兼容版本时同步核对可见模型。
    url.setQuery(QStringLiteral("client_version=0.180.0"));
  return url;
}

std::expected<Object, QString>
Model::encode(const Request &request, const QString &reasoningEffort) const {
  if (auto valid = validateReasoningEffort(reasoningEffort); !valid)
    return std::unexpected(valid.error());
  const bool gemini = protocol == Protocol::Gemini;
  const bool chatgpt = protocol == Protocol::ChatGpt;
  const bool chat = protocol == Protocol::ChatCompletions;
  const auto caps = capabilities();
  if (!request.tools.isEmpty() && !caps.supportsTools)
    return std::unexpected(QCoreApplication::translate(
        "Agent", "此模型已设为仅文本。请选择「普通聊天」或改用支持工具的模型。"));
  if (!request.requiredTool.isEmpty() && !caps.supportsNamedTool)
    return std::unexpected(QCoreApplication::translate(
        "Agent", "此模型不能指定工具，请直接输入问题或更换模型。"));
  if (!request.requiredTool.isEmpty() &&
      std::ranges::find(request.tools, request.requiredTool,
                        &ToolDefinition::name) == request.tools.end())
    return std::unexpected(
        QCoreApplication::translate("Agent", "指定的工具未注册"));
  Object body;
  Array declarations, input, instructions;
  QStringList chatgptInstructions;
  QHash<QString, ToolCall> pending;
  for (const auto &tool : request.tools) {
    auto schema = QJsonDocument::fromJson(tool.parametersSchema.toUtf8());
    if (!schema.isObject())
      return std::unexpected(QCoreApplication::translate("Agent", "工具参数定义必须是 JSON 对象"));
    Object def{{"name", tool.name}, {"description", tool.description}};
    def[gemini ? "parametersJsonSchema" : "parameters"] = schema.object();
    if (chat) {
      if (!validFunctionName(tool.name))
        return std::unexpected(QCoreApplication::translate(
            "Agent", "工具名称不符合 Chat Completions 的要求。"));
      def = Object{{"type", "function"}, {"function", def}};
    } else if (!gemini) {
      def["type"] = "function";
      def["strict"] = false;
    }
    declarations.append(def);
  }
  if (!declarations.isEmpty())
    body["tools"] = gemini
                        ? Array{Object{{"functionDeclarations", declarations}}}
                        : declarations;
  if (!request.requiredTool.isEmpty()) {
    if (gemini)
      body["toolConfig"] = Object{
          {"functionCallingConfig",
           Object{{"mode", "ANY"},
                  {"allowedFunctionNames", Array{request.requiredTool}}}}};
    else if (chat)
      body["tool_choice"] =
          Object{{"type", "function"},
                 {"function", Object{{"name", request.requiredTool}}}};
    else
      body["tool_choice"] =
          Object{{"type", "function"}, {"name", request.requiredTool}};
  }

  for (const auto &m : request.messages) {
    if ((m.role != Role::Assistant && !m.calls.isEmpty()) ||
        (m.role != Role::Tool && !m.resultFor.isEmpty()))
      return std::unexpected(
          QCoreApplication::translate("Agent", "模型消息无效"));
    if (m.role == Role::Tool) {
      if (!pending.contains(m.resultFor))
        return std::unexpected(QCoreApplication::translate("Agent", "工具结果没有对应调用"));
      const auto call = pending.take(m.resultFor);
      if (gemini) {
        Object result{{"name", call.name},
                      {"response", Object{{"output", m.text}}}};
        if (!call.localId)
          result["id"] = call.id;
        appendContent(input, "user",
                      Array{Object{{"functionResponse", result}}});
      } else if (chat) {
        input.append(Object{
            {"role", "tool"}, {"tool_call_id", call.id}, {"content", m.text}});
      } else {
        input.append(Object{{"type", "function_call_output"},
                            {"call_id", call.id},
                            {"output", m.text}});
      }
      continue;
    }
    if (!pending.isEmpty())
      return std::unexpected(QCoreApplication::translate("Agent", "工具调用尚未完成"));
    for (const auto &call : m.calls) {
      if (call.id.isEmpty() || call.name.isEmpty() || pending.contains(call.id))
        return std::unexpected(
            QCoreApplication::translate("Agent", "工具调用无效或 ID 重复"));
      pending.insert(call.id, call);
    }
    if (chat) {
      // 兼容只接受 system/user/assistant/tool 的服务。调用和文本共用一条消息。
      Object item{{"role", m.role == Role::Developer ? QStringLiteral("system")
                                                     : roleName(m.role)},
                  {"content", m.text}};
      if (!m.calls.isEmpty()) {
        Array calls;
        for (const auto &call : m.calls)
          calls.append(
              Object{{"id", call.id},
                     {"type", "function"},
                     {"function", Object{{"name", call.name},
                                         {"arguments", call.arguments}}}});
        item["tool_calls"] = calls;
        if (m.text.isEmpty())
          item["content"] = QJsonValue::Null;
      }
      input.append(item);
      continue;
    }
    if (m.role == Role::Assistant && !m.replay.isEmpty() &&
        m.replayScope == scope(*this)) {
      const auto items = QJsonDocument::fromJson(m.replay).array();
      if (gemini)
        appendContent(input, "model", items);
      else
        for (const auto &item : items)
          input.append(item);
      continue;
    }
    if (!gemini) {
      if (chatgpt && (m.role == Role::System || m.role == Role::Developer)) {
        if (!m.text.isEmpty())
          chatgptInstructions.append(m.text);
        continue;
      }
      if (!m.text.isEmpty() || m.calls.isEmpty())
        input.append(Object{{"role", roleName(m.role)}, {"content", m.text}});
      for (const auto &call : m.calls)
        input.append(Object{{"type", "function_call"},
                            {"name", call.name},
                            {"call_id", call.id},
                            {"arguments", call.arguments}});
      continue;
    }
    if (m.role == Role::System || m.role == Role::Developer) {
      instructions.append(Object{{"text", m.text}});
      continue;
    }
    Array parts;
    if (!m.text.isEmpty())
      parts.append(Object{{"text", m.text}});
    for (const auto &call : m.calls) {
      auto args = QJsonDocument::fromJson(call.arguments.toUtf8());
      if (!args.isObject())
        return std::unexpected(QCoreApplication::translate("Agent", "工具参数格式错误"));
      Object fc{{"name", call.name}, {"args", args.object()}};
      if (!call.localId)
        fc["id"] = call.id;
      parts.append(Object{{"functionCall", fc}});
    }
    appendContent(input, m.role == Role::Assistant ? "model" : "user", parts);
  }
  if (!pending.isEmpty())
    return std::unexpected(QCoreApplication::translate("Agent", "工具调用尚未完成"));
  if (gemini) {
    body["contents"] = input;
    if (!reasoningEffort.isEmpty())
      body["generationConfig"] =
          Object{{"thinkingConfig",
                  Object{{"thinkingLevel", reasoningEffort.toUpper()}}}};
    if (!instructions.isEmpty())
      body["systemInstruction"] = Object{{"parts", instructions}};
  } else if (chat) {
    body["model"] = name;
    body["messages"] = input;
    body["stream"] = false; // Agent 在请求 SSE 时覆写。
    // DeepSeek 思考模式不支持指定工具，且要求重放推理。工具会话不发送推理。
    if (deepSeek(*this) &&
        (!request.tools.isEmpty() || reasoningEffort == "none")) {
      body["thinking"] = Object{{"type", "disabled"}};
    } else if (!reasoningEffort.isEmpty()) {
      if (deepSeek(*this))
        body["thinking"] = Object{{"type", "enabled"}};
      body["reasoning_effort"] = reasoningEffort;
    }
  } else {
    body["model"] = name;
    body["input"] = input;
    body["store"] = false;
    body["include"] = Array{"reasoning.encrypted_content"};
    if (!reasoningEffort.isEmpty())
      body["reasoning"] = Object{{"effort", reasoningEffort}};
    if (chatgpt) {
      body["instructions"] =
          chatgptInstructions.isEmpty()
              ? QStringLiteral("You are a helpful assistant.")
              : chatgptInstructions.join(QStringLiteral("\n\n"));
    }
  }
  return body;
}

std::expected<Message, QString> Model::decode(const Object &response) const {
  if (protocol == Protocol::ChatCompletions)
    return decodeChat(response);
  Message out{Role::Assistant};
  const bool gemini = protocol == Protocol::Gemini;
  const auto candidate = response["candidates"].toArray().at(0).toObject();
  if ((response.contains("error") && !response["error"].isNull()) ||
      (gemini ? candidate["finishReason"] != "STOP"
              : response["status"] != "completed"))
    return std::unexpected(QCoreApplication::translate("Agent", "模型响应失败或未完成"));
  const auto items = gemini ? candidate["content"].toObject()["parts"].toArray()
                            : response["output"].toArray();
  QSet<QString> ids;
  bool replay = false;
  for (const auto &item : items) {
    auto part = item.toObject();
    const auto type = part["type"].toString();
    replay |= gemini ? part.contains("thoughtSignature") : type == "reasoning";
    if (gemini ? part.contains("functionCall") : type == "function_call") {
      auto fc = gemini ? part["functionCall"].toObject() : part;
      ToolCall call;
      call.name = fc["name"].toString();
      call.id = fc[gemini ? "id" : "call_id"].toString();
      if (gemini && call.id.isEmpty()) {
        call.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        call.localId = true;
      }
      if (gemini && fc.contains("args") && !fc["args"].isObject())
        return std::unexpected(QCoreApplication::translate("Agent", "模型返回的工具参数无效"));
      call.arguments =
          gemini ? QString::fromUtf8(QJsonDocument(fc["args"].toObject())
                                         .toJson(QJsonDocument::Compact))
                 : fc["arguments"].toString();
      if (call.id.isEmpty() || call.name.isEmpty() || ids.contains(call.id))
        return std::unexpected(QCoreApplication::translate("Agent", "工具调用无效或 ID 重复"));
      ids.insert(call.id);
      out.calls.append(call);
    } else if (gemini && !part["thought"].toBool()) {
      out.text += part["text"].toString();
    } else if (!gemini && type == "message") {
      const auto content = part["content"].toArray();
      for (const auto &value : content) {
        auto block = value.toObject();
        out.text +=
            block[block["type"] == "refusal" ? "refusal" : "text"].toString();
      }
    }
  }
  if (out.text.isEmpty() && out.calls.isEmpty())
    return std::unexpected(QCoreApplication::translate("Agent", "模型未返回文本或工具调用"));
  if (replay) {
    out.replayScope = scope(*this);
    out.replay = QJsonDocument(items).toJson(QJsonDocument::Compact);
  }
  return out;
}
} // namespace zml::agent
