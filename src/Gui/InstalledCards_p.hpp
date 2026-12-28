#pragma once

#include "LauncherIcon_p.hpp"
#include "LauncherSpacing_p.hpp"
#include "ResourceItemStyle_p.hpp"
#include <QComboBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QMouseEvent>
#include <QPainterPath>
#include <QPushButton>
#include <QStyledItemDelegate>
#include <QTableView>
#include <QToolButton>
#include <algorithm>
#include <functional>

namespace InstalledCards {
inline QColor drawPanel(QPainter &p, const QRect &rect, const QPalette &palette,
                        bool selected, bool hover, bool focus = false) {
  using ResourceItemStyle::mixColor;
  const auto base = palette.base().color();
  const auto ink = palette.text().color();
  const auto accent = palette.highlight().color();
  const bool dark = base.lightness() < ink.lightness();
  const auto *theme = ThemeColors::current();
  const auto border = theme ? (selected || focus ? theme->focus
                               : hover ? theme->lineStrong : theme->line)
                            : selected || focus ? accent : mixColor(base, ink, hover ? 0.26 : 0.13);
  const auto fill = theme ? (selected ? theme->instanceSelected
                              : hover ? theme->instanceHover : theme->instanceCard)
                   : selected ? mixColor(base, accent, dark ? 0.25 : 0.09)
                             : mixColor(base, ink, hover ? 0.055 : 0.015);
  p.setRenderHint(QPainter::Antialiasing);
  p.setPen(QPen(border, focus ? 2 : 1));
  p.setBrush(fill);
  p.drawRoundedRect(QRectF(rect), 10, 10);
  return fill;
}

inline void drawIcon(QPainter &p, const QRect &rect, const QImage &image,
                     Qt::TransformationMode mode = Qt::SmoothTransformation) {
  p.save();
  QPainterPath clip;
  clip.addRoundedRect(rect, 8, 8);
  p.setClipPath(clip, Qt::IntersectClip);
  p.setRenderHint(QPainter::SmoothPixmapTransform, mode == Qt::SmoothTransformation);
  QRect target(QPoint(), image.size().scaled(rect.size(), Qt::KeepAspectRatio));
  target.moveCenter(rect.center());
  p.drawImage(target, image);
  p.restore();
}

struct Content {
  QImage image;
  QString badge;
  QString summary;
  QString fallback;
  bool warning = false;
};

inline QRect switchArea(const QRect &row, const QFontMetrics &metrics) {
  const int width =
      std::max(50, metrics.horizontalAdvance(QCoreApplication::translate(
                       "InstalledModsModel", "已禁用")) +
                       4);
  const int height = 22 + metrics.height();
  return {row.right() - width - 11, row.center().y() - height / 2 + 1, width,
          height};
}

class Delegate final : public QStyledItemDelegate {
public:
  using Describe = std::function<Content(const QModelIndex &)>;
  using Toggle = std::function<void(const QModelIndex &)>;
  Delegate(QTableView *table, int nameColumn, int stateColumn,
           Describe describe, Toggle toggle)
      : QStyledItemDelegate(table), table(table), stateColumn(stateColumn),
        describe(std::move(describe)), toggleRow(std::move(toggle)) {
    table->setItemDelegate(this);
    table->setShowGrid(false);
    table->setWordWrap(false);
    table->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    table->setMouseTracking(true);
    table->verticalHeader()->hide();
    table->horizontalHeader()->hide();
    updateHeight();
    for (int i = 0; i < table->model()->columnCount(); ++i)
      table->setColumnHidden(i, i != nameColumn);
    table->horizontalHeader()->setSectionResizeMode(nameColumn,
                                                    QHeaderView::Stretch);
    table->installEventFilter(this);
    table->viewport()->installEventFilter(this);
  }

