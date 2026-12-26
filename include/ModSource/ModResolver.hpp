#pragma once

#include "ModLibrary/InstanceMods.hpp"
#include "ModLibrary/ModHashIndex.hpp"
#include "ModLibrary/ModMetadata.hpp"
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
  // 分段预览不能代替文件校验。下载后需核对实际清单。
  std::optional<ModMetadata> preview;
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

// 界面只需发布标识和显示版本。实际文件和依赖始终由解析器重新确定。
struct ModProjectOptions {
  struct Version {
    QString id;
    QString label;
  };
  ModSummary project;
  QList<Version> versions;
  QSet<QString> optionalKeys;
  bool required = false;
};

struct ModInstallChoices {
  QSet<QString> optional;
  QHash<QString, QString> versions; // 来源:项目 → 发布 ID
  bool operator==(const ModInstallChoices &) const = default;
};

inline QString modProjectKey(const ModRef &ref) {
  return ref.sourceId + ':' + ref.projectId;
}

struct ModInstallPlan {
  QList<PlannedMod> files;
  QList<SkippedMod> skipped;
  QList<ModRemoval> removals;
  QHash<QString, QString> optionalProjects;
  QStringList unresolved;
  QStringList unverified;
  QHash<QString, ModProjectOptions> options;
};

using ModInfoLookup =
    std::function<std::expected<ModInfo, ModSourceError>(ModInfoQuery)>;

using ModMetadataLookup =
    std::function<std::optional<ModMetadata>(const ModFile &)>;

// 查找由调用方提供。此同步函数应在后台执行。
// 拓扑解算基于实例已记录的 modId 决定剔除已有可用模组、升级不兼容前置，
// 并在主模组或前置升级时维护待删除的旧文件列表。
[[nodiscard]] ModInstallPlan
resolveMods(const ModRef &root, const ModFilter &filter, const QDir &target,
            const ModHashIndex &index, const QSet<QString> &selectedOptional,
            const ModInfoLookup &lookup,
            const InstanceModIndex &installedMods = {},
            const QHash<QString, QString> &selectedVersions = {},
            const ModMetadataLookup &metadata = {});
