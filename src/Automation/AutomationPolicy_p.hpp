#pragma once
#include "Automation/InstanceAutomation.hpp"
#include <QLockFile>

namespace zml::automation::detail {
struct Settings {
  Policy policy;
  QString approval;
  QString identity;
  bool operator==(const Settings &) const = default;
};

QString keyFor(const QDir &game);
Result<QString> identityFor(const QDir &game);
Result<Settings> readSettings(const QDir &profile, const QDir &game);
Result<void> writeSettings(const QDir &profile, const QDir &game, const Settings &settings);
Result<Approval> describe(const QDir &game, SyncMode mode, const storage::StorageManager &manager,
                          const QUuid &session);
Result<std::unique_ptr<QLockFile>> reservePublication(const QDir &game);
Result<Checkpoint> capture(const QDir &game, const Settings &settings, Trigger trigger,
                           InstanceModLock::Ptr lock, const std::shared_ptr<std::atomic_bool> &cancelled);
Trigger triggerFor(Change change);
} // namespace zml::automation::detail
