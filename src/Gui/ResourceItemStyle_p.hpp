#pragma once
#include "Gui/ThemeColors.hpp"
#include "../Render/CardBackdrop_p.hpp"

#include "ModSource/ModInfo.hpp"
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <cmath>

namespace ResourceItemStyle {
inline constexpr int iconSize = 44;

inline QColor mixColor(const QColor &a, const QColor &b, qreal ratio) {
  return QColor::fromRgbF(std::lerp(a.redF(), b.redF(), ratio),
                          std::lerp(a.greenF(), b.greenF(), ratio),
                          std::lerp(a.blueF(), b.blueF(), ratio));
}

inline QColor drawPanel(QPainter &p, const QRect &rect, const QPalette &palette,
                        bool selected, bool hover, bool focus = false) {
  const auto base = palette.base().color();
  const auto ink = palette.text().color();
  const auto accent = palette.highlight().color();
  const bool dark = base.lightness() < ink.lightness();
  const auto *theme = ThemeColors::current();
  const auto border = theme ? (selected || focus ? theme->focus
                               : hover ? theme->lineStrong : theme->line)
                            : selected || focus ? accent : mixColor(base, ink, hover ? 0.26 : 0.13);
  const auto fill = theme ? (selected ? theme->selection
                              : hover ? theme->instanceHover : theme->instanceCard)
                   : selected ? mixColor(base, accent, dark ? 0.25 : 0.09)
                             : mixColor(base, ink, hover ? 0.055 : 0.015);
  p.setRenderHint(QPainter::Antialiasing);
  p.setPen(QPen(border, focus ? 2 : 1));
  // 选中行使用与 selectionText 配对的主题原色，避免壁纸改变对比度。
  p.setBrush(!(theme && selected) && zml::render::paintBackdrop(p, rect, 10)
                 ? zml::render::cardTint(fill, hover, selected) : fill);
  p.drawRoundedRect(QRectF(rect), 10, 10);
  return fill;
}

// 同一类资源在下载页和本地列表使用相同的缺省图标。
inline void drawFallback(QPainter &p, const QRect &rect, ResourceKind kind,
                         const QPalette &palette) {
  const auto *theme = ThemeColors::current();
  const bool angular = theme && theme->iconStyle == ThemeColors::IconStyle::Angular;
  p.save();
  p.setRenderHint(QPainter::Antialiasing);
  p.translate(rect.topLeft());
  p.scale(rect.width() / 32., rect.height() / 32.);
  p.setPen(Qt::NoPen);
  p.setBrush(theme ? theme->badge : palette.alternateBase().color());
  p.drawRoundedRect(QRectF(0, 0, 32, 32), 6, 6);
  p.setPen(QPen(theme ? theme->badgeText : palette.text().color(), 1.8,
                Qt::SolidLine, angular ? Qt::SquareCap : Qt::RoundCap,
                angular ? Qt::BevelJoin : Qt::RoundJoin));
  p.setBrush(Qt::NoBrush);
  QPainterPath path;
  switch (kind) {
  case ResourceKind::Mod:
    path.moveTo(8, 10);
    path.lineTo(13, 10);
    path.cubicTo(11, 4, 21, 4, 19, 10);
    path.lineTo(23, 10);
    path.lineTo(23, 14);
    path.cubicTo(29, 12, 29, 22, 23, 20);
    path.lineTo(23, 24);
    path.lineTo(8, 24);
    path.lineTo(8, 20);
    path.cubicTo(14, 22, 14, 12, 8, 14);
    path.closeSubpath();
    p.drawPath(path);
    break;
  case ResourceKind::ResourcePack:
    p.drawRoundedRect(QRectF(7, 8, 18, 16), 2, 2);
    p.drawEllipse(QPointF(12, 13), 1.5, 1.5);
    p.drawPolyline(QPolygonF{{8, 22}, {13, 17}, {16, 20}, {21, 15}, {25, 19}});
    break;
  case ResourceKind::ShaderPack:
    p.drawEllipse(QPointF(16, 16), 5, 5);
    p.translate(16, 16);
    for (int i = 0; i < 8; ++i) {
      p.drawLine(0, 8, 0, 10);
      p.rotate(45);
    }
    break;
  case ResourceKind::DataPack:
    p.drawEllipse(QRectF(8, 7, 16, 6));
    for (int y : {16, 22})
      p.drawArc(QRectF(8, y - 3, 16, 6), 180 * 16, 180 * 16);
    p.drawLine(8, 10, 8, 22);
    p.drawLine(24, 10, 24, 22);
    break;
  case ResourceKind::World:
    p.drawPolygon(QPolygonF{{7, 10}, {13, 7}, {19, 10}, {25, 7},
                            {25, 22}, {19, 25}, {13, 22}, {7, 25}});
    p.drawLine(13, 7, 13, 22);
    p.drawLine(19, 10, 19, 25);
    break;
  case ResourceKind::Modpack:
    p.drawPolygon(QPolygonF{{6, 12}, {16, 7}, {26, 12}, {16, 17}});
    for (int y : {16, 20})
      p.drawPolyline(QPolygonF{{6, qreal(y)}, {16, qreal(y + 5)}, {26, qreal(y)}});
    break;
  }
  p.restore();
}
} // namespace ResourceItemStyle
