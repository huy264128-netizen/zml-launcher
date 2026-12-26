#pragma once

#include "Agent/Context.hpp"
#include "Gui/AssistantTranscript.hpp"

// 每次发送新建一个游标，只投影这一轮追加的消息。工具进度可能早于整批结果。
class AssistantToolFeed final {
public:
  AssistantToolFeed(AssistantTranscript &view, qsizetype begin)
      : view(view), cursor(begin) {}

  QHash<QString, QString> titles;
  bool canNavigate = false;

  // 同批审批收齐后才会运行。等待下一次决定时，上一项已不在等待批准。
  void decided(bool approved) {
    if (authorizing.isEmpty())
      return;
    view.setToolState(batch, authorizing,
                      approved ? AssistantTranscript::ToolState::Queued
                               : AssistantTranscript::ToolState::Declined);
    authorizing.clear();
  }

  void sync(const zml::agent::History &history) {
    using zml::agent::Role;
    const auto &entries = history.messages();
    while (cursor < entries.size()) {
      const auto &message = entries.at(cursor++);
      if (message.role == Role::Assistant && !message.calls.isEmpty()) {
        batch = message.id;
        QList<AssistantTranscript::Call> calls;
        for (const auto &call : message.calls)
          calls.append({call.id, title(call.name), destination(call.name)});
        view.beginTools(batch, message.text, calls);
      } else if (message.role == Role::Tool && !batch.isNull()) {
        view.finishTool(batch, message.resultFor, message.text);
      }
    }
  }

  void progress(const QUuid &message, const QString &call, const QString &tool,
                const QString &status, const QString &task) {
    using State = AssistantTranscript::ToolState;
    static const QHash<QString, State> phases{
        {"declared", State::Queued},
        {"authorizing", State::AwaitingApproval},
        {"review", State::AwaitingApproval},
        {"running", State::Running},
        {"applying", State::Running},
        {"waiting", State::Waiting},
        {"submitted", State::Submitted},
        {"completed", State::Succeeded},
        {"failed", State::Failed},
        {"declined", State::Declined},
        {"canceled", State::Canceled},
        {"interrupted", State::Interrupted}};
    auto it = phases.constFind(status);
    if (it != phases.cend()) {
      if (status == "authorizing" && message == batch)
        authorizing = call;
      const auto state = tool == "ask_user" && status == "running"
                             ? State::AwaitingAnswer
                             : it.value();
      view.setToolState(message, call, state, task);
    }
  }

private:
  AssistantTranscript::Destination destination(const QString &name) const {
    using enum AssistantTranscript::Destination;
    if (!canNavigate || !titles.contains(name))
      return None;
    if (name == "download_tasks" || name == "control_download" ||
        name == "version_status")
      return Downloads;
    if (name == "instance_history" || name == "manage_instance" ||
        name == "backup_world" || name == "maintenance_status")
      return Snapshots;
    return Instance;
  }

  QString title(const QString &name) const {
    if (titles.contains(name))
      return titles.value(name);
    if (name == "ask_user")
      return AssistantTranscript::tr("补充提问");
    if (name == "monitor")
      return AssistantTranscript::tr("查询任务进度");
    if (name == "wait" || name == "yield")
      return AssistantTranscript::tr("等待任务结果");
    if (name.endsWith("_async") && titles.contains(name.chopped(6)))
      return AssistantTranscript::tr("后台查询 · %1")
          .arg(titles.value(name.chopped(6)));
    return AssistantTranscript::tr("未知工具");
  }

  AssistantTranscript &view;
  qsizetype cursor;
  QUuid batch;
  QString authorizing;
};
