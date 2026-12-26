#pragma once

#include "ModLibrary/InstanceMods.hpp"
#include "ModLibrary/ModLibrary.hpp"
#include <functional>

// 数据包必须指定已存在的存档。安装地图时 world 为新存档名称，可留空沿用 ZIP
// 名。
struct ResourceTarget {
  ResourceKind kind = ResourceKind::ResourcePack;
  QString world;
};

struct InstalledResource {
  ResourceTarget target;
  QString name;
  QString path;
  bool enabled = true;
  bool directory = false;
  QString archive; // 地图保留只读安装包，实际世界从不与共享资源库硬链接。
  QString libraryEntry;
  std::optional<FileIdentity> identity;
  qint64 size = 0;
  qint64 modified = 0;
  bool cacheOnly() const {
    return target.kind == ResourceKind::World && !directory &&
           !archive.isEmpty();
  }
};

struct ResourceInstall {
  QString path;
  bool needsDownload = false;
};

// 实例快照上的同步操作。目录扫描、内容校验、移动和归档解压放在工作线程。
class InstanceResources {
public:
  // 在持锁的工作线程复核已批准的目标。下载后和正式发布前重复调用。
  using WriteGuard = std::function<bool(const InstanceModLock::Ptr &)>;
  InstanceResources(QDir instance, ModLibrary library, WriteGuard guard = {})
      : game(std::move(instance)), library(std::move(library)),
        guard(std::move(guard)) {}

  static QString label(ResourceKind kind);
  static QStringList worlds(const QDir &game);
  static std::expected<QDir, QString> directory(const QDir &game,
                                                const ResourceTarget &target,
                                                bool enabled = true);
  const QDir &instance() const { return game; }
  std::expected<QList<InstalledResource>, QString>
  list(const ResourceTarget &target) const;
  // 在后台读取预览图标，按显示优先级返回文件内容，不解压到磁盘。
  [[nodiscard]] QList<QByteArray> icons(const InstalledResource &item) const;
  std::expected<ResourceInstall, QString>
  install(const ResourceTarget &target, const ModRef &ref, const ModFile &file,
          const QString &downloaded = {},
          InstanceModLock::Ptr reservation = {}) const;
  std::expected<ResourceInstall, QString>
  importLocal(const ResourceTarget &target, const QString &zipPath) const;
  enum class Action { Toggle, Remove };
  // 地图的 Remove 仅移除缓存 ZIP，存档及解压目录永不递归删除。
  std::expected<void, QString> change(const InstalledResource &item,
                                      Action action) const;

private:
  QDir game;
  ModLibrary library;
  WriteGuard guard;
};