  void paint(QPainter *p, const QStyleOptionViewItem &opt,
             const QModelIndex &index) const override {
    using ResourceItemStyle::iconSize;
    using ResourceItemStyle::mixColor;
    const auto &palette = opt.palette;
    const auto base = palette.base().color();
    const auto ink = palette.text().color();
    const auto *theme = ThemeColors::current();
    const auto accent = theme ? theme->accent : palette.highlight().color();
    const bool dark = base.lightness() < ink.lightness();
    const bool selected = opt.state & QStyle::State_Selected;
    const bool hover = opt.state & QStyle::State_MouseOver;
    const bool focus = opt.state & QStyle::State_HasFocus;
    const auto content = describe(index);
    const bool warning = content.warning;
    const auto state = index.siblingAtColumn(stateColumn);
    const auto checked = state.data(Qt::CheckStateRole);
    const bool enabled = checked.toInt() == Qt::Checked;
    const bool editable = (opt.state & QStyle::State_Enabled) &&
                          (state.flags() & Qt::ItemIsUserCheckable);
    const auto muted = theme ? (selected ? theme->selectionText : theme->secondary)
                             : mixColor(base, ink, dark ? 0.70 : 0.64);
    p->save();
    p->fillRect(opt.rect, base);
    const QRect card = opt.rect.adjusted(1, 4, -1, -4);
    const auto fill = drawPanel(*p, card, palette, selected, hover, focus);

    const QString name = index.data().toString();
    const QRect icon(card.left() + LauncherSpacing::card.left(),
                     card.center().y() - iconSize / 2 + 1, iconSize, iconSize);
    const auto &image = content.image;
    if (image.isNull()) {
      ResourceItemStyle::drawInitial(*p, icon, name, content.fallback, palette,
                                     opt.font);
    } else {
      drawIcon(*p, icon, image);
    }

    QFont small = opt.font;
    if (small.pointSizeF() > 0)
      small.setPointSizeF(std::max(8.5, small.pointSizeF() - 1));
    const QFontMetrics fm(small);
    QFont title = opt.font;
    title.setWeight(QFont::DemiBold);
    const QFontMetrics titleFm(title);
    const auto toggle = switchArea(opt.rect, opt.fontMetrics);
    const int left = icon.right() + 13;
    const int width = std::max(
        0, (checked.isValid() ? toggle.left() : card.right()) - left - 10);
    const int top = card.center().y() - titleFm.height() - 2;
    const int middle = top + titleFm.height() / 2;

    const auto label = fm.elidedText(content.badge, Qt::ElideRight, width / 3);
    const int badgeWidth =
        label.isEmpty() ? 0 : fm.horizontalAdvance(label) + 18;
    const int titleWidth =
        std::max(0, width - (badgeWidth ? badgeWidth + 8 : 0));
    const QString text = titleFm.elidedText(name, Qt::ElideRight, titleWidth);
    p->setFont(title);
    p->setPen(theme && selected ? theme->selectionText : ink);
    p->drawText(QRect(left, top, titleWidth, titleFm.height()),
                Qt::AlignVCenter | Qt::AlignLeft, text);
    p->setFont(small);
    if (badgeWidth) {
      const QRect tag(left + titleFm.horizontalAdvance(text) + 8,
                      middle - fm.height() / 2 - 3, badgeWidth,
                      fm.height() + 6);
      const auto amber = dark ? QColor("#ffc666") : QColor("#945000");
      p->setPen(Qt::NoPen);
      p->setBrush(theme ? (warning ? theme->warningTint : theme->badge)
                  : warning ? mixColor(fill, amber, 0.14)
                          : mixColor(fill, ink, 0.07));
      p->drawRoundedRect(tag, 5, 5);
      p->setPen(theme ? (warning ? theme->warningText : theme->badgeText)
                     : warning ? amber : muted);
      p->drawText(tag, Qt::AlignCenter, label);
    }

    p->setPen(muted);
    p->drawText(QRect(left, card.center().y() + 4, width, fm.height()),
                Qt::AlignLeft | Qt::AlignVCenter,
                fm.elidedText(content.summary, Qt::ElideMiddle, width));

    if (!checked.isValid()) {
      p->restore();
      return;
    }
    const QRect track(toggle.center().x() - 16, toggle.top(), 34, 19);
    p->setPen(Qt::NoPen);
    p->setBrush(theme ? (!editable ? theme->lineStrong : enabled ? accent : theme->switchOff)
                : !editable ? mixColor(base, ink, 0.22)
                : enabled ? accent
                          : mixColor(base, ink, 0.39));
    p->drawRoundedRect(QRectF(track), 9.5, 9.5);
    p->setBrush(theme ? theme->switchThumb : QColor(Qt::white));
    p->drawEllipse(track.left() + (enabled ? 18 : 3), track.top() + 3, 13, 13);
    p->setPen(enabled && editable ? (theme ? theme->iconSelected : mixColor(accent, ink, 0.45))
                                  : muted);
    p->drawText(
        QRect(toggle.left(), track.bottom() + 3, toggle.width(), fm.height()),
        Qt::AlignCenter,
        enabled ? QCoreApplication::translate("InstalledModsModel", "已启用")
                : QCoreApplication::translate("InstalledModsModel", "已禁用"));
    p->restore();
  }

protected:
  bool eventFilter(QObject *object, QEvent *event) override {
    if (object == table) {
      if (event->type() == QEvent::FontChange)
        updateHeight();
      return false;
    }
    if (object != table->viewport())
      return QStyledItemDelegate::eventFilter(object, event);
    const auto type = event->type();
    if (type != QEvent::MouseButtonPress &&
        type != QEvent::MouseButtonRelease &&
        type != QEvent::MouseButtonDblClick && type != QEvent::MouseMove)
      return false;
    auto *mouse = static_cast<QMouseEvent *>(event);
    if (type == QEvent::MouseMove) {
      table->viewport()->setCursor(switchAt(mouse->pos()).isValid()
                                       ? Qt::PointingHandCursor
                                       : Qt::ArrowCursor);
      return pressedSwitch.isValid();
    }
    if (!table->isEnabled() || mouse->button() != Qt::LeftButton)
      return false;
    const auto index = switchAt(mouse->pos());
    if (type == QEvent::MouseButtonPress) {
      pressedSwitch = index;
      return index.isValid();
    }
    if (type == QEvent::MouseButtonDblClick)
      return index.isValid();
    if (!pressedSwitch.isValid())
      return false;
    const bool clicked = index == pressedSwitch;
    pressedSwitch = QModelIndex{};
    if (clicked)
      toggleRow(index);
    return true;
  }

private:
  void updateHeight() {
    table->verticalHeader()->setDefaultSectionSize(
        std::max(80, table->fontMetrics().height() * 2 + 38));
  }

