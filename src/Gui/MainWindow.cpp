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

MainWindow::~MainWindow() {
  if (activeTheme.colors && ThemeColors::active == &*activeTheme.colors) {
    ThemeColors::active = nullptr;
    QToolTip::setPalette(*originalToolTips);
  }
}

QString MainWindow::composedStyle(const QString &themeStyle,
                                  const std::optional<ThemeColors> &colors) {
  auto sheet = colors ? launcherStyle(colors->palette(), &*colors)
                      : launcherStyle(QApplication::palette());
  if (!themeStyle.isEmpty())
    sheet += '\n' + themeStyle;
  return sheet;
}

QString MainWindow::composedStyle(const LauncherTheme::Theme &theme) {
  return theme.isNative() ? QString{} : composedStyle(theme.sheet, theme.colors);
}

void MainWindow::setTheme(const LauncherTheme::Theme &theme) {
  const bool hadColors = activeTheme.colors.has_value();
  // 不改 QApplication 的平台调色板。恢复默认时可以立即使用最新的系统明暗设置。
  if (theme.colors && !hadColors) {
    originalToolTips = QToolTip::palette();
    qApp->installEventFilter(this);
  }
  // 旧 QSS 在解除 polish 时会还原旧 palette。先卸下旧规则，再安装新配色。
  if (hadColors || theme.colors)
    setStyleSheet({});
  activeTheme = theme;
  const auto &activeColors = activeTheme.colors;
  ThemeColors::active = activeColors ? &*activeColors : nullptr;
  if (activeColors) {
    const auto palette = activeColors->palette();
    setPalette(palette);
    QToolTip::setPalette(palette);
  } else if (hadColors) {
    qApp->removeEventFilter(this);
    setPalette(QPalette{});
    QToolTip::setPalette(*originalToolTips);
    originalToolTips.reset();
  }
  setStyleSheet(composedStyle(activeTheme));
}

bool MainWindow::eventFilter(QObject *object, QEvent *event) {
  // Qt 默认不把父控件的调色板传给独立窗口。只处理本启动器的子对话框和菜单。
  if (activeTheme.colors && (event->type() == QEvent::Polish || event->type() == QEvent::Show)) {
    auto *popup = qobject_cast<QWidget *>(object);
    if (popup && popup->isWindow() && popup != this) {
      for (auto *owner = popup->parentWidget(); owner; owner = owner->parentWidget())
        if (owner == this) {
          popup->setAttribute(Qt::WA_WindowPropagation);
          break;
        }
    }
  }
  return QWidget::eventFilter(object, event);
}

bool MainWindow::event(QEvent *event) {
  // 首次显示前由主题中心应用保存的选择。独立使用主窗时才补上默认样式。
  if (event->type() == QEvent::Polish && styleSheet().isEmpty() && !activeTheme.isNative())
    setStyleSheet(composedStyle(activeTheme));
  // 等系统调色板传递到各控件后再刷新派生色。
  if (event->type() == QEvent::ApplicationPaletteChange)
    QTimer::singleShot(0, this, [this] {
      if (!activeTheme.colors && !activeTheme.isNative())
        setStyleSheet(composedStyle(activeTheme));
    });
  return QWidget::event(event);
}

MainWindow::MainWindow(TabManager &tabManager, QWidget *parent)
    : QWidget(parent, Qt::Window | Qt::FramelessWindowHint) {
  setWindowTitle(tr("ZML Launcher"));
  setObjectName("launcherWindow");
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
