#pragma once

#include "ModLibrary/InstanceMods.hpp"
#include "ModLibrary/ModLibrary.hpp"

enum class ModStorage { Local, LibraryLinked, Unknown };

struct InstalledModInfo {
  InstalledModRecord record;
  ModStorage storage = ModStorage::Unknown;
  QString absolutePath;
  QStringList warnings;
  std::optional<std::uintmax_t> references;
};

// 同步文件操作，使用实例快照在后台执行。传入记录必须来自该实例的索引或 list()。
class InstanceModManager {
public:
  InstanceModManager(QDir instance, ModLibrary library, InstanceModIndex index,
                     QString loader = {});

  enum class Action { Scan, Import, Enable, Disable, Toggle, Uninstall };
  struct Update {
    QList<InstalledModInfo> items;
    QStringList errors;
    qsizetype completed = 0;
  };
  // 执行一次刷新或批量修改，返回最终的磁盘状态及每项失败原因。
  [[nodiscard]] Update apply(Action action,
                             const QList<InstalledModInfo> &rows = {},
                             const QStringList &paths = {}) const;

  [[nodiscard]] QList<InstalledModInfo>
  list(ModScope scope = ModScope::All) const;
  [[nodiscard]] std::expected<void, QString> refresh();
  // 批量或异步安装时，一次持有锁至本管理器及其副本释放。单项修改自动申请临时锁。
  [[nodiscard]] std::expected<void, QString>
  reserve(InstanceModLock::Ptr existing = {});
  [[nodiscard]] std::expected<void, QString>
  setEnabled(InstalledModRecord record, bool enabled,
             const ModFile *expectedFile = nullptr) const;
  [[nodiscard]] std::expected<void, QString>
  uninstall(const InstalledModRecord &record) const;
  [[nodiscard]] QStringList importWarnings(const QStringList &paths) const;
  [[nodiscard]] std::expected<void, QString>
  importLocal(const QString &sourcePath) const;
  [[nodiscard]] std::expected<QString, QString>
  verify(const InstalledModRecord &record) const;

private:
  std::expected<InstanceModLock::Ptr, QString> acquire() const;
  QDir instance;
  ModLibrary library;
  InstanceModIndex index;
  QString loader;
  InstanceModLock::Ptr lock;
};
