#include "Agent/Stream.hpp"
#include <QCoreApplication>
#include <QJsonDocument>

namespace zml::agent {
std::expected<QString, QString> Stream::feed(QByteArray bytes, bool eof) {
  pending += bytes;
  if (eof)
    pending += "\n\n";
  QString delta;
  qsizetype start = 0;
  while (true) {
    const auto end = pending.indexOf('\n', start);
    if (end < 0)
      break;
    auto line = QByteArrayView(pending).sliced(start, end - start);
    start = end + 1;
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
      if (data != "[DONE]") {
        const auto doc = QJsonDocument::fromJson(data);
        if (!doc.isObject() || !dispatch(doc.object(), delta))
          return std::unexpected(QCoreApplication::translate("Agent", "模型流返回错误或无效事件"));
      }
      data.clear();
    }
  }
  pending.remove(0, start);
  if (eof && (protocol != Protocol::Gemini ? completed.isEmpty()
                                           : reason.isEmpty()))
    return std::unexpected(QCoreApplication::translate("Agent", "模型流中断，未收到结束事件"));
  return delta;
}

bool Stream::dispatch(const QJsonObject &event, QString &delta) {
  if (event["error"].isObject())
    return false;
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

QJsonObject Stream::response() const {
  if (protocol != Protocol::Gemini)
    return completed;
  QJsonObject candidate{{"finishReason", reason},
                        {"content", QJsonObject{{"parts", parts}}}};
  return {{"candidates", QJsonArray{candidate}}};
}
} // namespace zml::agent
