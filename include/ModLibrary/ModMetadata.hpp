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
// 文件无法打开、非 ZIP 或不包含已知模组清单时返回错误。
[[nodiscard]] std::expected<ModMetadata, QString>
readModMetadata(const QString &jarPath);
