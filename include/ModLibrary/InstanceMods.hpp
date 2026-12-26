#pragma once

#include "File/HardLink.hpp"
#include "ModSource/ModInfo.hpp"
#include <atomic>
#include <QDir>
#include <QFuture>
#include <QList>
#include <QSet>
#include <QStringList>
#include <functional>
#include <memory>
#include <optional>

enum class ModScope { Enabled, Disabled, All };

[[nodiscard]] inline QDir instanceModDirectory(const QDir &instance,
                                               bool enabled) {
  return QDir(
      instance.absoluteFilePath(enabled ? "mods" : "zml/disabled-mods"));
}

// 单个已安装模组文件的检测记录，持久化到 <实例目录>/zml/mods.json。
struct InstalledModRecord {
  QString fileName;
  qint64 fileSize = 0;
  qint64 lastModifiedMs = 0;
  QStringList modIds;
  QString loader;
  QString displayName;
  QString version;
  QString sourceId;
  QString projectId;
  QString releaseId;
  QString libraryEntry;
  bool enabled = true;

  // 仅运行时使用。操作前复核，防止按旧列表操作同名替换文件。
  std::optional<FileIdentity> identity;
  bool operator==(const InstalledModRecord &) const = default;
};

// 同一进程内，一个实例的启动、安装和批量修改互斥。最后一个持有者释放后可再次申请。
class InstanceModLock {
public:
  using Ptr = std::shared_ptr<const InstanceModLock>;
  static std::expected<Ptr, QString> acquire(const QDir &instance);
  [[nodiscard]] bool covers(const QDir &instance) const;

private:
  explicit InstanceModLock(QString key) : key(std::move(key)) {}
  QString key;
};

// 在确认后、写入前的工作线程调用。只捕获值快照，调用方持续持有同一实例租约。
using ModWriteGuard = std::function<std::expected<void, QString>(
    const QDir &, const InstanceModLock::Ptr &, const std::shared_ptr<std::atomic_bool> &)>;
struct ModChangeGuards {
  ModWriteGuard install, update, disable;
};

// 同一实例的各页面共享扫描结果。查询和修改会等待扫描完成，应在后台调用。
class InstanceModIndex {
public:
  // 扫描 mods/ 和 zml/disabled-mods/，不创建这两个目录。
  void initialize(const QDir &instanceDirectory,
                  const QString &configFilePath = {});
  void rebuild();
  [[nodiscard]] bool isInitialized() const { return static_cast<bool>(state); }
  [[nodiscard]] QFuture<void> ready() const;
  [[nodiscard]] QString error() const;
  [[nodiscard]] bool isFor(const QDir &directory) const;

  // 依赖解析默认只看启用项，管理界面和助手显式请求 All。
  [[nodiscard]] QList<InstalledModRecord>
  records(ModScope scope = ModScope::Enabled) const;
  [[nodiscard]] QSet<QString> modIds(ModScope scope = ModScope::Enabled) const;
  [[nodiscard]] QList<InstalledModRecord>
  findByModId(const QString &modId, ModScope scope = ModScope::Enabled) const;
  [[nodiscard]] QList<InstalledModRecord>
  findByProject(const QString &sourceId, const QString &projectId,
                ModScope scope = ModScope::Enabled) const;

  // 仅记住平台查询得到的精确发布，不持久化直链。审计仍逐文件复核来源和摘要。
  void rememberRelease(const ModRef &ref, const ModRelease &release) const;
  [[nodiscard]] QList<ModInfo> trustedReleases() const;

  // 文件操作成功后更新内存。持久化失败时返回错误，下一次扫描重试写入。
  std::expected<void, QString> upsert(InstalledModRecord record,
                                      bool moved = false) const;
  std::expected<void, QString> removeByFileName(const QString &fileName,
                                                bool enabled = true) const;

  // 调用方持有同一实例的修改锁。回调在索引互斥区内执行，不能回调此索引。
  // 文件发布及原子保存任一步失败都调用还原，成功后才替换可见记录。
  using FileStep = std::function<std::expected<void, QString>()>;
  [[nodiscard]] std::expected<void, QString>
  commitFiles(const InstanceModLock::Ptr &lock,
              const QList<InstalledModRecord> &before,
              QList<InstalledModRecord> after, const FileStep &publish,
              const FileStep &restore) const;
  // 实例恢复负责整个目录的回退。与扫描互斥，成功后同步刷新已打开的索引。
  // 只有本机快照可以恢复 mods.json，外部 ZIP 不提供来源记录。
  [[nodiscard]] static std::expected<void, QString>
  publishRestore(const QDir &instance, const InstanceModLock::Ptr &lock,
                 bool restoresLocalIndex, const FileStep &publish);

private:
  friend class InstanceModManager;
  friend class PackImport;
  std::expected<void, QString>
  batch(const std::function<void(InstanceModIndex)> &edit) const;
  struct Table;
  struct State;
  std::shared_ptr<State> state;
  [[nodiscard]] std::shared_ptr<Table> table() const;
};
