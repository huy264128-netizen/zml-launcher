#pragma once

#include <QEvent>
#include <QPainter>
#include <QWidget>

namespace zml::render {

// The window shares a small wallpaper texture with frames and item delegates.
// An empty brush means the user wants the tint without the blur.
inline constexpr char cardBackdrop[] = "_zmlCardBackdrop";

inline constexpr char cardOpacity[] = "_zmlCardOpacity";
inline constexpr char liquidBackdrop[] = "_zmlLiquidBackdrop";

// Magnify the center slightly and bend the wallpaper more sharply at the rim.
// Only the narrow rim needs additional texture samples.
inline void paintLiquid(QPainter &p, QRectF rect, qreal radius, const QBrush &texture) {
    const auto center = rect.center();
    const auto lens = [&](qreal shift) {
        QTransform zoom;
        zoom.translate(center.x(), center.y());
        zoom.scale(1.025 + 2 * shift / rect.width(), 1.025 + 2 * shift / rect.height());
        zoom.translate(-center.x(), -center.y());
        auto brush = texture;
        brush.setTransform(texture.transform() * zoom);
        return brush;
    };
    const qreal half = qMin(rect.width(), rect.height()) / 2;
    if (half < 1) return;
    radius = qMin(radius, half);
    p.save();
    p.setPen(Qt::NoPen);
    p.setBrush(lens(0));
    p.drawRoundedRect(rect, radius, radius);
    p.setBrush(Qt::NoBrush);
    const int depth = qMin(8, int(half));
    for (int i = depth - 1; i >= 0; --i) {
        const qreal inset = i + .5;
        const qreal t = 1 - inset / depth;
        const qreal r = qMax(0., radius - inset);
        p.setPen(QPen(lens(depth * 1.5 * t * t), 1.1, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawRoundedRect(rect.adjusted(inset, inset, -inset, -inset), r, r);
    }
    QLinearGradient shine(rect.topLeft(), rect.bottomRight());
    shine.setColorAt(0, QColor(255,255,255,210));
    shine.setColorAt(.45, QColor(255,255,255,45));
    shine.setColorAt(.7, QColor(18,35,62,65));
    shine.setColorAt(1, QColor(255,255,255,165));
    p.setPen(QPen(shine, 1.5));
    p.drawRoundedRect(rect.adjusted(.75, .75, -.75, -.75), radius - .75, radius - .75);
    p.restore();
}

inline QColor cardTint(QColor color, bool hover = false, bool selected = false) {
    color.setAlpha(selected ? 230 : hover ? 211 : 183);
    return color;
}

inline bool paintBackdrop(QPainter &p, const QRectF &rect, int radius) {
    auto *widget = dynamic_cast<QWidget *>(p.device());
    if (!widget) return false;
    auto *window = widget->window();
    const auto value = window->property(cardBackdrop);
    if (!value.isValid()) return false;
    auto brush = value.value<QBrush>();
    if (brush.style() == Qt::NoBrush) return true;

    const auto offset = widget->mapTo(window, QPoint{});
    brush.setTransform(brush.transform() * QTransform::fromTranslate(-offset.x(), -offset.y()));
    p.save();
    const auto opacity = window->property(cardOpacity);
    if (opacity.isValid()) p.setOpacity(p.opacity() * opacity.toReal());
    p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    if (window->property(liquidBackdrop).toBool()) {
        paintLiquid(p, rect, radius, brush);
    } else {
        p.setPen(Qt::NoPen);
        p.setBrush(brush);
        p.drawRoundedRect(rect, radius, radius);
    }
    p.restore();
    return true;
}

} // namespace zml::render
