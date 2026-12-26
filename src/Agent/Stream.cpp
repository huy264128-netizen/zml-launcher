#include "Agent/Stream.hpp"
#include <QCoreApplication>
#include <QJsonDocument>

namespace zml::agent {
std::expected<QString, QString> Stream::feed(QByteArray bytes, bool eof) {
  if (protocol == Protocol::ChatCompletions) {
    // 限制没有换行的异常事件以及长时间累积的分片。
    chatBytes += bytes.size();
    if (chatBytes > 8 * 1024 * 1024)
      return std::unexpected(QCoreApplication::translate(
          "Agent", "Chat Completions 返回的数据过多，请缩小问题范围。"));
  }
  // 上次留下的残行已经扫描过。逐字节抵达时只检查新增部分。
  auto scan = pending.size();
  pending += bytes;
  if (eof)
    pending += "\n\n";
  QString delta;
  qsizetype start = 0;
  while (true) {
    const auto end = pending.indexOf('\n', scan);
    if (end < 0)
      break;
    auto line = QByteArrayView(pending).sliced(start, end - start);
    start = end + 1;
    scan = start;
    if (line.endsWith('\r'))
      line.chop(1);
    if (line.startsWith("data:")) {
      line.slice(5);
      if (line.startsWith(' '))
        line.slice(1);
      if (!data.isEmpty())
        data += '\n';
      data += line;
    } else if (line.isEmpty() && !data.isEmpty()) {
      if (data == "[DONE]" && protocol == Protocol::ChatCompletions) {
        if (reason.isEmpty() || chatDone)
          return std::unexpected(QCoreApplication::translate(
              "Agent", "Chat Completions 结束标记缺失或重复。"));
        chatDone = true;
      } else if (data != "[DONE]") {
        const auto doc = QJsonDocument::fromJson(data);
        if (!doc.isObject() || !dispatch(doc.object(), delta))
          return std::unexpected(QCoreApplication::translate("Agent", "模型流返回错误或无效事件"));
      }
      data.clear();
    }
  }
  pending.remove(0, start);
  if (eof && protocol == Protocol::ChatCompletions) {
    // 部分兼容服务在 finish_reason 后直接结束 HTTP。工具必须另有 [DONE]。
    if (reason.isEmpty() || (!chatCalls.isEmpty() && !chatDone))
      return std::unexpected(
          QCoreApplication::translate("Agent", "模型流中断，未收到结束事件"));
    QJsonObject message{{"role", "assistant"}, {"content", chatText}};
    if (!chatRefusal.isEmpty())
      message["refusal"] = chatRefusal;
    if (!chatCalls.isEmpty()) {
      QJsonArray calls;
      for (const auto &call : std::as_const(chatCalls))
        calls.append(QJsonObject{
            {"type", "function"},
            {"id", call.id},
            {"function",
             QJsonObject{{"name", call.name}, {"arguments", call.arguments}}}});
      message["tool_calls"] = calls;
    }
    completed = {{"choices", QJsonArray{QJsonObject{{"index", 0},
                                                    {"finish_reason", reason},
                                                    {"message", message}}}}};
  }
  if (eof && (protocol != Protocol::Gemini ? completed.isEmpty()
                                           : reason.isEmpty()))
    return std::unexpected(QCoreApplication::translate("Agent", "模型流中断，未收到结束事件"));
  return delta;
}

bool Stream::dispatch(const QJsonObject &event, QString &delta) {
  if (event.contains("error") && !event["error"].isNull())
    return false;
  if (protocol == Protocol::ChatCompletions)
    return dispatchChat(event, delta);
  if (protocol != Protocol::Gemini) {
    const auto type = event["type"].toString();
    if (type == "error" || type == "response.failed" ||
        type == "response.incomplete")
      return false;
    if (type == "response.output_text.delta" ||
        type == "response.refusal.delta")
      delta += event["delta"].toString();
    // 只用最终快照执行工具，绝不执行流中尚未补齐的参数。
    if (type == "response.completed")
      completed = event["response"].toObject();
    return true;
  }
  const auto candidate = event["candidates"].toArray().at(0).toObject();
  if (candidate.contains("finishReason"))
    reason = candidate["finishReason"].toString();
  const auto chunk = candidate["content"].toObject()["parts"].toArray();
  for (const auto &value : chunk) {
    auto part = value.toObject();
    if (!part["thought"].toBool())
      delta += part["text"].toString();
    parts.append(part);
  }
  return true;
}

bool Stream::dispatchChat(const QJsonObject &event, QString &delta) {
  // n 默认为 1。可接收末尾单独的 usage 块，不能把不同 choice 的内容拼起来。
  if (chatDone || !event["choices"].isArray())
    return false;
  const auto choices = event["choices"].toArray();
  if (choices.isEmpty())
    return event["usage"].isObject();
  const auto choice = choices.at(0).toObject();
  if (!reason.isEmpty() || choices.size() != 1 ||
      (choice.contains("index") && choice["index"].toInt(-1) != 0) ||
      !choice["delta"].isObject())
    return false;

  const auto part = choice["delta"].toObject();
  const auto optionalString = [](const QJsonValue &value) {
    return value.isUndefined() || value.isNull() || value.isString();
  };
  if ((part.contains("role") && !part["role"].isNull() &&
       part["role"] != "assistant") ||
      !optionalString(part["content"]) || !optionalString(part["refusal"]) ||
      !optionalString(choice["finish_reason"]) ||
      part["function_call"].isObject())
    return false;
  const auto text = part["content"].toString();
  const auto refusal = part["refusal"].toString();
  chatText += text;
  chatRefusal += refusal;
  delta += text + refusal;

  const auto fragments = part["tool_calls"];
  if (!fragments.isUndefined() && !fragments.isNull() && !fragments.isArray())
    return false;
  const auto calls = fragments.toArray();
  QSet<int> indices;
  for (const auto &value : calls) {
    const auto item = value.toObject();
    // 和 Agent 的单批限制一致。先验证再按索引分配，允许并行调用交错到达。
    const int index = item["index"].toInt(-1);
    if (index < 0 || index >= 16 || indices.contains(index) ||
        (item.contains("type") && !item["type"].isNull() &&
         item["type"] != "function") ||
        !optionalString(item["id"]) ||
        (item.contains("function") && !item["function"].isObject()))
      return false;
    indices.insert(index);
    if (chatCalls.size() <= index)
      chatCalls.resize(index + 1);
    auto &call = chatCalls[index];
    const auto id = item["id"].toString();
    if (!id.isEmpty()) {
      if (id.size() > 256 || (!call.id.isEmpty() && call.id != id))
        return false;
      call.id = id;
    }
    const auto function = item["function"].toObject();
    if (!optionalString(function["name"]) ||
        !optionalString(function["arguments"]))
      return false;
    call.name += function["name"].toString();
    call.arguments += function["arguments"].toString();
    if (call.name.size() > 64 || call.arguments.size() > 32768)
      return false;
  }
  reason = choice["finish_reason"].toString();
  return true;
}

QJsonObject Stream::response() const {
  if (protocol != Protocol::Gemini)
    return completed;
  QJsonObject candidate{{"finishReason", reason},
                        {"content", QJsonObject{{"parts", parts}}}};
  return {{"candidates", QJsonArray{candidate}}};
}
} // namespace zml::agent
