#include "Gui/TabManager.hpp"
#include "Gui/TopBar.hpp"
#include <QString>
#include <QTabBar>
#include <QStackedWidget>
#include <QWidget>
#include <cassert>
void TabManager::createTab(QString title, QWidget *content) {
  // 标题与页面同步追加，二者的相同索引用于切换页面。
  tabTitles.append(title);
  assert(content != nullptr);
  tabContents.append(content);
}
void TabManager::selectTab(QWidget *page) {
  const auto index = tabContents.indexOf(page);
  if (launcherTabs && index >= 0)
    launcherTabs->setCurrentIndex(static_cast<int>(index));
}
void TabManager::setupTopBar(QHBoxLayout *layout, TopBar *topbar) {
  auto tabBar = new QTabBar(topbar);
  launcherTabs = tabBar;
  tabBar->setObjectName(QStringLiteral("launcherTabs"));
  tabBar->setDrawBase(false);
  tabBar->setExpanding(false);
  tabBar->setUsesScrollButtons(true);
  tabBar->setElideMode(Qt::ElideRight);
  tabBar->setCursor(Qt::PointingHandCursor);
  // 颜色跟随应用调色板，与下载卡片使用相同的强调色。
  tabBar->setStyleSheet(QStringLiteral(
      "QTabBar#launcherTabs { background: transparent; border: none; }"
      "QTabBar#launcherTabs::tab { background: transparent; "
      "color: palette(window-text); border: 1px solid transparent; "
      "border-radius: 8px; padding: 7px 16px; margin-right: 4px; "
      "min-width: 64px; max-width: 220px; font-weight: 600; }"
      "QTabBar#launcherTabs::tab:!selected:hover { "
      "background: palette(alternate-base); border-color: palette(mid); }"
      "QTabBar#launcherTabs::tab:selected { background: palette(highlight); "
      "color: palette(highlighted-text); border-color: palette(highlight); }"
      "QTabBar#launcherTabs::tab:disabled { color: palette(mid); }"));
  for (auto title : tabTitles) {
    tabBar->addTab(title);
  }
  tabBar->setFixedHeight(36);
  layout->addWidget(tabBar);
  // 同步当前标签，鼠标和键盘切换都与页面保持一致。
  topbar->connect(tabBar, &QTabBar::currentChanged, topbar,
                  &TopBar::switchPage);
}
void TabManager::setupPageContainer(QWidget *pageContainer,
                                    QStackedLayout *pageLayout) {
  // 设置父对象后，页面的生命周期由 pageContainer 管理。
  for (auto pageContent : tabContents) {
    pageContent->setParent(pageContainer);
    pageLayout->addWidget(pageContent);
  }
}

void TabManager::setupTabView(QTabBar *tabs, QStackedWidget *stack) {
  assert(tabs && stack && tabs->count() == 0 && stack->count() == 0);
  for (qsizetype i = 0; i < tabContents.size(); ++i) {
    stack->addWidget(tabContents.at(i));
    tabs->addTab(tabTitles.at(i));
  }
  QObject::connect(tabs, &QTabBar::currentChanged, stack, &QStackedWidget::setCurrentIndex);
  QObject::connect(stack, &QStackedWidget::currentChanged, tabs, &QTabBar::setCurrentIndex);
  stack->setCurrentIndex(tabs->currentIndex());
}
