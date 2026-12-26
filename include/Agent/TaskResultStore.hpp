#pragma once

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QList>
#include <QSet>
#include <QString>
#include <QUuid>
#include <algorithm>
#include <optional>
#include <utility>

namespace zml::agent {

// 只在所属 Agent 的线程访问。服务只收到原参数和停止令牌，身份由闭包保留。
struct TaskIdentity {
  QUuid sessionId, runId, messageId;
  QString callId, tool, taskId;
  bool localId = false;
  bool operator==(const TaskIdentity &) const = default;
};

class TaskResultStore final {
public:
  enum class Kind { Query, Change };
  static constexpr qsizetype maxPending = 16;
  static constexpr qsizetype maxRecords = 32;
  static constexpr qsizetype maxResultBytes = 24 * 1024;
  static constexpr qsizetype maxBufferedBytes = 64 * 1024;

  explicit TaskResultStore(QUuid session = {})
      : sessionId(session.isNull() ? QUuid::createUuid() : session) {}
  TaskResultStore(const TaskResultStore &) = delete;
  TaskResultStore &operator=(const TaskResultStore &) = delete;
  TaskResultStore(TaskResultStore &&) = default;
  TaskResultStore &operator=(TaskResultStore &&) = default;

  // 即使同一会话、同一调用 ID 在另一轮重现，也不会复用任务句柄。
  [[nodiscard]] std::optional<TaskIdentity>
  begin(QUuid messageId, const QString &callId, const QString &tool,
        Kind kind = Kind::Query, bool localId = false) {
    if (closed || messageId.isNull() || callId.isEmpty() ||
        callId.size() > 256 || !validTool(tool) ||
        (kind == Kind::Query && pending >= maxPending))
      return {};
    for (const auto &record : records)
      if (record.key.messageId == messageId && record.key.callId == callId)
        return {};
    if (records.size() == maxRecords) {
      // 只淘汰展示记录，绝不为了新请求丢弃在途或尚未领取的结果。
      auto old = std::ranges::find_if(records, [](const Record &r) {
        return !r.active() && !r.collectible;
      });
      if (old == records.end())
        return {};
      records.erase(old);
    }
    TaskIdentity key{
        sessionId, runId, messageId,
        callId,    tool,  QUuid::createUuid().toString(QUuid::WithoutBraces),
        localId};
    const bool query = kind == Kind::Query;
    records.append(
        {key,
         query ? QStringLiteral("running") : QStringLiteral("review"),
         query,
         {}});
    if (query)
      ++pending;
    return key;
  }

  [[nodiscard]] bool applying(const TaskIdentity &key) {
    auto *r = find(key);
    if (!r || r->state != "review")
      return false;
    r->state = "applying";
    return true;
  }

  // 只接收一次真实结果。已提交并不表示服务完成了操作。
  [[nodiscard]] static QString outcome(const QJsonObject &value) {
    const auto status = value.value("status");
    if (status == "declined" || status == "canceled" || status == "interrupted")
      return status.toString();
    if (value.contains("error") || value.value("ok") == false ||
        status == "failed" || status == "error")
      return QStringLiteral("failed");
    if (value.value("requestSubmitted").toBool() ||
        value.value("completed") == false || status == "submitted")
      return QStringLiteral("submitted");
    return QStringLiteral("completed");
  }

  // 空串表示来自旧轮次、身份不符或重复回调。
  [[nodiscard]] QString finish(const TaskIdentity &key,
                               const QJsonObject &value) {
    auto *r = find(key);
    if (!r || !r->active())
      return {};
    auto state = outcome(value);
    if (r->state == "review" && state != "declined" && state != "failed")
      return {};
    if (r->collectible) {
      auto data = QJsonDocument(value).toJson(QJsonDocument::Compact);
      // 为最多 16 个溢出错误各保留 64 字节，队列不会挤掉已有结果。
      if (data.size() > maxResultBytes ||
          bytes + data.size() > maxBufferedBytes - maxPending * 64) {
        data = R"({"error":"task_result_too_large"})";
        state = "failed";
      }
      bytes += data.size();
      r->result = std::move(data);
      ready.append(key.taskId);
    } else if (state == "completed" && value.value("status") != "applied") {
      state = "failed";
    }
    r->state = state;
    return state;
  }

  [[nodiscard]] bool hasPending() const { return pending > 0; }

  // nullopt 表示等待一次真实完成事件。模型只可见本轮尚未领取的查询。
  [[nodiscard]] std::optional<QJsonObject> resolve(const QString &name,
                                                   const QJsonObject &args) {
    const QJsonObject invalid{{"error", "invalid_arguments"}};
    if (name == "yield") {
      if (!args.isEmpty())
        return invalid;
      if (!hasPending())
        return QJsonObject{{"status", "no_pending_tasks"}};
      if (ready.isEmpty())
        return {};
      return take(ready);
    }
    const auto id = args.value("id").toString();
    if ((name != "monitor" && name != "wait") || args.size() != 1 ||
        id.isEmpty() || id.size() > 64)
      return invalid;
    const auto *r = lookup(id);
    if (!r || !r->collectible)
      return QJsonObject{{"error", "unknown_task"}};
    if (name == "monitor")
      return metadata(*r);
    if (r->active())
      return {};
    return take({id});
  }

