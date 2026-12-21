#include "Gui/TopBar.hpp"
#include "Gui/TabManager.hpp"
#include <QBoxLayout>
#include <QMouseEvent>
#include <QPushButton>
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
  setFixedHeight(48);
  tabManager.setupTopBar(layout, this);
  // 弹性空白将窗口控制按钮推到标题栏右侧。
  layout->addStretch();
  auto *minButton = new QToolButton(this);
  auto *closeButton = new QToolButton(this);
  auto *style = QApplication::style();
  const auto windowIcon = [this, style](QStyle::StandardPixmap type) {
    auto icon = style->standardIcon(type);
    // Windows 原生图标引擎可能在首次取 pixmap 前报告 isNull，导致工具按钮不绘制。
    if (icon.isNull()) {
      const auto side = style->pixelMetric(QStyle::PM_SmallIconSize);
      const auto pixmap = icon.pixmap(QSize(side, side), devicePixelRatioF());
      if (!pixmap.isNull()) icon = QIcon(pixmap);
    }
    return icon;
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
  layout->addWidget(minButton);
  layout->addWidget(closeButton);
  connect(minButton, &QToolButton::clicked, window(), &QWidget::showMinimized);
  connect(closeButton, &QToolButton::clicked, window(), &QWidget::close);
}
void TopBar::mousePressEvent(QMouseEvent *event) {
  if (event->button() == Qt::LeftButton) {
    // 由窗口系统处理移动，适配无边框窗口的拖动行为。
    if (auto *handle = window()->windowHandle()) {
      handle->startSystemMove();
    }
  }
}
