#pragma once

#include "Gui/ThemeColors.hpp"
#include <QDir>
#include <QGuiApplication>
#include <QImage>
#include <expected>
#include <optional>

namespace LauncherTheme {
using Result = std::expected<QString, QString>;
inline const QString nativeKey = QStringLiteral("builtin:zml.native");
inline const QString lightKey = QStringLiteral("default:light");
inline const QString darkKey = QStringLiteral("default:dark");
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
  bool overridesPalette() const { return colors || key == lightKey || key == darkKey; }
  QPalette palette() const;
  bool operator==(const Theme &) const = default;
};

inline QPalette Theme::palette() const {
  if (colors)
    return colors->palette();
  if (!overridesPalette())
    return QGuiApplication::palette();

  // 固定明暗只替换默认样式的输入色板，保留原有的控件层次和透明度。
  const bool dark = key == darkKey;
  const QColor window(dark ? "#252a33" : "#f3f5f9");
  const QColor base(dark ? "#191e26" : "#ffffff");
  const QColor ink(dark ? "#edf1f7" : "#1b2432");
  const QColor muted(dark ? "#a2acbb" : "#636e7f");
  const QColor accent(dark ? "#85baff" : "#2463b6");
  QPalette p(window, window);
  p.setColor(QPalette::Base, base);
  p.setColor(QPalette::AlternateBase, window);
  p.setColor(QPalette::ToolTipBase, window);
  for (auto role : {QPalette::Text, QPalette::WindowText, QPalette::ButtonText, QPalette::ToolTipText}) {
    p.setColor(role, ink);
    p.setColor(QPalette::Disabled, role, muted);
  }
  p.setColor(QPalette::PlaceholderText, muted);
  p.setColor(QPalette::Accent, accent);
  p.setColor(QPalette::Highlight, accent);
  p.setColor(QPalette::HighlightedText, dark ? base : QColor(Qt::white));
  p.setColor(QPalette::Link, accent);
  p.setColor(QPalette::LinkVisited, QColor(dark ? "#ccaaff" : "#7040a0"));
  return p;
}

QStringList builtIn();
QStringList installed(const QDir &profile);
Result install(const QDir &profile, const QString &source);
// 应用和预览复用同一条校验路径，不接受任意文件路径。
std::expected<Theme, QString> load(const QDir &profile, const QString &key);
Result style(const QDir &profile, const QString &name);
} // namespace LauncherTheme
