#pragma once

#include <QHash>
#include <QScrollArea>
#include <QUuid>

class QTimer;
class QToolButton;
class QVBoxLayout;

class AssistantTranscript final : public QScrollArea {
  Q_OBJECT
public:
  enum class Speaker { User, Assistant, Notice };
  enum class Format { Automatic, Plain };
  enum class ToolState {
    Queued,
    AwaitingApproval,
    AwaitingAnswer,
    Running,
    Waiting,
    Submitted,
    Succeeded,
    Declined,
    Skipped,
    Failed,
    Canceled,
    Interrupted
  };
  Q_ENUM(ToolState)

  // 只允许启动器内的固定目的地，模型文本和结果不提供链接或路径。
  enum class Destination { None, Instance, Downloads, Snapshots };
  Q_ENUM(Destination)

  struct Call {
    QString id;
    QString title;
    Destination destination = Destination::None;
  };

  explicit AssistantTranscript(QWidget *parent = nullptr);
  void clear();
  [[nodiscard]] bool isEmpty() const;
  // 只包含用户可见的消息正文，不导出原始工具负载或模型上下文。
  [[nodiscard]] QString toPlainText() const;

  void appendMessage(Speaker speaker, const QString &text,
                     Format format = Format::Automatic);
  void appendDelta(const QString &delta);
  void finishMessage(const QString &text);
  void interruptReply(const QString &notice, bool canceled);
  void scrollToLatest();

  // batch 是带调用的助手消息 UUID。服务可以在不同批次复用调用 ID。
  void beginTools(const QUuid &batch, const QString &preamble,
                  const QList<Call> &calls);
  void setToolState(const QUuid &batch, const QString &call, ToolState state,
                    const QString &task = {});
  void finishTool(const QUuid &batch, const QString &call,
                  const QString &result);

signals:
  void navigate(Destination destination);

protected:
  void resizeEvent(QResizeEvent *event) override;

private:
  class Message;
  class ToolHistory;
  Message *addMessage(Speaker speaker, Format format = Format::Automatic);
  void flushStream();
  void updateJump();

  QVBoxLayout *column;
  QTimer *refresh;
  QToolButton *jump;
  Message *stream = nullptr;
  QList<Message *> messages;
  QHash<QUuid, ToolHistory *> histories;
  bool follow = true;
};
