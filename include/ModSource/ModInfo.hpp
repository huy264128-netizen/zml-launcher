#pragma once

#include <QDateTime>
#include <QHash>
#include <QList>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <optional>

// 数据包属于选定的世界，地图本身是独立世界。整合包只导入为新实例。
enum class ResourceKind { Mod, ResourcePack, ShaderPack, DataPack, World, Modpack };

// 平台 ID 按原样保留。查询至少提供 projectId、releaseId 之一。
// 指定 releaseId 时精确定位发布版本，projectId 若同时存在则必须匹配。
struct ModRef {
  QString sourceId;
  QString projectId;
  QString releaseId;
};

// 搜索结果和详情共用项目摘要。ref 只包含来源和项目 ID。
struct ModSummary {
  ModRef ref;
  QString name;
  QString summary;
  QUrl projectUrl;
  QUrl iconUrl;
  ResourceKind kind = ResourceKind::Mod;
};

struct ModFile {
  QString fileName;
  qint64 size = -1;
  QHash<QString, QString> hashes; // 小写算法名到十六进制摘要，如 sha512。
  QList<QUrl> urls; // 同一文件的候选地址。为空时不能自动下载。
  bool primary = false;
};

struct ModDependency {
  enum class Kind { Required, Optional, Incompatible, Embedded, Unknown };
  Kind kind = Kind::Unknown;
  // 部分依赖只有文件名。缺少平台引用时保留线索，交给上层处理。
  std::optional<ModRef> target;
  QString fileName;
};

struct ModRelease {
  enum class Channel { Stable, Beta, Alpha, Unknown };
  QString releaseId; // 在所属来源内定位发布记录，不能用展示版本号替代。
  QString version;
  Channel channel = Channel::Unknown;
  QDateTime publishedAt; // 无效值表示来源未提供发布时间。
  QStringList minecraftVersions;
  QStringList loaders;
  QList<ModFile> files;
  // 仅含该版本声明的直接关系。nullopt 表示数据未知，空列表表示无声明。
  std::optional<QList<ModDependency>> dependencies;
};

// 单个项目的一页发布记录，或精确查询命中的一条发布记录。
struct ModInfo {
  ModSummary project;
  QString description;
  QList<ModRelease> releases;
  QString nextCursor; // 空表示已到最后一页。
};
