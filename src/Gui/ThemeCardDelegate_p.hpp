#pragma once

#include "Gui/ThemeColors.hpp"
#include "../Render/CardBackdrop_p.hpp"
#include <QPainter>
#include <QStyledItemDelegate>
#include <QWidget>

// 仍由 QListWidget 管理选择、滚动和键盘焦点，绘制时按实际宽度截断长字段。
class ThemeCardDelegate final : public QStyledItemDelegate {
public:
  using QStyledItemDelegate::QStyledItemDelegate;
  enum Role { Key = Qt::UserRole, Byline, Active, Heading };

  QSize sizeHint(const QStyleOptionViewItem &option,
                 const QModelIndex &index) const override {
    const int line = option.fontMetrics.height();
    return {1, index.data(Heading).toBool() ? line + 16 : 3 * line + 39};
  }

  void paint(QPainter *p, const QStyleOptionViewItem &option,
             const QModelIndex &index) const override {
    p->save();
    p->setRenderHint(QPainter::Antialiasing);
    // 目录和操作按钮始终跟随已应用配色。候选只属于右侧预览控件。
    const auto *theme = ThemeColors::current();
    const auto palette =
        option.widget ? option.widget->window()->palette() : option.palette;
    const auto ink = theme ? theme->ink : palette.text().color();
    auto secondary = theme ? theme->secondary : ink;
    if (!theme)
      secondary.setAlphaF(0.74);
    const auto accent = theme ? theme->accent : palette.highlight().color();
    const auto title = index.data().toString();
    auto font = option.font;
    font.setWeight(QFont::DemiBold);
    p->setFont(font);
    if (index.data(Heading).toBool()) {
      p->setPen(Qt::NoPen);
      const auto heading = option.rect.adjusted(3, 1, -3, -1);
      const auto color = theme ? theme->surface : palette.base().color();
      p->setBrush(zml::render::paintBackdrop(*p, heading, 7) ? zml::render::cardTint(color) : color);
      p->drawRoundedRect(heading, 7, 7);
      p->setPen(secondary);
      p->drawText(option.rect.adjusted(8, 3, -8, 0),
                  Qt::AlignLeft | Qt::AlignVCenter, title);
      p->restore();
      return;
    }
    const auto r = option.rect.adjusted(4, 5, -4, -5);
    const bool selected = option.state.testFlag(QStyle::State_Selected);
    const bool hover = option.state.testFlag(QStyle::State_MouseOver);
    const bool focused = option.state.testFlag(QStyle::State_HasFocus);
    const auto textColor = selected && theme ? theme->selectionText : ink;
    auto fill = accent;
    fill.setAlphaF(selected ? 0.11 : hover ? 0.05 : 0.);
    auto border = ink;
    border.setAlphaF(0.14);
    if (theme) {
      fill = selected ? theme->selection
             : hover  ? theme->subtleHover
                      : theme->surface;
      border = hover ? theme->lineStrong : theme->line;
    }
    if (selected || focused)
      border = theme && focused ? theme->focus : accent;
    const bool glass = zml::render::paintBackdrop(*p, r, 10);
    // Keep the selected swatch faithful to the theme on every wallpaper.
    if (glass && theme && !selected) fill = zml::render::cardTint(fill, hover);
    if (!theme) {
      p->setPen(Qt::NoPen);
      p->setBrush(glass ? zml::render::cardTint(palette.base().color(), hover, selected)
                        : palette.base().color());
      p->drawRoundedRect(r, 10, 10);
    }
    p->setPen(QPen(border, focused ? 2.5 : selected ? 1.75 : 1));
    p->setBrush(fill);
    p->drawRoundedRect(r, 10, 10);
    const int side = qBound(32, option.fontMetrics.height() * 2, 48);
    const QRect icon(r.left() + 16, r.center().y() - side / 2, side, side);
    qvariant_cast<QIcon>(index.data(Qt::DecorationRole)).paint(p, icon);

    const int line = option.fontMetrics.height() + 3;
    const int x = icon.right() + 12;
    const int width = qMax(0, r.right() - x - 16);
    QRect row(x, r.center().y() - line * 3 / 2, width, line);
    auto heading = row;
    if (selected) {
      const QPointF center(row.right() - 9, row.center().y());
      p->setPen(Qt::NoPen);
      p->setBrush(accent);
      p->drawEllipse(center, 9, 9);
      p->setPen(
          QPen(theme ? theme->onAccent : palette.highlightedText().color(), 1.8,
               Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
      p->drawPolyline(QPolygonF{center + QPointF(-4, 0),
                                center + QPointF(-1, 3),
                                center + QPointF(4, -3)});
      heading.adjust(0, 0, -25, 0);
    }
    const auto draw = [p](QRect rect, const QString &text,
                          const QColor &color) {
      if (rect.width() <= 0)
        return;
      p->setPen(color);
      p->drawText(
          rect, Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine,
          p->fontMetrics().elidedText(text, Qt::ElideRight, rect.width()));
    };
    const auto active = index.data(Active).toString();
    if (!active.isEmpty()) {
      const int size = p->fontMetrics().horizontalAdvance(active) + 16;
      auto tag = heading.adjusted(heading.width() - size, 0, 0, 0);
      if (theme) {
        p->setBrush(theme->successTint);
        p->setPen(Qt::NoPen);
        p->drawRoundedRect(tag, 6, 6);
      }
      draw(tag.adjusted(8, 0, -6, 0), active, theme ? theme->successText : ink);
      heading.adjust(0, 0, -size - 8, 0);
    }
    draw(heading, title, textColor);
    p->setFont(option.font);
    row.translate(0, line);
    draw(row, index.data(Qt::AccessibleDescriptionRole).toString(), textColor);
    row.translate(0, line);
    draw(row, index.data(Byline).toString(),
         selected && theme ? textColor : secondary);
    p->restore();
  }
};
