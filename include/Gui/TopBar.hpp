#pragma once
#include <QIcon>
#include <qtmetamacros.h>
#include <qwidget.h>
class TabManager;
class QToolButton;
// 自定义无边框标题栏：显示标签、最小化、最大化/还原与关闭按钮，支持拖动窗口和双击最大化。
class TopBar : public QWidget {
  Q_OBJECT
public:
  explicit TopBar(TabManager &tabManager, QWidget *parent = nullptr);
  void setCurrentTheme(const QString &name, const QIcon &logo);

protected:
  void resizeEvent(QResizeEvent *event) override;
  bool eventFilter(QObject *watched, QEvent *event) override;
  void mouseDoubleClickEvent(QMouseEvent *event) override;
  void mouseMoveEvent(QMouseEvent *event) override;
  void mouseReleaseEvent(QMouseEvent *event) override;
  void mousePressEvent(QMouseEvent *event) override;

private:
  void toggleMaximize();
  void syncMaximizeButton();
  void syncThemeButton();
  QToolButton *themeButton = nullptr;
  QString themeName;
  QIcon themeLogo;
  QToolButton *maxButton = nullptr;
  QPoint dragOffset;
  bool manualDrag = false;

signals:
  void themeRequested();
  // 参数是被点击标签的索引。
  void switchPage(int);
};
