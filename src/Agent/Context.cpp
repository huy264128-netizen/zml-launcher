#include "Agent/Context.hpp"

#include <algorithm>
#include <utility>

namespace zml::agent {
namespace {
bool instruction(Role role) {
  return role == Role::System || role == Role::Developer;
}

// 沿用 LyraLab 的 UTF-8 字节估算和协议开销，实际用量由模型分词器决定。
quint64 textCost(const QString &text) { return (text.toUtf8().size() + 1) / 2; }

quint64 messageCost(const Message &message) {
  quint64 cost = 12 + textCost(message.text);

  for (const auto &call : message.calls)
    cost +=
        12 + textCost(call.id) + textCost(call.name) + textCost(call.arguments);
  if (message.role == Role::Tool)
    cost += 12 + textCost(message.resultFor);
  // 重放数据已包含文本和工具参数，避免重复计费。
  return std::max<quint64>(cost, 12 + (message.replay.size() + 1) / 2);
}
} // namespace

bool History::append(Message message) {
  if (message.role == Role::Tool) {
    if (!message.calls.isEmpty() || !pending.remove(message.resultFor))
      return false;
  } else {
    if (!pending.isEmpty() || !message.resultFor.isEmpty() ||
        (!message.calls.isEmpty() && message.role != Role::Assistant))
      return false;
    QSet<QString> calls;
    for (const auto &call : std::as_const(message.calls)) {
      if (call.id.isEmpty() || call.name.isEmpty() || calls.contains(call.id))
        return false;
      calls.insert(call.id);
    }
    pending = std::move(calls);
  }
  while (message.id.isNull() || ids.contains(message.id))
    message.id = QUuid::createUuid();
  ids.insert(message.id);
  stored.append(std::move(message));
  return true;
}

std::expected<Request, ContextError>
History::buildContext(const ContextOptions &options) const {
  if (!pending.isEmpty())
    return std::unexpected(ContextError::PendingTools);

  Request request;
  request.tools = options.tools;
  // 工具返回后的续轮恢复自动选择，避免重复强制调用。
  if (stored.isEmpty() || stored.last().role != Role::Tool) {
    request.requiredTool = options.requiredTool;
    if (!request.requiredTool.isEmpty() &&
        std::ranges::find(options.tools, request.requiredTool,
                          &ToolDefinition::name) == options.tools.end())
      return std::unexpected(ContextError::UnknownTool);
  }

  request.messages = stored;
  auto &messages = request.messages;
  if (!options.foreground.isEmpty()) {
    qsizetype pos = 0;
    while (pos < messages.size() && instruction(messages.at(pos).role))
      ++pos;
    messages.insert(pos, Message{Role::Developer, options.foreground});
  }

  request.estimated = 16 + textCost(request.requiredTool);
  for (const auto &tool : options.tools)
    request.estimated += 16 + textCost(tool.name) + textCost(tool.description) +
                         textCost(tool.parametersSchema);

  // append 保证工具调用和全部返回值之间没有新用户消息，可按用户轮整体删除。
  QList<qsizetype> turns;
  for (qsizetype i = 0; i < messages.size(); ++i) {
    const auto &message = messages.at(i);
    if (message.role == Role::User)
      turns.append(i);
    request.estimated += messageCost(message);
  }
  if (!options.window)
    return request;
  const auto reserve = options.reserve
                           ? options.reserve
                           : std::min<quint64>(4096, options.window / 4);
  if (reserve >= options.window)
    return std::unexpected(ContextError::TooLarge);
  const auto limit = options.window - reserve;
  qsizetype end = 0;
  for (qsizetype i = 1; i < turns.size() && request.estimated > limit; ++i) {
    for (auto j = turns.at(i - 1); j < turns.at(i); ++j) {
      if (!instruction(messages.at(j).role)) {
        request.estimated -= messageCost(messages.at(j));
        ++request.omittedMessages;
      }
    }
    end = turns.at(i);
  }
  if (request.estimated > limit)
    return std::unexpected(ContextError::TooLarge);
  if (end) {
    QList<Message> kept;
    for (qsizetype i = 0; i < end; ++i)
      if (i < turns.first() || instruction(messages.at(i).role))
        kept.append(messages.at(i));
    kept.append(messages.mid(end));
    messages.swap(kept);
  }
  return request;
}
} // namespace zml::agent
