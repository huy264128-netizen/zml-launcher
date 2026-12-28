#include "Gui/TabManager.hpp"
#include "Gui/TopBar.hpp"
#include <QShortcut>
#include <QString>
#include <QTabBar>
#include <QStackedWidget>
#include <QWidget>
#include <cassert>
#include <utility>
void TabManager::createTab(QString title, QWidget *content, Entry entry) {
  // 标题与页面同步追加，二者的相同索引用于切换页面。
  tabTitles.append(title);
  actionTabs.append(entry == Entry::Button);
  assert(content != nullptr);
  tabContents.append(content);
}
void TabManager::goBack() {
  if (launcherTabs && previous != current)
    launcherTabs->setCurrentIndex(previous);
}
void TabManager::selectTab(QWidget *page) {
  const auto index = tabContents.indexOf(page);
  if (launcherTabs && index >= 0)
    launcherTabs->setCurrentIndex(static_cast<int>(index));
}
void TabManager::setTabTitle(QWidget *page, const QString &title) {
  const auto index = tabContents.indexOf(page);
  if (index < 0)
    return;
  tabTitles[index] = title;
  if (!launcherTabs)
    return;
  const int tabIndex = static_cast<int>(index);
  launcherTabs->setTabText(tabIndex, title);
  if (tabIndex < 9) {
    const QKeySequence keys(Qt::ControlModifier |
                            static_cast<Qt::Key>(Qt::Key_1 + tabIndex));
    launcherTabs->setTabToolTip(tabIndex, title + "  " +
                                              keys.toString(QKeySequence::NativeText));
  } else {
    launcherTabs->setTabToolTip(tabIndex, title);
  }
}
void TabManager::setupTopBar(QHBoxLayout *layout, TopBar *topbar) {
  auto tabBar = new QTabBar(topbar);
  launcherTabs = tabBar;
  tabBar->setObjectName(QStringLiteral("launcherTabs"));
  tabBar->setDrawBase(false);
  tabBar->setExpanding(false);
  tabBar->setUsesScrollButtons(true);
  tabBar->setElideMode(Qt::ElideNone);
  tabBar->setCursor(Qt::PointingHandCursor);
  tabBar->setAccessibleName(QObject::tr("主导航"));
  tabBar->setFocusPolicy(Qt::StrongFocus);
  for (const auto &title : std::as_const(tabTitles)) {
    const auto index = tabBar->addTab(title);
    if (actionTabs.at(index))
      tabBar->setTabVisible(index, false);
    if (index >= 9) continue;
    const QKeySequence keys(Qt::ControlModifier | static_cast<Qt::Key>(Qt::Key_1 + index));
    tabBar->setTabToolTip(index, title + "  " + keys.toString(QKeySequence::NativeText));
    new QShortcut(keys, tabBar, [tabBar, index] { tabBar->setCurrentIndex(index); });
  }
  layout->addWidget(tabBar);
  // 同步当前标签，鼠标和键盘切换都与页面保持一致。
  topbar->connect(tabBar, &QTabBar::currentChanged, topbar,
                  [this, topbar](int index) {
                    if (index < 0 || index >= tabContents.size())
                      return;
                    previous = current;
                    current = index;
                    emit topbar->switchPage(index);
                  });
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
    const auto index = tabs->addTab(tabTitles.at(i));
    tabs->setTabToolTip(index, tabTitles.at(i));
  }
  QObject::connect(tabs, &QTabBar::currentChanged, stack, &QStackedWidget::setCurrentIndex);
  QObject::connect(stack, &QStackedWidget::currentChanged, tabs, &QTabBar::setCurrentIndex);
  stack->setCurrentIndex(tabs->currentIndex());
}
