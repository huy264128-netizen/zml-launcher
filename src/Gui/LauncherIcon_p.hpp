#pragma once
#include "Gui/ThemeColors.hpp"
#include "LauncherColor_p.hpp"
#include <QApplication>
#include <QIconEngine>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QWidget>
#include <optional>

// 所有图形共用 20 × 20 的画布，留出描边空间。实际绘制时再取色和缩放，
// 已注册的设置页、树节点和按钮无需在换肤或跨屏时重建。
class LauncherIcon final : public QIconEngine {
public:
  enum Shape {
    Home, Activity, Explore, Play,
    General,
    Java,
    Accounts,
    Downloads,
    Mirrors,
    Assistant,
    Cloud,
    Storage,
    Updates,
    Section,
    Instance,
    Vanilla, Forge, NeoForge, Fabric, Quilt,
    OptiFine, LiteLoader, Rift, CleanroomLoader,
    Folder,
    Refresh,
    SortUp,
    SortDown,
    Theme,
    Minimize,
    Maximize,
    Restore,
    Close,
    Clear,
    Information,
    Question,
    Warning,
    Critical,
    Confirm,
    Save,
    Discard
  };

  // 没有所属控件的图标（例如树节点）跟随主窗的固定配色。
  inline static QPointer<QWidget> paletteSource;
  static QIcon make(Shape shape, const QWidget *source = nullptr) {
    return QIcon(new LauncherIcon(shape, source));
  }

  // 预览也可以是默认主题。复制所需值，避免引用随选择变化的候选对象。
  static QIcon preview(Shape shape, const ThemeColors *theme, const QWidget *sample = nullptr) {
    auto *engine = new LauncherIcon(shape, nullptr);
    engine->sample = colors(theme, sample);
    return QIcon(engine);
  }

  QIconEngine *clone() const override { return new LauncherIcon(*this); }

  QPixmap pixmap(const QSize &size, QIcon::Mode mode,
                 QIcon::State state) override {
    QPixmap image(size);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    paint(&painter, image.rect(), mode, state);
    return image;
  }

  QPixmap scaledPixmap(const QSize &size, QIcon::Mode mode, QIcon::State state,
                       qreal scale) override {
    return pixmap(size * scale, mode, state);
  }

  void paint(QPainter *p, const QRect &rect, QIcon::Mode mode,
             QIcon::State) override {
    const auto style =
        sample ? *sample : colors(ThemeColors::current(), colorSource);
    const auto ink = color(style, mode);
    const auto side = qMin(rect.width(), rect.height());
    p->save();
    p->setRenderHint(QPainter::Antialiasing);
    p->translate(rect.x() + (rect.width() - side) / 2.,
                 rect.y() + (rect.height() - side) / 2.);
    p->scale(side / 20., side / 20.);
    p->setPen(QPen(ink, 1.7, Qt::SolidLine,
                   style.angular ? Qt::SquareCap : Qt::RoundCap,
                   style.angular ? Qt::BevelJoin : Qt::RoundJoin));
    p->setBrush(Qt::NoBrush);
    auto tint = ink;
    tint.setAlphaF(mode == QIcon::Selected ? 0.18f : 0.10f);
    draw(*p, style.angular, tint);
    p->restore();
  }

private:
  LauncherIcon(Shape shape, const QWidget *source)
      : shape(shape), colorSource(source) {}

  struct Colors {
    QColor normal, selected, disabled, onDanger, warning, danger;
    bool angular;
  };
  static Colors colors(const ThemeColors *theme, const QWidget *source) {
    if (theme)
      return {theme->icon,
              theme->iconSelected,
              theme->iconDisabled,
              theme->onDanger,
              theme->warningText,
              theme->dangerText,
              theme->iconStyle == ThemeColors::IconStyle::Angular};

    const auto palette = source ? source->palette()
                               : paletteSource ? paletteSource->palette() : QApplication::palette();
    const auto role = source ? QPalette::ButtonText : QPalette::WindowText;
    const auto ink = palette.color(QPalette::Active, role);
    const auto disabled = palette.color(QPalette::Disabled, role);
    const auto base = palette.base().color();
    const bool dark = base.lightness() < ink.lightness();
    // 系统高亮色通常用于整块背景。ZML 只浅染选中行，要保证强调色描边也可读。
    const auto selected = LauncherColor::ensureContrast(
        palette.highlight().color(), base, ink, 4.5);
    return {LauncherColor::mix(ink, base, 0.20f),
            selected,
            disabled == ink ? LauncherColor::mix(ink, base, 0.52f) : disabled,
            Qt::white,
            QColor(dark ? "#fbbf24" : "#92400e"),
            QColor(dark ? "#f87171" : "#b91c1c"),
            false};
  }

