#pragma once
#include <qtmetamacros.h>
#include <qwidget.h>
class TabManager;
class QToolButton;
// 自定义无边框标题栏：显示标签、最小化、最大化/还原与关闭按钮，支持拖动窗口和双击最大化。
class TopBar : public QWidget {
  Q_OBJECT
public:
  explicit TopBar(TabManager &tabManager, QWidget *parent = nullptr);

protected:
  bool eventFilter(QObject *watched, QEvent *event) override;
  void mouseDoubleClickEvent(QMouseEvent *event) override;
  void mouseMoveEvent(QMouseEvent *event) override;
  void mouseReleaseEvent(QMouseEvent *event) override;
  void mousePressEvent(QMouseEvent *event) override;

private:
  void toggleMaximize();
  void syncMaximizeButton();
  QToolButton *maxButton = nullptr;
  QPoint dragOffset;
  bool manualDrag = false;

signals:
  // 参数是被点击标签的索引。
  void switchPage(int);
};
