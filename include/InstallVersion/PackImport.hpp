#pragma once

#include "InstallVersion/Modpack.hpp"
#include "ModLibrary/InstanceMods.hpp"
#include "ModLibrary/ModLibrary.hpp"

// 导入与 Modrinth 更新分开。Modpack::unpack 保持其 .mrpack 契约。
// 以下方法在后台执行，单个导入仅由一个线程推进，下载由 GameInstaller 调度。
class PackImport {
public:
  std::shared_ptr<Modpack> pack;
  static std::expected<PackImport, QString> open(const QString &path,
                                                 const QDir &root);
  bool isCurseForge() const {
    return pack->updateManifest.value("source") == "curseforge";
  }
  bool needsApi(bool includeOptional) const {
    return !required.isEmpty() || (includeOptional && !optional.isEmpty());
  }
  qsizetype optionalCount() const { return optional.size(); }
  QString taskName() const {
    return isCurseForge() ? "CurseForge" : "Modrinth";
  }

  std::expected<void, QString> prepare(const ModLibrary &library,
                                       bool includeOptional,
                                       std::shared_ptr<std::atomic_bool> cancel = {});
  std::expected<void, QString> linkFiles(const ModLibrary &library,
                                         std::shared_ptr<std::atomic_bool> cancel = {});
  static std::expected<void, QString>
  recordOrigins(const QDir &instance, const QJsonObject &manifest,
                const InstanceModIndex &index, const ModLibrary &library);

private:
  struct Item {
    ModRef ref;
    ModFile file;
    QString folder;
    QString libraryEntry;
    QString downloadedPath;
  };
  QList<ModRef> required, optional;
  QList<Item> items;
};
