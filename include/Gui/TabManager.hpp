#pragma once
#include "Gui/TopBar.hpp"
#include <QBoxLayout>
#include <QChar>
#include <QList>
#include <QPointer>
#include <QStackedLayout>
#include <QWidget>
class QTabBar;
class QStackedWidget;
// 功能栏、顶栏和快捷键通过同一注册表切换页面。
// 页面指针最初由调用者提供，安装到容器后交由 Qt 父子对象关系管理。
class TabManager {
  QList<QString> tabTitles;
  QList<QIcon> icons;
  QList<QToolButton *> buttons;
  QPointer<QTabBar> launcherTabs;
  int current = 0;
  int previous = 0;

public:
  QList<QWidget *> tabContents;
  // 按注册顺序分配标签索引；content 不能为空。
  // 外置按钮也通过同一个标签索引切页，避免在主导航里重复绘制入口。
  enum class Entry { Tab, Button, Settings, Account };
  QList<Entry> entries;
  QWidget *banner = nullptr;
  QWidget *sidebar = nullptr;
  QList<QWidget *> sidebarPages;
  void setupDock(QVBoxLayout *layout);
  void setAvatar(const QIcon &icon, const QString &name);
  void createTab(QString title, QWidget *widgetHandle, Entry entry = Entry::Tab, QIcon icon = {});
  void goBack();
  // 页面和内部导航索引保持一致，外置按钮也参与前进、返回。
  void selectTab(QWidget *page);
  void setTabTitle(QWidget *page, const QString &title);
  void setupTopBar(QHBoxLayout *layout, TopBar *topbar);
  // 将已注册页面放入同一个堆叠布局，索引与顶部标签一致。
  void setupPageContainer(QWidget *pageContainer, QStackedLayout *pageLayout);
  // 独立标签栏与堆叠页面，可用于页面内部的顶部标签。
  void setupTabView(QTabBar *tabs, QStackedWidget *stack);
};
