#pragma once

#include "GameInstance/InstanceLifecycle.hpp"
#include "InstanceTools_p.hpp"

namespace zml::automation {
class InstanceAutomation;
}

namespace zml::agent::detail::maintenance {
// Workspace 由启动器页面持有。重扫实例后只恢复同一目录身份的结果，
// 不保存操作参数、授权、云端凭据或可重放的执行闭包。
struct Workspace;
struct State;
using Bound = std::shared_ptr<State>;

[[nodiscard]] std::shared_ptr<Workspace>
workspace(const AppContext &context, automation::InstanceAutomation &automation,
          std::function<bool()> available);
struct Binding {
  Bound state;
  std::function<QList<ToolSpec>()> tools;
};
[[nodiscard]] Binding bind(const InstanceTarget &target,
                           const std::shared_ptr<Workspace> &workspace,
                           const InstanceServices::Refresh &refresh);

// 给本机审批后的进度提示，不重新访问磁盘或账号。
[[nodiscard]] QString progressText(const Bound &state);
[[nodiscard]] QJsonObject execute(const Bound &state, const QString &action,
                                  std::stop_token token,
                                  const std::function<QJsonObject()> &commit);

[[nodiscard]] bool safeBindingFile(const QDir &game, bool required);
struct Metadata {
  QString path;
  FileIdentity identity;
  [[nodiscard]] bool valid() const;
};
[[nodiscard]] QString worldRef(const QString &path);
[[nodiscard]] QJsonObject explain(const lifecycle::SnapshotDiff &diff,
                                  bool world, std::stop_token token);
[[nodiscard]] QJsonObject describeFile(const lifecycle::SnapshotChange &entry,
                                       bool world);

struct Restore {
  lifecycle::RestorePreview plan;
  QDateTime created;
  QString sourceWorld;
  Metadata metadata;
};
using Problem = std::unexpected<QJsonObject>;
[[nodiscard]] std::expected<Restore, QJsonObject>
restore(const QDir &game, const QJsonObject &args, std::stop_token token,
        lifecycle::Reservation reservation = {});
[[nodiscard]] QJsonObject impact(const lifecycle::RestorePreview &preview);
[[nodiscard]] QString restoreDetails(const Restore &restore,
                                     const QString &ref);

struct Backup;
using BackupPtr = std::shared_ptr<const Backup>;
[[nodiscard]] std::expected<BackupPtr, QJsonObject>
prepareBackup(const QDir &game, bool full, std::stop_token token,
              lifecycle::Reservation reservation = {});
[[nodiscard]] QJsonObject summary(const BackupPtr &backup);
[[nodiscard]] QString backupDetails(const BackupPtr &backup);
[[nodiscard]] QJsonObject save(const QDir &game, const BackupPtr &backup,
                               const lifecycle::Reservation &lock,
                               std::stop_token token);
} // namespace zml::agent::detail::maintenance
