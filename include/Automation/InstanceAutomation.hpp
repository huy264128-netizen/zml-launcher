#pragma once

#include "CloudStorage/InstanceSync.hpp"

#include <QDateTime>
#include <QObject>
#include <atomic>
#include <expected>
#include <functional>
#include <memory>

namespace zml::automation {
Q_NAMESPACE
template<class T> using Result = std::expected<T, QString>;

enum class Change { Install, Update, Disable };
Q_ENUM_NS(Change)
enum class SyncMode { Off, Preview, Upload, Download, Both };

struct Policy {
  bool beforeInstall = false;
  bool beforeUpdate = false;
  bool beforeDisable = false;
  bool fullOnExit = false;
  int intervalMinutes = 0; // 0 关闭，启动器运行时按间隔检查
  SyncMode sync = SyncMode::Off;
  int keepFull = 0; // 0 不建议回收；只交给安全回收入口预览
  bool operator==(const Policy &) const = default;
};

// 用户核对说明后将同一份许可交回 savePolicy。许可不含凭据，不能跨实例或方向复用。
struct Approval {
  QString description;
  QString stamp;
  storage::SyncBinding binding;
  bool operator==(const Approval &) const = default;
};

struct Checkpoint {
  QString path; // 未启用时为空
  bool reused = false;
  qsizetype fullCount = 0; // 保存时可读取的实例快照数量，不包括世界和配置修订版
};

enum class Trigger { BeforeInstall, BeforeUpdate, BeforeDisable, Scheduled, GameExit };
enum class Stage { Queued, Snapshot, WaitingForSync, Checking, Previewing, Applying };
enum class Outcome { Disabled, Saved, Unchanged, Previewed, Synced, NeedsReview, Failed, Cancelled };

Q_ENUM_NS(Trigger)
Q_ENUM_NS(Stage)
Q_ENUM_NS(Outcome)

struct Report {
  QUuid id;
  QDir game;
  Trigger trigger = Trigger::Scheduled;
  Outcome outcome = Outcome::Disabled;
  QDateTime finishedAt;
  QString message;
  Checkpoint snapshot;
  storage::SyncStats transfer; // 实际传输量，未应用计划时为零
  bool mayProceed() const; // 仅用于 beforeChange 的调用方
};

// 实例之间可并行做本地快照。共享同一个 StorageManager 的自动同步串行。
// 在服务所属 Qt 线程调用，只有 protectChange 是供已有后台事务使用的同步接口。
class InstanceAutomation final : public QObject {
  Q_OBJECT
public:
  InstanceAutomation(QDir launcherProfile, storage::StorageManager &storage, QObject *parent = nullptr);
  ~InstanceAutomation() override;

  [[nodiscard]] Result<Policy> policy(const QDir &game) const;
  [[nodiscard]] Result<Approval> approval(const QDir &game, SyncMode mode) const;
  [[nodiscard]] bool hasApproval(const QDir &game) const;
  [[nodiscard]] Result<void> savePolicy(const QDir &game, Policy policy, Approval approval = {});
  [[nodiscard]] storage::StorageManager *storageManager() const;
  // 手动同步对话框须在打开前登记。其销毁前暂停自动检测，避免使手动计划失效。
  [[nodiscard]] Result<void> reserveManualSync(QObject &lifetime);

  // 扫描或切换目录时登记已有实例。未启用计划时不创建计时任务，不写任何文件。
  [[nodiscard]] Result<void> watch(const QDir &game);
  void forget(const QDir &game);
  void checkDue(QDateTime now = QDateTime::currentDateTimeUtc());

  // 由调用方一直持有同一把锁，直到真正的变更完成。错误或取消必须阻止后续变更。
  // 两种入口二选一。异步入口返回任务编号，结果由 finished 交付。
  [[nodiscard]] Result<QUuid> beforeChange(const QDir &game, Change change,
                                          InstanceModLock::Ptr reservation);
  [[nodiscard]] static Result<Checkpoint> protectChange(const QDir &launcherProfile, const QDir &game,
      Change change, InstanceModLock::Ptr reservation, std::shared_ptr<std::atomic_bool> cancelled = {});

  [[nodiscard]] ModChangeGuards changeGuards() const;
  [[nodiscard]] bool hasJobs() const;
  [[nodiscard]] bool isRunning(const QDir &game) const;

  // 与 RunSessionManager 的同名信号直接连接。退出时由路径解析当前值快照，不依赖界面选中项。
  using TargetResolver = std::function<std::optional<storage::SyncTarget>(const QDir &)>;
  void setTargetResolver(TargetResolver resolve);
  void gameStarted(const QString &instancePath, const QUuid &runId);
  void gameExited(const QString &instancePath, const QUuid &runId, int exitCode, bool stopped);

  [[nodiscard]] QUuid activeJob(const QDir &game) const;
  [[nodiscard]] QList<Report> history(const QDir &game) const;
  bool cancel(QUuid id);
  [[nodiscard]] bool canRetry(const QDir &game) const;
  // 只重试上次自动任务。重新读取策略、扫描两端，绝不重放旧计划或用户的修改操作。
  [[nodiscard]] Result<QUuid> retry(const QDir &game);

signals:
  void stageChanged(QUuid id, QDir game, zml::automation::Stage stage);
  void previewReady(QUuid id, QDir game, zml::storage::SyncPlan plan);
  void finished(zml::automation::Report report);
  void policyChanged(QDir game);
  // 接收方仅可发起安全回收预览。保留当前恢复点，不在此模块删除清单或对象。
  void retentionRequested(QDir game, int keepFull, QString protectedSnapshot);

private:
  struct Private;
  std::unique_ptr<Private> d;
};
} // namespace zml::automation

Q_DECLARE_METATYPE(zml::automation::Report)
Q_DECLARE_METATYPE(zml::automation::Stage)
