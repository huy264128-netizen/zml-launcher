#pragma once

#include <QByteArray>
#include <QList>
#include <QSet>
#include <QString>
#include <QUuid>
#include <expected>

namespace zml::agent {

enum class Role { System, Developer, User, Assistant, Tool };

struct ToolCall {
  QString id;
  QString name;
  QString arguments;
  bool localId = false; // Gemini 未返回 ID 时只在本地配对。
};

struct Message {
  Role role = Role::User;
  QString text;
  QList<ToolCall> calls;
  QString resultFor;
  QUuid id = QUuid::createUuid();
  // 仅供原模型续轮重放签名或加密推理。
  QString replayScope;
  QByteArray replay;
};

struct ToolDefinition {
  QString name;
  QString description;
  QString parametersSchema;
};

struct ContextOptions {
  // 单位为估算 token。窗口为零时不裁剪，输出预留为零时自动计算。
  quint64 window = 0;
  quint64 reserve = 0;
  QString foreground;
  QList<ToolDefinition> tools;
  QString requiredTool;
};

struct Request {
  QList<Message> messages;
  QList<ToolDefinition> tools;
  QString requiredTool;
  quint64 estimated = 0;
  quint64 omittedMessages = 0;
};

enum class ContextError { PendingTools, UnknownTool, TooLarge };

class History {
public:
  // 拒绝无对应调用的结果，以及并行调用未全部结束时的非结果消息。
  [[nodiscard]] bool append(Message message);
  [[nodiscard]] const QList<Message> &messages() const { return stored; }
  [[nodiscard]] std::expected<Request, ContextError>
  buildContext(const ContextOptions &options = {}) const;

private:
  QList<Message> stored;
  QSet<QUuid> ids;
  QSet<QString> pending;
};

} // namespace zml::agent
