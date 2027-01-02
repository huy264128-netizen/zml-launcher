#pragma once

#include "../Render/CardBackdrop_p.hpp"
#include "Gui/ThemeColors.hpp"

namespace zml::render {

// QSS paints styled backgrounds before the paint event. Keep those transparent
// and composite the tint here so it always sits above the blurred wallpaper.
class CardGlass final : public QObject {
public:
    explicit CardGlass(QWidget *frame, int radius = 12) : QObject(frame), radius(radius) {
        frame->installEventFilter(this);
    }

private:
    bool eventFilter(QObject *frame, QEvent *event) override {
        if (event->type() == QEvent::Paint) {
            auto *widget = static_cast<QWidget *>(frame);
            QPainter painter(widget);
            if (paintBackdrop(painter, widget->rect(), radius)) {
                const auto *theme = ThemeColors::current();
                const auto color = !theme ? widget->window()->palette().base().color()
                                   : widget->objectName() == "downloadTaskCard" ? theme->downloadCard
                                                                               : theme->surface;
                painter.setRenderHint(QPainter::Antialiasing);
                painter.setPen(Qt::NoPen);
                painter.setBrush(cardTint(color));
                painter.drawRoundedRect(widget->rect(), radius, radius);
            }
        }
        return false;
    }
    int radius;
};

} // namespace zml::render