  QColor color(const Colors &c, QIcon::Mode mode) const {
    if (mode == QIcon::Disabled)
      return c.disabled;
    if (shape == Close && mode == QIcon::Active)
      return c.onDanger;
    if (mode == QIcon::Selected || shape == Folder || shape == SortUp ||
        shape == SortDown)
      return c.selected;
    if (shape == Warning)
      return c.warning;
    if (shape == Critical)
      return c.danger;
    return c.normal;
  }

  void draw(QPainter &p, bool angular, const QColor &tint) const {
    const auto panel = [&](QRectF box, qreal radius) {
      const qreal r = angular ? 0 : radius;
      p.drawRoundedRect(box, r, r);
    };
    QPainterPath path;
    switch (shape) {
    case Home:
      p.drawPolygon(QPolygonF{{2,9},{10,2},{18,9},{17,9},{17,18},{12,18},{12,12},{8,12},{8,18},{3,18},{3,9}});
      break;
    case Activity:
      p.drawPolyline(QPolygonF{{1,10},{5,10},{8,3},{12,17},{15,10},{19,10}});
      break;
    case Explore:
      p.drawEllipse(QPointF(10,10), 8, 8);
      p.drawPolygon(QPolygonF{{14,6},{11,11},{6,14},{9,9}});
      break;
    case Play:
      p.setBrush(p.pen().color());
      p.drawPolygon(QPolygonF{{5,3},{17,10},{5,17}});
      break;
    case General:
      p.drawLine(2, 6, 4, 6);
      p.drawLine(10, 6, 18, 6);
      p.drawLine(2, 14, 10, 14);
      p.drawLine(16, 14, 18, 14);
      p.setBrush(tint);
      panel({4, 3.3, 6, 5.4}, 2.7);
      panel({10, 11.3, 6, 5.4}, 2.7);
      break;
    case Java:
      for (int x : {6, 11}) {
        path.moveTo(x, 5);
        path.cubicTo(x + 1.6, 4, x - 1.6, 3, x, 2);
      }
      path.moveTo(14, 8);
      path.cubicTo(19.5, 7, 19.5, 14, 14, 13);
      p.drawPath(path);
      p.drawLine(3, 18, 15, 18);
      p.setBrush(tint);
      if (angular) {
        p.drawRect(QRectF(3, 8, 11, 7));
      } else {
        QPainterPath cup;
        cup.moveTo(3, 8);
        cup.lineTo(14, 8);
        cup.lineTo(14, 11);
        cup.quadTo(14, 15, 10, 15);
        cup.lineTo(7, 15);
        cup.quadTo(3, 15, 3, 11);
        cup.closeSubpath();
        p.drawPath(cup);
      }
      break;
    case Accounts:
      p.setBrush(tint);
      panel({6.5, 2, 7, 7}, 3.5);
      path.moveTo(3, 17);
      if (angular) {
        path.lineTo(3, 14);
        path.lineTo(5, 12);
        path.lineTo(15, 12);
        path.lineTo(17, 14);
        path.lineTo(17, 17);
      } else {
        path.cubicTo(3, 10, 17, 10, 17, 17);
      }
      path.closeSubpath();
      p.drawPath(path);
      break;
    case Downloads:
      p.drawLine(10, 2, 10, 12);
      p.drawPolyline(QPolygonF{{6, 8}, {10, 12}, {14, 8}});
      if (angular) {
        p.drawPolyline(QPolygonF{{2, 12}, {2, 17}, {18, 17}, {18, 12}});
        break;
      }
      path.moveTo(2, 12);
      path.lineTo(2, 15);
      path.quadTo(2, 17, 4, 17);
      path.lineTo(16, 17);
      path.quadTo(18, 17, 18, 15);
      path.lineTo(18, 12);
      p.drawPath(path);
      break;
    case Mirrors:
      p.setBrush(tint);
      for (int y : {3, 11}) {
        panel({2, qreal(y), 16, 6}, 2);
        p.drawPoint(5, y + 3);
        p.drawLine(12, y + 3, 15, y + 3);
      }
      break;
    case Assistant:
      p.setBrush(tint);
      if (angular) {
        p.drawPolygon(QPolygonF{
            {2, 3}, {18, 3}, {18, 15}, {9, 15}, {5, 18}, {5, 15}, {2, 15}});
      } else {
        path.moveTo(5, 15);
        path.quadTo(2, 15, 2, 12);
        path.lineTo(2, 6);
        path.quadTo(2, 3, 5, 3);
        path.lineTo(15, 3);
        path.quadTo(18, 3, 18, 6);
        path.lineTo(18, 12);
        path.quadTo(18, 15, 15, 15);
        path.lineTo(9, 15);
        path.lineTo(5, 18);
        path.closeSubpath();
        p.drawPath(path);
      }
      p.setBrush(p.pen().color());
      p.setPen(Qt::NoPen);
      p.drawPolygon(QPolygonF{{10, 4.7},
                              {11.4, 7.6},
                              {14.3, 9},
                              {11.4, 10.4},
                              {10, 13.3},
                              {8.6, 10.4},
                              {5.7, 9},
                              {8.6, 7.6}});
      break;
    case Cloud:
      p.setBrush(tint);
      if (angular) {
        p.drawPolygon(QPolygonF{{2, 16},
                                {2, 9},
                                {5, 9},
                                {5, 5},
                                {8, 5},
                                {8, 3},
                                {13, 3},
                                {13, 6},
                                {15, 6},
                                {15, 9},
                                {18, 9},
                                {18, 16}});
      } else {
        path.moveTo(6, 16);
        path.cubicTo(0.5, 16, 0, 8.5, 5, 8);
        path.cubicTo(6, 1.5, 15, 2, 15.5, 9);
        path.cubicTo(19.8, 10, 19, 16, 15, 16);
        path.closeSubpath();
        p.drawPath(path);
      }
      break;
    case Storage:
      p.drawPolyline(QPolygonF{{3.5, 7}, {3.5, 17}, {16.5, 17}, {16.5, 7}});
      p.drawLine(8, 11, 12, 11);
      p.setBrush(tint);
      panel({2, 3, 16, 4}, 1.2);
      break;
    case Updates:
      for (int i = 0; i < 2; ++i) {
        p.drawArc(QRectF(3, 3, 14, 14), 28 * 16, 135 * 16);
        p.drawPolyline(QPolygonF{{12, 7}, {16.5, 7}, {16.5, 2.5}});
        p.translate(20, 20);
        p.rotate(180);
      }
      break;
    case Section:
      p.setBrush(tint);
      for (qreal x : {3, 12})
        for (qreal y : {3, 12})
          panel({x, y, 5, 5}, 1.2);
      break;
    case Instance:
      p.drawPolyline(QPolygonF{{17, 6}, {17, 14}, {10, 18}, {3, 14}, {3, 6}});
      p.drawLine(10, 10, 10, 18);
      p.setBrush(tint);
      p.drawPolygon(QPolygonF{{3, 6}, {10, 10}, {17, 6}, {10, 2}});
      break;
    case Vanilla:
      p.setBrush(QColor("#b87b50"));
      panel({2, 2, 16, 16}, 2);
      p.setBrush(QColor("#86cf55"));
      p.drawPolygon(QPolygonF{{2,2},{18,2},{18,8},{14,8},{14,11},{10,11},
                              {10,7},{6,7},{6,9},{2,9}});
      p.drawLine(6, 14, 8, 14);
      break;
    case Forge:
      p.setBrush(QColor("#91a6be"));
      p.drawPolygon(QPolygonF{{1,5},{8,5},{8,3},{19,3},{19,9},{15,9},
                              {13,12},{17,15},{17,17},{5,17},{5,15},
                              {9,12},{7,10},{4,10}});
      p.drawLine(8, 6, 18, 6);
      break;
    case NeoForge:
      p.setBrush(QColor("#ff913e"));
      p.drawPolygon(QPolygonF{{2,2},{8,6},{12,6},{18,2},{18,12},
                              {10,18},{2,12}});
      p.drawLine(5, 10, 7, 11);
      p.drawLine(15, 10, 13, 11);
      p.drawLine(9, 15, 11, 15);
      break;
    case Fabric:
      p.translate(10, 10);
      p.rotate(32);
      p.setBrush(QColor("#edcf92"));
      p.drawRect(QRectF(-5, -6, 10, 12));
      for (int y : {-8, 6}) panel({-7., qreal(y), 14., 2.}, 1);
      for (int y : {-2, 2}) p.drawLine(-5, y + 1, 5, y - 1);
      break;
    case Quilt:
      p.setBrush(QColor("#ab83e8"));
      panel({2, 2, 16, 16}, 2);
      p.setBrush(QColor("#ffabd1"));
      p.drawPolygon(QPolygonF{{2,10},{10,2},{18,10},{10,18}});
      p.drawLine(10, 2, 10, 18);
      p.drawLine(2, 10, 18, 10);
      break;
    case OptiFine:
      p.setBrush(QColor("#f25151"));
      panel({1.5, 4, 7, 12}, 3);
      p.setBrush(Qt::NoBrush);
      p.drawLine(5, 8, 5, 12);
      p.drawPolyline(QPolygonF{{12,16},{12,4},{18,4}});
      p.drawLine(12, 10, 17, 10);
      break;
    case LiteLoader:
      p.setBrush(QColor("#f45241"));
      p.drawRect(QRectF(6, 2, 6, 4));
      p.drawRect(QRectF(9, 13, 4, 5));
      p.setBrush(QColor("#fff4d6"));
      panel({2, 5, 13, 10}, 2);
      p.drawPoint(QPointF(10, 8));
      p.setBrush(QColor("#ffbc33"));
      p.drawRect(QRectF(10, 10, 8, 4));
      break;
    case Rift:
      p.setBrush(QColor("#9e71fa"));
      p.drawPolygon(QPolygonF{{12,1},{3,11},{9,11},{6,19},{17,8},{11,8}});
      break;
    case CleanroomLoader:
      p.setBrush(QColor("#50d4ca"));
      p.drawPolygon(QPolygonF{{7,2},{13,2},{13,8},{18,16},{17,18},
                              {3,18},{2,16},{7,8}});
      p.drawLine(6, 2, 14, 2);
      p.drawLine(6, 11, 14, 11);
      p.drawPoint(QPointF(9, 14.5));
      break;
    case Folder:
      p.setBrush(tint);
      p.drawPolygon(
          QPolygonF{{2, 4}, {8, 4}, {10, 6}, {18, 6}, {18, 16}, {2, 16}});
      p.drawLine(2, 9, 18, 9);
      break;
    case Refresh:
      p.drawArc(QRectF(3, 3, 14, 14), 30 * 16, 295 * 16);
      p.drawPolyline(QPolygonF{{12, 6.5}, {16.5, 6.5}, {16.5, 2}});
      break;
    case SortUp:
    case SortDown:
      if (shape == SortDown) {
        p.translate(0, 20);
        p.scale(1, -1);
      }
      p.drawLine(10, 3, 10, 17);
      p.drawPolyline(QPolygonF{{5, 8}, {10, 3}, {15, 8}});
      break;
    case Theme:
      path.moveTo(6.5, 3);
      path.cubicTo(7, 7, 13, 7, 13.5, 3);
      for (const auto pt : QPolygonF{{18.5, 6},
                                     {16.5, 10},
                                     {14.5, 9},
                                     {14.5, 17},
                                     {5.5, 17},
                                     {5.5, 9},
                                     {3.5, 10},
                                     {1.5, 6}})
        path.lineTo(pt);
      path.closeSubpath();
      p.setBrush(tint);
      p.drawPath(path);
      p.drawLine(9, 11, 11, 11);
      break;
    case Minimize:
      p.drawLine(4, 13, 16, 13);
      break;
    case Maximize:
      panel({4, 4, 12, 12}, 1.3);
      break;
    case Restore:
      panel({4, 7, 9, 9}, 1);
      p.drawPolyline(QPolygonF{{7, 7}, {7, 4}, {16, 4}, {16, 13}, {13, 13}});
      break;
    case Close:
      p.drawLine(4, 4, 16, 16);
      p.drawLine(4, 16, 16, 4);
      break;
    case Clear:
    case Critical:
      p.setBrush(tint);
      p.drawEllipse(QRectF(2, 2, 16, 16));
      p.drawLine(QPointF(7.5, 7.5), QPointF(12.5, 12.5));
      p.drawLine(QPointF(7.5, 12.5), QPointF(12.5, 7.5));
      break;
    case Information:
    case Question:
      p.setBrush(tint);
      p.drawEllipse(QRectF(2, 2, 16, 16));
      if (shape == Information) {
        p.drawPoint(10, 6);
        p.drawLine(10, 9, 10, 14);
      } else {
        path.moveTo(7.5, 8);
        path.cubicTo(7.5, 4.4, 12.5, 4.4, 12.5, 7.8);
        path.cubicTo(12.5, 9.6, 10, 9.4, 10, 11.5);
        p.setBrush(Qt::NoBrush);
        p.drawPath(path);
        p.drawPoint(10, 14);
      }
      break;
    case Warning:
      p.setBrush(tint);
      p.drawPolygon(QPolygonF{{10, 2}, {18.5, 17}, {1.5, 17}});
      p.drawLine(10, 8, 10, 11);
      p.drawPoint(10, 14);
      break;
    case Confirm:
      p.drawPolyline(QPolygonF{{3, 10}, {8, 15}, {17, 5}});
      break;
    case Save:
      p.drawPolygon(QPolygonF{{3, 3}, {13, 3}, {17, 7}, {17, 17}, {3, 17}});
      p.drawPolyline(QPolygonF{{7, 3}, {7, 8}, {12, 8}, {12, 3}});
      p.drawPolyline(QPolygonF{{7, 17}, {7, 12}, {13, 12}, {13, 17}});
      break;
    case Discard:
      p.drawLine(3, 5, 17, 5);
      p.drawLine(8, 2, 12, 2);
      p.drawPolyline(QPolygonF{{5, 5}, {6, 17}, {14, 17}, {15, 5}});
      p.drawLine(10, 9, 10, 13);
      break;
    }
  }

  Shape shape;
  QPointer<const QWidget> colorSource;
  std::optional<Colors> sample;
};
