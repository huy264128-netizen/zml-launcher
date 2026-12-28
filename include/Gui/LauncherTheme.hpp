#pragma once

#include "Gui/ThemeColors.hpp"
#include <QDir>
#include <QImage>
#include <expected>
#include <optional>

namespace LauncherTheme {
using Result = std::expected<QString, QString>;
inline const QString nativeKey = QStringLiteral("builtin:zml.native");
enum class Source { Default, BuiltIn, Imported };
struct Theme {
  QString key; // 持久化选择，空值代表跟随系统的默认主题。
  Source source = Source::Default;
  QString id, name, description, author, version;
  QImage logo;
  QString sheet;
  std::optional<ThemeColors> colors;
  // 默认主题也没有附加样式，只有「系统原生」跳过启动器的基础 QSS。
  bool isNative() const { return key == nativeKey; }
  bool operator==(const Theme &) const = default;
};
QStringList builtIn();
QStringList installed(const QDir &profile);
Result install(const QDir &profile, const QString &source);
// 应用和预览复用同一条校验路径，不接受任意文件路径。
std::expected<Theme, QString> load(const QDir &profile, const QString &key);
Result style(const QDir &profile, const QString &name);
} // namespace LauncherTheme