  // 停止后只保留状态。服务可能已收到变更，不能把中断说成已回滚。
  QList<TaskIdentity> close(bool canceled) {
    closed = true;
    QList<TaskIdentity> interrupted;
    for (auto &r : records) {
      if (r.active()) {
        if (r.collectible)
          interrupted.append(r.key);
        r.state =
            canceled && r.state != "applying" ? "canceled" : "interrupted";
      }
      r.collectible = false;
      r.result.clear();
    }
    pending = bytes = 0;
    ready.clear();
    return interrupted;
  }

  // 快照不保存参数、结果、原始调用
  // ID、审批或执行闭包。没有导入到运行队列的接口。
  [[nodiscard]] QByteArray snapshot() const {
    QJsonArray tasks;
    for (const auto &r : records)
      tasks.append(QJsonObject{
          {"task_id", r.key.taskId},
          {"message_id", r.key.messageId.toString(QUuid::WithoutBraces)},
          {"tool", r.key.tool},
          {"status", r.state}});
    return QJsonDocument(
               QJsonObject{
                   {"version", 1},
                   {"session_id", sessionId.toString(QUuid::WithoutBraces)},
                   {"run_id", runId.toString(QUuid::WithoutBraces)},
                   {"tasks", tasks}})
        .toJson(QJsonDocument::Compact);
  }

  [[nodiscard]] static std::optional<QJsonArray>
  restoreView(const QByteArray &data, const QUuid &expectedSession) {
    if (expectedSession.isNull() || data.size() > 16 * 1024)
      return {};
    const auto root = QJsonDocument::fromJson(data).object();
    if (root.size() != 4 || root["version"] != 1 ||
        root["session_id"] != expectedSession.toString(QUuid::WithoutBraces) ||
        !validId(root["run_id"].toString()) || !root["tasks"].isArray())
      return {};
    const auto tasks = root["tasks"].toArray();
    if (tasks.size() > maxRecords)
      return {};
    QJsonArray view;
    QSet<QString> ids;
    for (const auto &item : tasks) {
      auto row = item.toObject();
      const auto id = row.value("task_id").toString();
      const auto state = row.value("status").toString();
      if (row.size() != 4 || ids.contains(id) || !validId(id) ||
          !validId(row.value("message_id").toString()) ||
          !validTool(row.value("tool").toString()))
        return {};
      if (activeState(state))
        row["status"] = "interrupted";
      else if (state != "submitted" && state != "completed" &&
               state != "failed" && state != "declined" &&
               state != "canceled" && state != "interrupted")
        return {};
      ids.insert(id);
      view.append(row);
    }
    return view;
  }

private:
  static bool validTool(const QString &name) {
    return !name.isEmpty() && name.size() <= 64 &&
           std::ranges::all_of(name, [](QChar c) {
             return c.unicode() < 128 &&
                    (c.isLetterOrNumber() || c == '_' || c == '-');
           });
  }
  static bool validId(const QString &text) {
    const auto id = QUuid::fromString(text);
    return !id.isNull() && id.toString(QUuid::WithoutBraces) == text;
  }
  static bool activeState(const QString &state) {
    return state == "running" || state == "review" || state == "applying";
  }
  struct Record {
    TaskIdentity key;
    QString state;
    bool collectible;
    QByteArray result;
    bool active() const { return activeState(state); }
  };
  static QJsonObject metadata(const Record &r) {
    QJsonObject info{
        {"task_id", r.key.taskId}, {"tool", r.key.tool}, {"status", r.state}};
    if (!r.key.localId)
      info["call_id"] = r.key.callId;
    return info;
  }
  Record *lookup(const QString &id) {
    auto it = std::ranges::find_if(
        records, [&](const Record &r) { return r.key.taskId == id; });
    return it == records.end() ? nullptr : &*it;
  }
  Record *find(const TaskIdentity &key) {
    auto *r = lookup(key.taskId);
    return !closed && r && r->key == key ? r : nullptr;
  }
  QJsonObject take(QList<QString> ids) {
    QJsonArray results;
    for (const auto &id : std::as_const(ids)) {
      auto *r = lookup(id);
      Q_ASSERT(r && r->collectible && !r->active());
      auto item = metadata(*r);
      item["result"] = QJsonDocument::fromJson(r->result).object();
      results.append(item);
      bytes -= r->result.size();
      r->result.clear();
      r->collectible = false;
      --pending;
      ready.removeOne(id);
    }
    return {{"status", "ready"}, {"results", results}};
  }

  QUuid sessionId, runId = QUuid::createUuid();
  QList<Record> records;
  QList<QString> ready;
  qsizetype pending = 0, bytes = 0;
  bool closed = false;
};

} // namespace zml::agent