  QModelIndex switchAt(const QPoint &point) const {
    const auto index = table->indexAt(point);
    if (!index.isValid() ||
        !switchArea(table->visualRect(index), table->fontMetrics())
             .contains(point))
      return {};
    const auto state = index.siblingAtColumn(stateColumn);
    return state.flags() & Qt::ItemIsUserCheckable ? state : QModelIndex{};
  }

  QTableView *table;
  int stateColumn;
  Describe describe;
  Toggle toggleRow;
  QPersistentModelIndex pressedSwitch;
};

inline void iconButton(QPushButton *button, LauncherIcon::Shape shape) {
  button->setAccessibleName(button->text());
  button->setToolTip(button->text());
  button->setText({});
  button->setIcon(LauncherIcon::make(shape, button));
  button->setFlat(true);
}

inline void addSorting(QTableView *table, QHBoxLayout *filters,
                       const QString &prefix, int nameColumn) {
  auto *sort = new QComboBox(table->parentWidget());
  sort->setObjectName(prefix + "Sort");
  sort->setAccessibleName(
      QCoreApplication::translate("InstalledModsWidget", "排序依据"));
  for (int column = 0; column < table->model()->columnCount(); ++column)
    sort->addItem(
        table->model()->headerData(column, Qt::Horizontal).toString());
  auto *order = new QToolButton(table->parentWidget());
  order->setObjectName(prefix + "Order");
  filters->addWidget(sort);
  filters->addWidget(order);
  auto *header = table->horizontalHeader();
  QObject::connect(
      header, &QHeaderView::sortIndicatorChanged, table,
      [sort, order](int column, Qt::SortOrder direction) {
        sort->setCurrentIndex(column);
        const bool ascending = direction == Qt::AscendingOrder;
        order->setIcon(LauncherIcon::make(
            ascending ? LauncherIcon::SortUp : LauncherIcon::SortDown, order));
        order->setToolTip(ascending ? QCoreApplication::translate(
                                          "InstalledModsWidget", "切换为降序")
                                    : QCoreApplication::translate(
                                          "InstalledModsWidget", "切换为升序"));
        order->setAccessibleName(order->toolTip());
      });
  QObject::connect(sort, &QComboBox::activated, table,
                   [table, header](int column) {
                     table->sortByColumn(column, header->sortIndicatorOrder());
                   });
  QObject::connect(order, &QToolButton::clicked, table, [table, header] {
    table->sortByColumn(header->sortIndicatorSection(),
                        header->sortIndicatorOrder() == Qt::AscendingOrder
                            ? Qt::DescendingOrder
                            : Qt::AscendingOrder);
  });
  table->setSortingEnabled(true);
  table->sortByColumn(nameColumn, Qt::AscendingOrder);
}
} // namespace InstalledCards
