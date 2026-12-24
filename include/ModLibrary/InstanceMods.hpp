#pragma once

#include "File/HardLink.hpp"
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

  // 依赖解析和助手默认只看启用项，管理界面显式请求 All。
  [[nodiscard]] QList<InstalledModRecord>
  records(ModScope scope = ModScope::Enabled) const;
  [[nodiscard]] QSet<QString> modIds(ModScope scope = ModScope::Enabled) const;
  [[nodiscard]] QList<InstalledModRecord>
  findByModId(const QString &modId, ModScope scope = ModScope::Enabled) const;
  [[nodiscard]] QList<InstalledModRecord>
  findByProject(const QString &sourceId, const QString &projectId,
                ModScope scope = ModScope::Enabled) const;

  // 文件操作成功后更新内存。持久化失败时返回错误，下一次扫描重试写入。
  std::expected<void, QString> upsert(InstalledModRecord record,
                                      bool moved = false) const;
  std::expected<void, QString> removeByFileName(const QString &fileName,
                                                bool enabled = true) const;

private:
  friend class InstanceModManager;
  std::expected<void, QString>
  batch(const std::function<void(InstanceModIndex)> &edit) const;
  struct Table;
  struct State;
  std::shared_ptr<State> state;
  [[nodiscard]] std::shared_ptr<Table> table() const;
};
