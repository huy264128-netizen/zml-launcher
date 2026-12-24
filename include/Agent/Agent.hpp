#pragma once

#include "Agent/Model.hpp"
#include <QNetworkAccessManager>
#include <QPointer>
#include <QTimer>
#include <functional>
#include <stop_token>

namespace zml::agent {

// 工具在 Qt 线程池并发运行，须自行校验参数、权限并响应停止请求。
using Tool = std::function<QString(const QJsonObject &, std::stop_token)>;

struct RunOptions {
  ContextOptions context; // tools 由已注册工具生成。
  int maxToolRounds = 8;
  int timeoutMs = 60000; // 流式请求为读取空闲时限。
  bool stream = false;
};

class Agent final : public QObject {
  Q_OBJECT
public:
  explicit Agent(Model model, QObject *parent = nullptr);
  ~Agent() override;
  [[nodiscard]] bool addTool(ToolDefinition definition, Tool handler);
  // 同一时间只接受一次运行，返回 false 时不会发出完成信号。
  [[nodiscard]] bool start(History input, RunOptions options = {});
  [[nodiscard]] const History &history() const { return current; }
  void cancel();

signals:
  void toolsStarted(const QStringList &names);
  void textDelta(const QString &delta);
  void finished(const QString &text);
  void failed(const QString &reason);
  void canceled();

private:
  void generate();
  void accept(Message message);
  void stop();
  void finishBatch();
  void fail(const QString &reason);

  Model model;
  QNetworkAccessManager network;
  QPointer<QNetworkReply> reply;
  QTimer timer;
  QList<ToolDefinition> definitions;
  QHash<QString, Tool> handlers;
  RunOptions options;
  History current;
  std::stop_source source;
  QList<ToolCall> calls;
  QList<QString> outputs;
  int remaining = 0;
  bool running = false;
};
} // namespace zml::agent
