#include "Gui/TopBar.hpp"
#include "Gui/TabManager.hpp"
#include "LauncherIcon_p.hpp"
#include <QBoxLayout>
#include <QEvent>
#include <QMouseEvent>
#include <QToolButton>
#include <QWidget>
#include <QWindow>

TopBar::TopBar(TabManager &tabManager, QWidget *parent) : QWidget(parent) {
  auto layout = new QHBoxLayout(this);
  layout->setContentsMargins(16, 10, 12, 10);
  layout->setSpacing(6);
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  tabManager.setupTopBar(layout, this);
  // 弹性空白将窗口控制按钮推到标题栏右侧。
  layout->addSpacing(36);
  layout->addStretch();
  auto *minButton = new QToolButton(this);
  maxButton = new QToolButton(this);
  auto *closeButton = new QToolButton(this);
  minButton->setObjectName(QStringLiteral("windowMinimizeButton"));
  maxButton->setObjectName(QStringLiteral("windowMaximizeButton"));
  closeButton->setObjectName(QStringLiteral("windowCloseButton"));
  minButton->setIcon(QIcon(new LauncherIcon(LauncherIcon::Minimize)));
  closeButton->setIcon(QIcon(new LauncherIcon(LauncherIcon::Close)));
  minButton->setFocusPolicy(Qt::StrongFocus);
  maxButton->setFocusPolicy(Qt::StrongFocus);
  closeButton->setFocusPolicy(Qt::StrongFocus);
  minButton->setFixedSize(32, 32);
  maxButton->setFixedSize(32, 32);
  closeButton->setFixedSize(32, 32);
  minButton->setAutoRaise(true);
  maxButton->setAutoRaise(true);
  closeButton->setAutoRaise(true);
  minButton->setCursor(Qt::PointingHandCursor);
  maxButton->setCursor(Qt::PointingHandCursor);
  closeButton->setCursor(Qt::PointingHandCursor);
  minButton->setToolTip(tr("最小化"));
  closeButton->setToolTip(tr("关闭"));
  minButton->setAccessibleName(minButton->toolTip());
  closeButton->setAccessibleName(closeButton->toolTip());
  layout->addWidget(minButton);
  layout->addWidget(maxButton);
  layout->addWidget(closeButton);
  connect(minButton, &QToolButton::clicked, window(), &QWidget::showMinimized);
  connect(maxButton, &QToolButton::clicked, this, &TopBar::toggleMaximize);
  connect(closeButton, &QToolButton::clicked, window(), &QWidget::close);
  if (auto *target = window(); target && target != this)
    target->installEventFilter(this);
  syncMaximizeButton();
}

void TopBar::toggleMaximize() {
  auto *target = window();
  if (!target)
    return;
  if (target->isMaximized() || target->isFullScreen())
    target->showNormal();
  else
    target->showMaximized();
  syncMaximizeButton();
}

void TopBar::syncMaximizeButton() {
  auto *target = window();
  const bool maximized =
      target && (target->isMaximized() || target->isFullScreen());
  maxButton->setIcon(QIcon(new LauncherIcon(
      maximized ? LauncherIcon::Restore : LauncherIcon::Maximize)));
  maxButton->setToolTip(maximized ? tr("还原") : tr("最大化"));
  maxButton->setAccessibleName(maxButton->toolTip());
}

bool TopBar::eventFilter(QObject *watched, QEvent *event) {
  if (watched == window() && event->type() == QEvent::WindowStateChange)
    syncMaximizeButton();
  return QWidget::eventFilter(watched, event);
}

void TopBar::mouseDoubleClickEvent(QMouseEvent *event) {
  if (event->button() != Qt::LeftButton) {
    QWidget::mouseDoubleClickEvent(event);
    return;
  }
  manualDrag = false;
  toggleMaximize();
  event->accept();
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
    dragOffset =
        event->globalPosition().toPoint() - target->frameGeometry().topLeft();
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
