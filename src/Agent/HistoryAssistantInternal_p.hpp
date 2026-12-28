#pragma once

#include "Automation/InstanceAutomation.hpp"
#include "HistoryAssistant_p.hpp"
#include "TransferScope_p.hpp"
#include <QDeadlineTimer>
#include <mutex>

namespace zml::agent::detail::maintenance {
namespace st = zml::storage;
namespace au = zml::automation;

// 同一页面绑定的唯一待确认计划。计划和目标摘要都不发给模型，也不写入会话。
struct Ticket {
  st::SyncPlan plan;
  st::SyncDirection direction;
  QString ref, approvalStamp, sourceStamp;
  bool trusted = false;
  QDeadlineTimer expires{5 * 60 * 1000};
};

struct State {
  explicit State(transfers::Scope scope) : scope(std::move(scope)) {}
  const transfers::Scope scope;

  mutable std::mutex mutex;
  std::optional<Ticket> ticket;
  quint64 generation = 0; // 使已打开的旧审批在下一次操作开始后也失效。
  QJsonObject last;
  QDeadlineTimer expiry;
  std::weak_ptr<st::SyncProgress> progress;

  [[nodiscard]] bool start(const QString &kind, const QString &action,
                           const QString &phase,
                           st::InstanceSync::Progress service = {},
                           std::optional<quint64> expected = {});
  void phase(const QString &stage);
  QJsonObject finish(QJsonObject value);
  [[nodiscard]] QJsonObject status() const;
};

// 与账号和自动化服务的交互只在其所属 Qt
// 线程进行。工作线程只使用目录值和只读计划。
struct Host {
  QPointer<au::InstanceAutomation> automation;
  au::InstanceAutomation::TargetResolver resolve;
  std::function<bool()> available;
};

[[nodiscard]] QString syncSizeText(qint64 bytes);

[[nodiscard]] std::optional<ToolSpec>
synchronization(const Bound &state, const Host &host,
                const InstanceServices::Refresh &refresh);
} // namespace zml::agent::detail::maintenance
