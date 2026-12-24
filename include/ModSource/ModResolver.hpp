#pragma once

#include "ModLibrary/InstanceMods.hpp"
#include "ModLibrary/ModHashIndex.hpp"
#include "ModSource/ModSource.hpp"
#include <QSet>
#include <functional>

struct PlannedMod {
  ModRef ref;
  QString title;
  ModFile file;
  QString version;
  bool isRoot = false;
  bool pinnedVersion = false;
  QStringList modIds;
  QString existingVersion;
  QString existingFileName;
  // 只有兼容发布的内容哈希吻合时才能复用禁用文件。
  std::optional<InstalledModRecord> enable;
  QString disabledAlternative;
};

struct SkippedMod {
  ModRef ref;
  QString title;
  QString fileName;
  QStringList modIds;
  QString existingVersion;
  QString existingFileName;
  QString reason;
};

struct ModRemoval {
  QString fileName;
  QString libraryEntry;
  QString version;
  QStringList modIds;
  QString reason;
  InstalledModRecord snapshot;
};

struct ModInstallPlan {
  QList<PlannedMod> files;
  QList<SkippedMod> skipped;
  QList<ModRemoval> removals;
  QHash<QString, QString> optionalProjects;
  QStringList unresolved;
};

using ModInfoLookup =
    std::function<std::expected<ModInfo, ModSourceError>(ModInfoQuery)>;

// 查找由调用方提供。此同步函数应在后台执行。
// 拓扑解算基于实例已记录的 modId 决定剔除已有可用模组、升级不兼容前置，
// 并在主模组或前置升级时维护待删除的旧文件列表。
[[nodiscard]] ModInstallPlan
resolveMods(const ModRef &root, const ModFilter &filter, const QDir &target,
            const ModHashIndex &index, const QSet<QString> &selectedOptional,
            const ModInfoLookup &lookup,
            const InstanceModIndex &installedMods = {});
