#pragma once
#include <QApplication>
#include <QIconEngine>
#include <QPainter>
#include <QPalette>

// 在绘制时取色和缩放，切换系统主题或移动到不同 DPI 的屏幕后仍清晰可见。
class LauncherIcon final : public QIconEngine {
public:
  enum Shape { Minimize, Maximize, Restore, Close, Instance, Folder, Refresh };
  explicit LauncherIcon(Shape shape) : shape(shape) {}
  QIconEngine *clone() const override { return new LauncherIcon(shape); }

  QPixmap pixmap(const QSize &size, QIcon::Mode mode,
                 QIcon::State state) override {
    QPixmap image(size);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    paint(&painter, image.rect(), mode, state);
    return image;
  }

  void paint(QPainter *p, const QRect &rect, QIcon::Mode mode,
             QIcon::State) override {
    const auto palette = QApplication::palette();
    const bool selected = mode == QIcon::Selected;
    const bool dark = palette.base().color().lightness() <
                      palette.text().color().lightness();
    const auto mix = [](QColor a, QColor b, float ratio) {
      return QColor::fromRgbF(
          a.redF() + (b.redF() - a.redF()) * ratio,
          a.greenF() + (b.greenF() - a.greenF()) * ratio,
          a.blueF() + (b.blueF() - a.blueF()) * ratio);
    };
    // 列表/树选中态使用强调色浅底，图标与文字保持高对比前景色。
    const auto accentColor =
        mix(palette.highlight().color(),
            dark ? QColor(Qt::white) : palette.text().color(),
            dark ? 0.36f : 0.20f);
    QColor color = palette.windowText().color();
    if (shape == Close && mode == QIcon::Active)
      color = QColor(Qt::white);
    else if (selected)
      color = accentColor;
    p->save();
    p->setRenderHint(QPainter::Antialiasing);
    p->translate(rect.topLeft());
    p->scale(rect.width() / 16., rect.height() / 16.);
    p->setPen(QPen(color, 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p->setBrush(Qt::NoBrush);
    switch (shape) {
    case Minimize:
      p->drawLine(3, 10, 13, 10);
      break;
    case Maximize:
      p->drawRect(QRectF(3, 3, 10, 10));
      break;
    case Restore:
      p->drawRect(QRectF(3, 5, 8, 8));
      p->drawPolyline(QPolygonF{{5, 5}, {5, 3}, {13, 3}, {13, 11}, {11, 11}});
      break;
    case Close:
      p->drawLine(3, 3, 13, 13);
      p->drawLine(3, 13, 13, 3);
      break;
    case Instance:
      p->drawPolygon(
          QPolygon{{8, 1}, {14, 4}, {14, 11}, {8, 15}, {2, 11}, {2, 4}});
      p->drawPolyline(QPolygon{{2, 4}, {8, 8}, {14, 4}});
      p->drawLine(8, 8, 8, 15);
      break;
    case Refresh:
      p->drawArc(QRectF(2, 2, 12, 12), 90 * 16, 300 * 16);
      p->drawPolyline(QPolygonF{{10, 5}, {13.3, 5}, {13.3, 1.7}});
      break;
    case Folder:
      p->setPen(QPen(accentColor, 1.5, Qt::SolidLine, Qt::RoundCap,
                     Qt::RoundJoin));
      p->drawPolygon(
          QPolygon{{1, 3}, {6, 3}, {8, 5}, {15, 5}, {15, 13}, {1, 13}});
      break;
    }
    p->restore();
  }

private:
  Shape shape;
};
