#include "Gui/MainWindow.hpp"
#include "Gui/TabManager.hpp"
#include "Gui/TopBar.hpp"
#include <QBoxLayout>
#include <QLabel>
#include <QWidget>
#include <qnamespace.h>
#include <qstackedlayout.h>
#include <qwidget.h>
MainWindow::MainWindow(TabManager &tabManager, QWidget *parent) {
  // 自定义标题栏需要无边框窗口；页面区域占用剩余高度。
  setWindowTitle(tr("ZML Launcher"));
  setFixedSize(1200, 800);
  setWindowFlags(Qt::Window|Qt::FramelessWindowHint);
  auto layout = new QVBoxLayout(this);
  auto topBar = new TopBar(tabManager, this);
  // 将窗口顶部留白放在标题栏内部，让贴着窗口上沿的按压也能拖动。
  auto margins = layout->contentsMargins();
  topBar->setContentsMargins(0, margins.top(), 0, 0);
  margins.setTop(0);
  layout->setContentsMargins(margins);
  auto pageContainer = new QWidget(this);
  auto pageContainerLayout = new QStackedLayout(pageContainer);
  layout->addWidget(topBar);
  layout->addWidget(pageContainer, 1);
  auto *notice = new QLabel(tr("ZML Launcher  ·  非官方 Minecraft 启动器，未经 Mojang 或 Microsoft 批准，与两家公司无关联。"), this);
  notice->setObjectName("brandDisclaimer");
  notice->setAlignment(Qt::AlignCenter);
  layout->addWidget(notice);
  tabManager.setupPageContainer(pageContainer, pageContainerLayout);
  // 顶部标签索引与 tabContents 的注册顺序保持一致。
  connect(topBar, &TopBar::switchPage, this,
          [pageContainerLayout, &tabManager](int tabId) {
            pageContainerLayout->setCurrentWidget(
                tabManager.tabContents[tabId]);
          });
}
