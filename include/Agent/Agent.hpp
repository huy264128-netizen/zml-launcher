#pragma once

#include "Agent/Model.hpp"
#include "Agent/TaskResultStore.hpp"
#include <QNetworkAccessManager>
#include <QPointer>
#include <QTimer>
#include <functional>
#include <optional>
#include <stop_token>
#include <variant>

namespace zml::agent {

class ChatGptAuth;
class ChatGptRefreshPool;

// 工具在 Qt 线程池并发运行，须自行校验参数、权限并响应停止请求。
using Tool = std::function<QString(const QJsonObject &, std::stop_token)>;

// 工作线程只生成预览。唯一的执行闭包留在本地，确认后在 Agent 所在线程启动。
using ToolCompletion = std::function<void(QJsonObject)>;
// 由 Agent 所在线程发起并在同一线程回调。将信号和超时绑定到本次查询的 owner。
using AsyncTool = std::function<void(QObject *, const QJsonObject &,
                                     std::stop_token, ToolCompletion)>;
struct ToolReview {
  QString title, details, confirm;
  std::function<void(QObject *, std::stop_token, ToolCompletion)> apply;
};
using ReviewTool = std::function<std::expected<ToolReview, QJsonObject>(
    const QJsonObject &, std::stop_token)>;

// 在读取数据、发起网络查询或准备联网计划之前，在 Agent 所在线程审批。
using ToolGate = std::function<bool(const QJsonObject &)>;
using ApprovalReply = std::function<void(bool)>;
struct RunOptions {
  ContextOptions context; // tools 由已注册工具生成。
  int maxToolRounds = 8;
  int timeoutMs = 60000; // 流式请求为读取空闲时限。
  bool stream = false;
  // 由发起页面在本线程复核。返回 false 时不发送下一轮、也不提交变更。
  std::function<bool()> stillSelected;
  // 需要审批的工具没有此回调时不执行。答复可同步或异步，仅第一次有效。
  std::function<void(const QString &, const QJsonObject &, ApprovalReply)>
      authorize;
  // 本地会话标识。缺省使用历史中第一条用户消息的 UUID。
  QUuid sessionId;
  QString reasoningEffort; // 本轮所有请求（含工具续轮）共用。
};

class Agent final : public QObject {
  Q_OBJECT
public:
  enum class State {
    Idle,
    Generating,
    Authorizing,
    Dispatching,
    WaitingTools,
    WaitingReview,
    Applying,
    Yielding,
    Stopping
  };
  Q_ENUM(State)

  explicit Agent(Model model, QObject *parent = nullptr);
  ~Agent() override;
  void setRefreshPool(ChatGptRefreshPool &pool);
  [[nodiscard]] bool addTool(ToolDefinition definition, Tool handler,
                             ToolGate gate = {});
  [[nodiscard]] bool addAsyncTool(ToolDefinition definition, AsyncTool handler,
                                  bool asksUser = false, ToolGate gate = {});
  [[nodiscard]] bool addReviewedTool(ToolDefinition definition,
                                     ReviewTool handler, ToolGate gate = {});
  // 为已安装的非交互异步查询增加 <name>_async。参数与审批沿用原工具。
  [[nodiscard]] bool addTaskAlias(const QString &name);
  [[nodiscard]] State state() const { return phase; }
  [[nodiscard]] QByteArray taskSnapshot() const { return tasks.snapshot(); }
  // 只能取消本轮仍在执行的后台查询，不能撤销已提交的变更。
  [[nodiscard]] bool cancelTask(const QString &taskId);
  // 异步审批卡保存这个绑定当前预览的答复，旧卡片不能批准另一项变更。
  [[nodiscard]] ApprovalReply reviewReply();
  void decideReview(bool approved);
  // 同一时间只接受一次运行，返回 false 时不会发出完成信号。
  [[nodiscard]] bool start(History input, RunOptions options = {});
  [[nodiscard]] const History &history() const { return current; }
  void cancel();

signals:
  // 本地展示事件，按助手消息与调用 ID 配对，不包含参数、结果或授权信息。
  void toolCallChanged(const QUuid &messageId, const QString &callId,
                       const QString &tool, const QString &status,
                       const QString &taskId);
  void toolsStarted(const QStringList &names);
  void reviewRequested(const QString &title, const QString &details,
                       const QString &confirm, const QString &tool,
                       const QJsonObject &arguments);
  void reviewFinished(const QJsonObject &result);
  void textDelta(const QString &delta);
  void finished(const QString &text);
  void failed(const QString &reason);
  void canceled();

private:
  struct Handler {
    Tool read;
    ReviewTool prepare;
    AsyncTool query;
    bool asksUser = false;
    ToolGate gate;
    QString original;
  };
  struct Background {
    TaskIdentity key;
    QPointer<QTimer> owner;
    std::stop_source stop;
  };
  bool report(qsizetype index, const QString &status, QString taskId = {});
  void startTask(qsizetype index, const AsyncTool &query);
  void endTask(const TaskIdentity &key, QJsonObject result);
  void advanceBatch();
  void authorizeNext(qsizetype index);
  void runBatch();
  void startQuery(qsizetype index, const QJsonObject &args);
  QList<QPointer<QObject>> pendingQueries;
  bool addHandler(ToolDefinition definition, Handler handler);
  void completeTool(qsizetype index, QString result);
  void requestReview(ToolReview review);
  void generate();
  void sendGenerateRequest();
  void accept(Message message);
  void stop(bool canceled = false);
  void finishBatch();
  void fail(const QString &reason);

  Model model;
  QNetworkAccessManager network;
  QPointer<QNetworkReply> reply;
  QPointer<ChatGptRefreshPool> refreshPool;
  QPointer<ChatGptAuth> authRefresher;
  QTimer timer;
  QList<ToolDefinition> definitions;
  QHash<QString, Handler> handlers;
  bool taskControls = false;
  TaskResultStore tasks;
  QHash<QString, Background> background;
  std::optional<TaskIdentity> reviewTask;
  QUuid batchId, inputId, lastApprovedInput;
  QList<qsizetype> submittedChanges;
  std::optional<ToolReview> review;
  bool changesStopped = false;
  bool asked = false;
  RunOptions options;
  History current;
  std::stop_source source;
  QList<ToolCall> calls;
  QList<QJsonObject> arguments;
  QList<QString> outputs;
  State phase = State::Idle;
};
} // namespace zml::agent
