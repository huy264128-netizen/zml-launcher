#pragma once

#include <QString>
#include <QStringList>
#include <expected>

struct ModMetadata {
  QStringList modIds;
  QString loader;
  QString displayName;
  QString version;
};

// 规范化单个 modId（去除首尾空白并转小写）；空值或内置伪 ID 返回空字符串。
[[nodiscard]] QString normalizeModId(const QString &id);

// 从单个 JAR（ZIP）读取顶层模组清单中的 modId 与基础元信息。
// allowUnknown 允许无已知清单的有效 JAR，仍拒绝损坏的归档。
[[nodiscard]] std::expected<ModMetadata, QString>
readModMetadata(const QString &jarPath, bool allowUnknown = false);
