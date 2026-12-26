#pragma once

#include <QByteArray>
#include <QHash>
#include <QString>
#include <QStringList>
#include <expected>

struct ModRelation {
  QString id;
  QString kind; // required / optional / incompatible / unknown
  QString versionRange;
  bool warningOnly = false;
  bool operator==(const ModRelation &) const = default;
};

struct ModMetadata {
  QStringList modIds;
  QString loader;
  QString displayName;
  QString version;
  // 顶层清单中的直接关系线索。不会展开内嵌 JAR 或判定版本范围是否满足。
  QList<ModRelation> relations;
  // 清单声明的 JAR 内部图标路径，按显示优先级排列。
  QStringList iconPaths;

  [[nodiscard]] bool sameConstraints(const ModMetadata &other) const {
    return modIds == other.modIds && version == other.version &&
           loader == other.loader && relations == other.relations;
  }
};

// 规范化单个 modId（去除首尾空白并转小写）；空值或内置伪 ID 返回空字符串。
[[nodiscard]] QString normalizeModId(const QString &id);

// 从单个 JAR（ZIP）读取顶层模组清单中的 modId 与基础元信息。
// allowUnknown 允许无已知清单的有效 JAR，仍拒绝损坏的归档。
[[nodiscard]] std::expected<ModMetadata, QString>
readModMetadata(const QString &jarPath, bool allowUnknown = false);

// 已解压的顶层清单与本地 JAR 走同一解析逻辑。
[[nodiscard]] ModMetadata
parseModManifests(const QHash<QString, QByteArray> &manifests);

// 只读取 JAR 内的候选图标，不解压到磁盘。返回值按优先级排序，供界面依次尝试解码。
[[nodiscard]] QList<QByteArray> readModIcons(const QString &jarPath);
