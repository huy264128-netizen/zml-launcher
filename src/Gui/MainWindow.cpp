#include "Gui/MainWindow.hpp"
#include "Gui/TabManager.hpp"
#include "Gui/TopBar.hpp"
#include "LauncherStyle_p.hpp"
#include <QBoxLayout>
#include <QLabel>
#include <QWidget>

namespace {
// 隐藏页面的最小尺寸不应限制当前页面。
class PageLayout final : public QStackedLayout {
public:
  using QStackedLayout::QStackedLayout;
  bool hasHeightForWidth() const override { return false; }
  QSize minimumSize() const override {
    return currentWidget() ? currentWidget()->minimumSizeHint().expandedTo(
                                 currentWidget()->minimumSize())
                           : QSize{};
  }
};
} // namespace

void MainWindow::setThemeStyle(const QString &style) {
  themeStyle = style;
  auto sheet = launcherStyle(QApplication::palette());
  if (!themeStyle.isEmpty())
    sheet += '\n' + themeStyle;
  setStyleSheet(sheet);
}

bool MainWindow::event(QEvent *event) {
  // 等系统调色板传递到各控件后再刷新派生色。
  if (event->type() == QEvent::ApplicationPaletteChange)
    QTimer::singleShot(0, this, [this] {
      setThemeStyle(themeStyle);
    });
  return QWidget::event(event);
}

MainWindow::MainWindow(TabManager &tabManager, QWidget *parent)
    : QWidget(parent, Qt::Window | Qt::FramelessWindowHint) {
  setWindowTitle(tr("ZML Launcher"));
  setObjectName("launcherWindow");
  setStyleSheet(launcherStyle(QApplication::palette()));
  setMinimumSize(
      QSize(720, 480).boundedTo(screen()->availableGeometry().size()));
  resize(QSize(1200, 800).boundedTo(screen()->availableGeometry().size()));
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 8);
  layout->setSpacing(0);
  auto *topBar = new TopBar(tabManager, this);
  topBar->setObjectName("launcherBar");
  topBar->setAttribute(Qt::WA_StyledBackground);
  layout->addWidget(topBar);

  auto *pages = new QScrollArea(this);
  pages->setFrameShape(QFrame::NoFrame);
  pages->setWidgetResizable(true);
  auto *pageContainer = new QWidget;
  pageContainer->setObjectName("launcherPages");
  auto *pageContainerLayout = new PageLayout(pageContainer);
  pages->setWidget(pageContainer);
  layout->addWidget(pages, 1);
  auto *footer = new QHBoxLayout;
  footer->setContentsMargins(22, 0, 8, 0);
  auto *notice = new QLabel(tr("ZML Launcher  ·  非官方 Minecraft 启动器，未经 "
                               "Mojang 或 Microsoft 批准，与两家公司无关联。"),
                            this);
  notice->setObjectName("brandDisclaimer");
  notice->setAlignment(Qt::AlignCenter);
  notice->setWordWrap(true);
  footer->addWidget(notice, 1);
  footer->addWidget(new QSizeGrip(this), 0, Qt::AlignBottom);
  layout->addLayout(footer);
  tabManager.setupPageContainer(pageContainer, pageContainerLayout);
  // 顶部标签索引与 tabContents 的注册顺序保持一致。
  connect(topBar, &TopBar::switchPage, this,
          [pageContainerLayout, pages, &tabManager](int tabId) {
            pageContainerLayout->setCurrentWidget(
                tabManager.tabContents[tabId]);
            pageContainerLayout->invalidate();
            pages->horizontalScrollBar()->setValue(0);
            pages->verticalScrollBar()->setValue(0);
          });
}
