#pragma once

#include <QDir>
#include <expected>

namespace LauncherTheme {
using Result = std::expected<QString, QString>;
QStringList installed(const QDir &profile);
Result install(const QDir &profile, const QString &source);
// 空名称返回空样式。非空时只读取已安装的主题。
Result style(const QDir &profile, const QString &name);
} // namespace LauncherTheme
