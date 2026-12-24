#include "Gui/TopBar.hpp"
#include "Gui/TabManager.hpp"
#include <QBoxLayout>
#include <QMouseEvent>
#include <QPainter>
#include <QWidget>
#include <QWindow>
#include <qapplication.h>
#include <qnamespace.h>
#include <qstyle.h>
#include <qtoolbutton.h>
#include <qwidget.h>
TopBar::TopBar(TabManager &tabManager, QWidget *parent) : QWidget(parent) {
  auto layout = new QHBoxLayout(this);
  layout->setContentsMargins(8, 6, 8, 6);
  layout->setSpacing(6);
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  tabManager.setupTopBar(layout, this);
  // 弹性空白将窗口控制按钮推到标题栏右侧。
  layout->addSpacing(64);
  layout->addStretch();
  auto *minButton = new QToolButton(this);
  auto *closeButton = new QToolButton(this);
  const auto windowIcon = [this](QStyle::StandardPixmap type) {
#ifndef Q_OS_WIN
    const auto icon = style()->standardIcon(type);
    if (!icon.isNull()) return icon;
#endif
    // Windows 上系统图标字体缺失时，原生引擎可能为两个按钮返回同一个方框。
    QPixmap pixels(QSize(16, 16) * devicePixelRatioF());
    pixels.setDevicePixelRatio(devicePixelRatioF());
    pixels.fill(Qt::transparent);
    QPainter painter(&pixels);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QPen(palette().buttonText().color(), 1.5));
    if (type == QStyle::SP_TitleBarMinButton) {
      painter.drawLine(3, 10, 13, 10);
    } else {
      painter.drawLine(3, 3, 13, 13);
      painter.drawLine(3, 13, 13, 3);
    }
    painter.end();
    return QIcon(pixels);
  };
  minButton->setIcon(windowIcon(QStyle::SP_TitleBarMinButton));
  closeButton->setIcon(windowIcon(QStyle::SP_TitleBarCloseButton));
  minButton->setFixedSize(32, 32);
  closeButton->setFixedSize(32, 32);
  minButton->setAutoRaise(true);
  closeButton->setAutoRaise(true);
  minButton->setCursor(Qt::PointingHandCursor);
  closeButton->setCursor(Qt::PointingHandCursor);
  minButton->setToolTip(tr("最小化"));
  closeButton->setToolTip(tr("关闭"));
  minButton->setAccessibleName(minButton->toolTip());
  closeButton->setAccessibleName(closeButton->toolTip());
  layout->addWidget(minButton);
  layout->addWidget(closeButton);
  connect(minButton, &QToolButton::clicked, window(), &QWidget::showMinimized);
  connect(closeButton, &QToolButton::clicked, window(), &QWidget::close);
}
void TopBar::mousePressEvent(QMouseEvent *event) {
  if (event->button() != Qt::LeftButton) {
    QWidget::mousePressEvent(event);
    return;
  }

  auto *target = window();
  auto *handle = target->windowHandle();
  // Wayland 等平台由窗口系统接管拖动，仅在请求失败时尝试手动移动。
  manualDrag = false;
  if ((!handle || !handle->startSystemMove()) && !target->isMaximized() &&
      !target->isFullScreen()) {
    dragOffset = event->globalPosition().toPoint() - target->frameGeometry().topLeft();
    manualDrag = true;
  }
  event->accept();
}

void TopBar::mouseMoveEvent(QMouseEvent *event) {
  if (manualDrag && event->buttons().testFlag(Qt::LeftButton)) {
    window()->move(event->globalPosition().toPoint() - dragOffset);
    event->accept();
    return;
  }
  QWidget::mouseMoveEvent(event);
}

void TopBar::mouseReleaseEvent(QMouseEvent *event) {
  if (event->button() == Qt::LeftButton)
    manualDrag = false;
  QWidget::mouseReleaseEvent(event);
}
