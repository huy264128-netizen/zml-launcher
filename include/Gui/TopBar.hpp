#pragma once
#include <qtmetamacros.h>
#include <qwidget.h>
class TabManager;
// 自定义无边框标题栏：显示标签、最小化与关闭按钮，并支持拖动窗口。
class TopBar : public QWidget {
  Q_OBJECT
public:
  explicit TopBar(TabManager &tabManager, QWidget *parent = nullptr);

protected:
  void mouseMoveEvent(QMouseEvent *event) override;
  void mouseReleaseEvent(QMouseEvent *event) override;
  void mousePressEvent(QMouseEvent *event) override;

private:
  QPoint dragOffset;
  bool manualDrag = false;

signals:
  // 参数是被点击标签的索引。
  void switchPage(int);
};
