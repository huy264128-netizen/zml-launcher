#pragma once
#include <QColor>
#include <algorithm>
#include <cmath>

namespace LauncherColor {
inline QColor mix(QColor a, QColor b, float ratio) {
  return QColor::fromRgbF(std::lerp(a.redF(), b.redF(), ratio),
                          std::lerp(a.greenF(), b.greenF(), ratio),
                          std::lerp(a.blueF(), b.blueF(), ratio));
}

inline double luminance(const QColor &c) {
  const auto channel = [](double v) {
    return v <= 0.03928 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
  };
  return 0.2126 * channel(c.redF()) + 0.7152 * channel(c.greenF()) +
         0.0722 * channel(c.blueF());
}

inline double contrast(const QColor &a, const QColor &b) {
  const double la = luminance(a), lb = luminance(b);
  return (std::max(la, lb) + 0.05) / (std::min(la, lb) + 0.05);
}

inline QColor ensureContrast(QColor fg, const QColor &bg, const QColor &toward,
                             double minimum) {
  for (int step = 0; step < 16 && contrast(fg, bg) < minimum; ++step)
    fg = mix(fg, toward, 0.12f);
  return fg;
}
} // namespace LauncherColor
