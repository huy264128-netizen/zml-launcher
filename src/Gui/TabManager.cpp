#include "Gui/TabManager.hpp"
#include "Gui/TopBar.hpp"
#include <QShortcut>
#include <QToolButton>
#include "LauncherIcon_p.hpp"
#include <QString>
#include <QTabBar>
#include <QStackedWidget>
#include <QWidget>
#include <cassert>
#include <utility>

static QKeySequence pageShortcut(int index) {
  if (index < 0 || index >= 10) return {};
  const auto key = index == 9 ? Qt::Key_0 : static_cast<Qt::Key>(Qt::Key_1 + index);
  return QKeySequence(Qt::ControlModifier | key);
}

void TabManager::createTab(QString title, QWidget *content, Entry entry, QIcon icon) {
  // 标题与页面同步追加，二者的相同索引用于切换页面。
  tabTitles.append(title);
  entries.append(entry);
  icons.append(icon);
  buttons.append(nullptr);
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
  if (auto *button = buttons[index]) { button->setToolTip(title); button->setAccessibleName(title); }
  if (const auto keys = pageShortcut(tabIndex); !keys.isEmpty()) {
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
    const auto keys = pageShortcut(index);
    if (keys.isEmpty()) continue;
    tabBar->setTabToolTip(index, title + "  " + keys.toString(QKeySequence::NativeText));
    new QShortcut(keys, topbar, [tabBar, index] { tabBar->setCurrentIndex(index); });
  }
  // QTabBar 统一保存当前索引、标题和快捷键提示，实际入口由图标按钮绘制。
  tabBar->hide();
  auto *brand = new QToolButton(topbar);
  brand->setObjectName("launcherBrand");
  brand->setIcon(QIcon(":/assets/zml.png"));
  brand->setIconSize({30, 30});
  brand->setText("ZML");
  brand->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
  brand->setCursor(Qt::PointingHandCursor);
  layout->addWidget(brand);
  QObject::connect(brand, &QToolButton::clicked, tabBar, [tabBar] { tabBar->setCurrentIndex(0); });
  // 同步当前标签，鼠标和键盘切换都与页面保持一致。
  topbar->connect(tabBar, &QTabBar::currentChanged, topbar,
                  [this, topbar](int index) {
                    if (index < 0 || index >= tabContents.size())
                      return;
                    previous = current;
                    current = index;
                    for (int i = 0; i < buttons.size(); ++i)
                      if (buttons[i]) buttons[i]->setChecked(index == i);
                    emit topbar->switchPage(index);
                  });
}
void TabManager::setupDock(QVBoxLayout *layout) {
  for (int i = 0; i < entries.size(); ++i) {
    if (entries[i] == Entry::Button) continue;
    const bool dock = entries[i] == Entry::Tab;
    auto *button = new QToolButton;
    button->setFocusPolicy(Qt::StrongFocus);
    buttons[i] = button;
    button->setObjectName(dock ? "dockButton" : entries[i] == Entry::Account ? "accountButton" : "settingsButton");
    button->setCheckable(true);
    button->setChecked(current == i);
    button->setToolTip(launcherTabs->tabToolTip(i).isEmpty() ? tabTitles[i] : launcherTabs->tabToolTip(i));
    button->setAccessibleName(tabTitles[i]);
    button->setCursor(Qt::PointingHandCursor);
    button->setFixedSize(dock ? 44 : 36, dock ? 44 : 36);
    button->setIconSize(dock ? QSize(24,24) : QSize(22,22));
    button->setIcon(icons[i].isNull() ? LauncherIcon::make(LauncherIcon::Section) : icons[i]);
    QObject::connect(button, &QToolButton::clicked, launcherTabs, [this, i] {
      launcherTabs->setCurrentIndex(i);
      buttons[i]->setChecked(current == i);
    });
    if (dock) layout->addWidget(button);
    else {
      auto *bar = static_cast<QHBoxLayout *>(launcherTabs->parentWidget()->layout());
      auto *minimize = launcherTabs->parentWidget()->findChild<QToolButton *>("windowMinimizeButton");
      bar->insertWidget(bar->indexOf(minimize), button);
    }
  }
}

void TabManager::setAvatar(const QIcon &icon, const QString &name) {
  const auto index = entries.indexOf(Entry::Account);
  if (index < 0) return;
  icons[index] = icon;
  if (auto *button = buttons[index]) {
    button->setIcon(icon);
    button->setToolTip(name.isEmpty() ? tabTitles[index] : tabTitles[index] + " · " + name);
  }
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
