#include "AutomationPolicy_p.hpp"
#include "../GameInstance/InstanceLifecycle_p.hpp"
#include <QCoreApplication>
#include <algorithm>

#include <QFileInfo>
#include <QLoggingCategory>

namespace zml::automation {
namespace {
namespace lc = zml::lifecycle;
Q_LOGGING_CATEGORY(checkpointLog, "zml.automation.checkpoint")

QString label(Trigger trigger) {
  switch (trigger) {
  case Trigger::BeforeInstall: return QCoreApplication::translate("Automation", "安装模组前自动快照");
  case Trigger::BeforeUpdate: return QCoreApplication::translate("Automation", "更新前自动快照");
  case Trigger::BeforeDisable: return QCoreApplication::translate("Automation", "禁用模组前自动快照");
  case Trigger::Scheduled: return QCoreApplication::translate("Automation", "定时实例快照");
  case Trigger::GameExit: return QCoreApplication::translate("Automation", "游戏退出后创建的实例快照");
  }
  return {};
}

bool enabled(const Policy &policy, Trigger trigger) {
  switch (trigger) {
  case Trigger::BeforeInstall: return policy.beforeInstall;
  case Trigger::BeforeUpdate: return policy.beforeUpdate;
  case Trigger::BeforeDisable: return policy.beforeDisable;
  case Trigger::Scheduled: return policy.intervalMinutes > 0;
  case Trigger::GameExit: return policy.fullOnExit;
  }
  return false;
}

bool cancelled(const std::shared_ptr<std::atomic_bool> &flag) {
  return flag && flag->load();
}
} // namespace

bool Report::mayProceed() const {
  return (trigger == Trigger::BeforeInstall || trigger == Trigger::BeforeUpdate ||
          trigger == Trigger::BeforeDisable) &&
         (outcome == Outcome::Disabled || outcome == Outcome::Saved || outcome == Outcome::Unchanged);
}

Trigger detail::triggerFor(Change change) {
  switch (change) {
  case Change::Install: return Trigger::BeforeInstall;
  case Change::Update: return Trigger::BeforeUpdate;
  case Change::Disable: return Trigger::BeforeDisable;
  }
  return Trigger::BeforeUpdate;
}

Result<std::unique_ptr<QLockFile>> detail::reservePublication(const QDir &game) {
  return lc::detail::run([&] { return lc::detail::publicationLock(lc::detail::locate(game)); });
}

Result<Checkpoint> detail::capture(const QDir &game, const Settings &settings, Trigger trigger,
                                   InstanceModLock::Ptr lock, const std::shared_ptr<std::atomic_bool> &stop) {
  const bool full = trigger == Trigger::Scheduled || trigger == Trigger::GameExit;
  if ((!full && !lock) || (lock && !lock->covers(game)))
    return std::unexpected(QCoreApplication::translate("Automation", "无法独占修改此实例，请等其他任务结束后重试。"));
  const auto stopped = QCoreApplication::translate("Automation", "已取消自动快照。");
  if (cancelled(stop)) return std::unexpected(stopped);
  if (!enabled(settings.policy, trigger)) return Checkpoint{};
  if (!lock) {
    auto reservation = InstanceModLock::acquire(game);
    if (!reservation) return std::unexpected(reservation.error());
    lock = std::move(*reservation);
  }
  if (identityFor(game) != settings.identity)
    return std::unexpected(QCoreApplication::translate("Automation", "实例目录已经变化，请重新选择。"));

  // 比较会重建配置链、校验对象并扫描当前磁盘。损坏记录不可作为恢复点。
  const auto history = full ? lc::snapshots(game) : lc::configurationVersions(game);
  if (!history) return std::unexpected(history.error());
  const auto fullCount = full ? std::ranges::count_if(*history, [](const lc::Snapshot &snapshot) {
    return snapshot.world.isEmpty() && snapshot.error.isEmpty();
  }) : 0;
  for (const auto &last : *history) {
    if (!last.world.isEmpty()) continue;
    if (!last.error.isEmpty()) break;
    // 旧版 game/ 快照的捕获范围较窄，不可作为当前实例快照复用。
    if (full && QDir(last.path).exists("game")) break;
    if (cancelled(stop)) return std::unexpected(stopped);
    // 即使没有修改，也不能在另一进程正在恢复、运行或回收时放行后续操作。
    const auto publishing = reservePublication(game);
    if (!publishing) return std::unexpected(publishing.error());
    const auto diff = lc::compareSnapshots(game, last.path, {}, lock);
    if (diff && diff->entries.isEmpty() && !diff->counts.added &&
        !diff->counts.removed && !diff->counts.modified)
      return Checkpoint{last.path, true, fullCount};
    break;
  }
  if (cancelled(stop)) return std::unexpected(stopped);
  if (identityFor(game) != settings.identity)
    return std::unexpected(QCoreApplication::translate("Automation", "实例目录已经变化，无法保存快照。"));
  // 生命周期接口只允许完整提交。提交期间的取消由调用方在返回后处理，不删除已发布的恢复点。
  auto saved = full ? lc::createSnapshot(game, label(trigger), lock)
                    : lc::createConfigurationVersion(game, label(trigger), lc::SnapshotSource::Update, lock);
  if (!saved) return std::unexpected(saved.error());
  return Checkpoint{*saved, false, full ? fullCount + 1 : 0};
}

Result<Checkpoint> InstanceAutomation::protectChange(const QDir &profile, const QDir &game, Change change,
    InstanceModLock::Ptr reservation, std::shared_ptr<std::atomic_bool> stop) {
  const auto settings = detail::readSettings(profile, game);
  if (!settings) return std::unexpected(settings.error());
  const auto result = detail::capture(game, *settings, detail::triggerFor(change), std::move(reservation), stop);
  if (cancelled(stop))
    return std::unexpected(QCoreApplication::translate("Automation", "操作已取消，未继续修改实例。已完成的快照会保留。"));
  if (!result)
    qCWarning(checkpointLog) << "checkpoint failed" << change;
  else if (!result->path.isEmpty())
    qCInfo(checkpointLog) << (result->reused ? "checkpoint reused" : "checkpoint saved") << change;
  return result;
}
} // namespace zml::automation
