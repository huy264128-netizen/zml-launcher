#pragma once

#include <QPainter>
#include <QPalette>
#include <cmath>

namespace ResourceItemStyle {
inline constexpr int iconSize = 44;

inline QColor mixColor(const QColor &a, const QColor &b, qreal ratio) {
  return QColor::fromRgbF(std::lerp(a.redF(), b.redF(), ratio),
                          std::lerp(a.greenF(), b.greenF(), ratio),
                          std::lerp(a.blueF(), b.blueF(), ratio));
}

inline QString loaderName(const QString &loader, const QString &fallback) {
  if (loader == "fabric")
    return QStringLiteral("Fabric");
  if (loader == "quilt")
    return QStringLiteral("Quilt");
  if (loader == "neoforge")
    return QStringLiteral("NeoForge");
  if (loader == "forge")
    return QStringLiteral("Forge");
  return fallback;
}

// 本地卡片和下载页共用首字图标，绘制时无需联网或读取 JAR。
inline void drawInitial(QPainter &painter, const QRect &rect,
                        const QString &name, const QString &fallback,
                        const QPalette &palette, QFont font) {
  const uint hash = qHash(name.isEmpty() ? fallback : name);
  const int hue = static_cast<int>(hash % 360);
  const bool dark =
      palette.base().color().lightness() < palette.text().color().lightness();
  QString glyph;
  for (const QChar ch : name) {
    if (ch.isLetterOrNumber()) {
      glyph = ch.toUpper();
      break;
    }
  }
  if (glyph.isEmpty())
    glyph = fallback.left(1);

  painter.save();
  painter.setRenderHint(QPainter::Antialiasing);
  painter.setPen(Qt::NoPen);
  painter.setBrush(QColor::fromHsl(hue, dark ? 95 : 110, dark ? 72 : 215));
  const qreal radius = rect.width() * 0.1875;
  painter.drawRoundedRect(QRectF(rect), radius, radius);
  font.setPixelSize(qRound(rect.height() * 0.4375));
  font.setWeight(QFont::Bold);
  painter.setFont(font);
  painter.setPen(QColor::fromHsl(hue, dark ? 140 : 150, dark ? 225 : 70));
  painter.drawText(rect, Qt::AlignCenter, glyph);
  painter.restore();
}
} // namespace ResourceItemStyle
