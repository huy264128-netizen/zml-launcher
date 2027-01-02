#pragma once

#include <QImage>
#include <QWidget>

namespace zml::test {
inline QColor fieldFill(const QPalette &palette) {
    auto color = palette.base().color();
    color.setAlpha(156);
    return color;
}

// Qt may clear the Base brush on scroll areas with a translucent QSS background.
// Sample the frame without its viewport, rows or child widgets.
inline bool hasFieldFill(QWidget *widget, const QPalette &palette) {
    if (widget->width() <= 20 || widget->height() <= 0) return false;
    QImage image(widget->size(), QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    widget->render(&image, {}, {}, {});
    return image.pixel(10, image.height() / 2) == qPremultiply(fieldFill(palette).rgba());
}
} // namespace zml::test
