#pragma once

#include <QColor>
#include <QPalette>
#include <array>
#include <utility>

// colors.version = 1。声明、校验和 QSS 解析共用清单。字段只有在整包通过校验后才会生效。
#define ZML_THEME_COLORS(X) \
    X(canvas) X(surface) X(input) X(ink) X(secondary) X(disabledInk) X(placeholder) X(line) X(lineStrong) X(subtle) X(subtleHover) X(subtlePressed) \
    X(accent) X(accentHover) X(accentPressed) X(onAccent) X(accentText) X(tint) X(tintStrong) X(focus) X(selection) X(selectionText) X(highlight) X(highlightedText) \
    X(button) X(buttonHover) X(buttonPressed) X(buttonChecked) X(buttonDisabled) X(buttonText) X(icon) X(iconSelected) X(iconDisabled) X(switchOff) X(switchThumb) \
    X(success) X(successTint) X(successText) X(warning) X(warningTint) X(warningText) X(danger) X(dangerHover) X(dangerPressed) X(onDanger) X(dangerTint) X(dangerText) \
    X(progressTrack) X(progressFill) X(progressText) X(progressBar) X(scrollHandle) X(scrollHover) X(scrollPressed) \
    X(menu) X(menuText) X(menuSelection) X(menuSelectionText) X(tooltip) X(tooltipText) \
    X(light) X(midlight) X(dark) X(mid) X(shadow) X(brightText) X(link) X(linkVisited) X(alternateBase) \
    X(chatAssistant) X(chatUser) X(chatNotice) X(chatSpeaker) X(composer) X(instanceCard) X(instanceHover) X(instanceSelected) X(downloadCard) X(downloadStatus) X(downloadStatusText) X(badge) X(badgeText) \
    X(graphBorder) X(graphGrid) X(graphAxis) X(graphLabel) X(graphCommitted) X(graphCrosshair) X(graphUsed) \
    X(logTrace) X(logDebug) X(logInfo) X(logWarn) X(logError) X(logFatal) X(logMatch) X(logMatchText) \
    X(ansiBlack) X(ansiRed) X(ansiGreen) X(ansiYellow) X(ansiBlue) X(ansiMagenta) X(ansiCyan) X(ansiWhite) X(ansiBrightBlack) X(ansiBrightRed) X(ansiBrightGreen) X(ansiBrightYellow) X(ansiBrightBlue) X(ansiBrightMagenta) X(ansiBrightCyan) X(ansiBrightWhite)

struct ThemeColors {
  // 随配色一起预览和切换。iconStyle 位于清单顶层，不属于 colors 的 RGB 角色。
  enum class IconStyle { Rounded, Angular };
  IconStyle iconStyle = IconStyle::Rounded;

#define ZML_COLOR_FIELD(name) QColor name;
  ZML_THEME_COLORS(ZML_COLOR_FIELD)
#undef ZML_COLOR_FIELD

  static constexpr auto fields() {
    using Field = std::pair<const char *, QColor ThemeColors::*>;
#define ZML_COLOR_PAIR(name) Field{#name, &ThemeColors::name},
    return std::array{ZML_THEME_COLORS(ZML_COLOR_PAIR)};
#undef ZML_COLOR_PAIR
  }
  bool operator==(const ThemeColors &) const = default;

  QPalette palette() const {
    QPalette result;
    // 除了占位用的 NoRole，所有组的所有 Qt 角色都来自清单。
    result.setColor(QPalette::WindowText, ink);
    result.setColor(QPalette::Button, button);
    result.setColor(QPalette::Light, light);
    result.setColor(QPalette::Midlight, midlight);
    result.setColor(QPalette::Dark, dark);
    result.setColor(QPalette::Mid, mid);
    result.setColor(QPalette::Text, ink);
    result.setColor(QPalette::BrightText, brightText);
    result.setColor(QPalette::ButtonText, buttonText);
    result.setColor(QPalette::Base, input);
    result.setColor(QPalette::Window, canvas);
    result.setColor(QPalette::Shadow, shadow);
    result.setColor(QPalette::Highlight, highlight);
    result.setColor(QPalette::HighlightedText, highlightedText);
    result.setColor(QPalette::Link, link);
    result.setColor(QPalette::LinkVisited, linkVisited);
    result.setColor(QPalette::AlternateBase, alternateBase);
    result.setColor(QPalette::ToolTipBase, tooltip);
    result.setColor(QPalette::ToolTipText, tooltipText);
    result.setColor(QPalette::PlaceholderText, placeholder);
    result.setColor(QPalette::Accent, accent);
    for (const auto role : {QPalette::WindowText, QPalette::ButtonText, QPalette::Text,
                            QPalette::PlaceholderText, QPalette::HighlightedText})
      result.setColor(QPalette::Disabled, role, disabledInk);
    result.setColor(QPalette::Disabled, QPalette::Button, buttonDisabled);
    result.setColor(QPalette::Disabled, QPalette::Highlight, subtle);
    return result;
  }

  // 无控件宿主的 QIconEngine 和代理在绘制时也能读取已应用配色。
  // 主窗口拥有配色的生命周期，预览始终使用局部 palette，不会注册为全局主题。
  static const ThemeColors *current() { return active; }

private:
  friend class MainWindow;
  inline static const ThemeColors *active = nullptr;
};
#undef ZML_THEME_COLORS
