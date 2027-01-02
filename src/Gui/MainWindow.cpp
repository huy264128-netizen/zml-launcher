#include "Gui/MainWindow.hpp"
#include "Gui/TabManager.hpp"
#include "Gui/TopBar.hpp"
#include "LauncherStyle_p.hpp"
#include "LauncherIcon_p.hpp"
#include "../Render/Wallpaper_p.hpp"
#include <QBoxLayout>
#include <QDialog>
#include <QLabel>
#include <QScrollBar>
#include <QWidget>

namespace {
class InstanceSidebar final : public QScrollArea {
public:
  using QScrollArea::QScrollArea;

protected:
  bool event(QEvent *event) override {
    const bool handled = QScrollArea::event(event);
    if (widget() && (event->type() == QEvent::LayoutRequest ||
                     event->type() == QEvent::Show || event->type() == QEvent::StyleChange)) {
      // 为纵向滚动条预留宽度，避免窗口变矮时挤出横向滚动条。
      const int required = widget()->minimumSizeHint().width() + 2 * frameWidth()
                           + verticalScrollBar()->sizeHint().width();
      setFixedWidth(qMax(304, required));
    }
    return handled;
  }
};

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

void MainWindow::paintEvent(QPaintEvent *) {
  // Clear the backing store without changing the theme palette inherited by controls.
  QPainter painter(this);
  painter.setCompositionMode(QPainter::CompositionMode_Source);
  painter.fillRect(rect(), Qt::transparent);
}

void MainWindow::resizeEvent(QResizeEvent *event) {
  QWidget::resizeEvent(event);
  const bool compact = width() < 980;
  if (event->oldSize().isValid() && compact == (event->oldSize().width() < 980)) return;
  sidebarToggle->setChecked(compact);
  sidebarToggle->setFixedWidth(compact ? 18 : 24);
  body->setContentsMargins(compact ? QMargins(4, 0, 4, 2) : QMargins(14, 4, 14, 10));
  body->setSpacing(compact ? 4 : 14);
  dockLayout->setContentsMargins(compact ? QMargins(2, 4, 2, 4) : QMargins(7, 8, 7, 8));
  for (int i = 0; i < dockLayout->count(); ++i)
    dockLayout->itemAt(i)->widget()->setFixedSize(compact ? QSize(36, 36) : QSize(44, 44));
  findChild<TopBar *>()->layout()->setContentsMargins(compact ? QMargins(8,2,8,2) : QMargins(22,12,16,12));
}

MainWindow::~MainWindow() {
  qApp->removeEventFilter(this);
  if (activeTheme.colors && ThemeColors::active == &*activeTheme.colors) {
    ThemeColors::active = nullptr;
  }
  if (originalToolTips) {
    QToolTip::setPalette(*originalToolTips);
  }
}

QString MainWindow::composedStyle(const QString &themeStyle,
                                  const std::optional<ThemeColors> &colors) {
  LauncherTheme::Theme theme;
  theme.sheet = themeStyle;
  theme.colors = colors;
  return composedStyle(theme);
}

QString MainWindow::composedStyle(const LauncherTheme::Theme &theme) {
  if (theme.isNative())
    return {};
  const auto &themeStyle = theme.sheet;
  const auto palette = theme.palette();
  auto sheet = launcherStyle(palette, theme.colors ? &*theme.colors : nullptr);
  if (!theme.colors && theme.overridesPalette()) {
    // Qt 样式表中的 palette(...) 会从应用取色，固定模式需显式使用窗口配色。
    sheet.prepend(QStringLiteral("QWidget { color: %1; selection-background-color: %2; "
                                 "selection-color: %3; } QWidget:disabled { color: %4; }")
                      .arg(palette.windowText().color().name(), palette.highlight().color().name(),
                           palette.highlightedText().color().name(),
                           palette.color(QPalette::Disabled, QPalette::Text).name()));
    sheet.replace("palette(base)", palette.base().color().name());
    sheet.replace("palette(text)", palette.text().color().name());
    sheet.replace("palette(button-text)", palette.buttonText().color().name());
    sheet.replace("palette(highlight)", palette.highlight().color().name());
  }
  if (!themeStyle.isEmpty())
    sheet += '\n' + themeStyle;
  // 主题可以改变单张卡片的样式，列表和标签页之间保留壁纸。
  sheet += QStringLiteral(R"(
    QWidget#launcherBar { background: transparent; border: none; }
    QWidget#launcherBar QToolButton#launcherBrand { font-size: 20px; font-weight: 800; }
    QWidget#launcherBar QToolButton:checked { background: palette(midlight); border-radius: 10px; }
    QWidget#launcherPages, QWidget#themePage, QFrame#downloadListCard,
    QTabWidget#managementTabs::pane, QTabWidget#resourceManagementTabs::pane, QListWidget#themeLibrary,
    QListWidget#resourceProjects, QListWidget#resourceVersions,
    QTableView#installedModsTable, QTableView#instanceResourcesTable {
      background: transparent; border: none; padding: 0;
    }
    QFrame#cardStrip, QFrame#downloadOverview, QFrame#resourceSearchPanel,
    QFrame#resourceActions, QFrame#resourceProjectCard, QFrame#themeHeading,
    QFrame#themeSamplePanel, QFrame#settingsPanel, QFrame#downloadTaskCard {
      background: transparent;
    }
  )");
  return sheet;
}

void MainWindow::setWallpaperTransparency(int percent) {
  wallpaper->setTransparency(percent);
}

void MainWindow::setWallpaper(const QImage &image) {
  wallpaper->setImage(image);
}

void MainWindow::setVisualEffect(VisualEffect effect) {
  wallpaper->setVisualEffect(effect);
}

void MainWindow::setTheme(const LauncherTheme::Theme &theme) {
  const bool hadPalette = activeTheme.overridesPalette();
  // 不改 QApplication 的平台调色板。恢复默认时可以立即使用最新的系统明暗设置。
  if (theme.overridesPalette() && !hadPalette) {
    originalToolTips = QToolTip::palette();
  }
  // 旧 QSS 在解除 polish 时会还原旧 palette。先卸下旧规则，再安装新配色。
  if (hadPalette || theme.overridesPalette())
    setStyleSheet({});
  activeTheme = theme;
  const auto &activeColors = activeTheme.colors;
  ThemeColors::active = activeColors ? &*activeColors : nullptr;
  LauncherIcon::paletteSource = activeTheme.overridesPalette() ? this : nullptr;
  if (activeTheme.overridesPalette()) {
    const auto palette = activeTheme.palette();
    setPalette(palette);
    QToolTip::setPalette(palette);
  } else if (hadPalette) {
    setPalette(QPalette{});
    QToolTip::setPalette(*originalToolTips);
    originalToolTips.reset();
  }
  setStyleSheet(composedStyle(activeTheme));
  if (refreshPanels) refreshPanels();
}

bool MainWindow::eventFilter(QObject *object, QEvent *event) {
  // Qt 默认不把父控件的调色板传给独立窗口。只处理本启动器的子对话框和菜单。
  if (event->type() == QEvent::Polish || event->type() == QEvent::Show) {
    auto *popup = qobject_cast<QWidget *>(object);
    if (popup && popup->isWindow() && popup != this) {
      for (auto *owner = popup->parentWidget(); owner; owner = owner->parentWidget())
        if (owner == this) {
          if (activeTheme.overridesPalette())
            popup->setAttribute(Qt::WA_WindowPropagation);
          if (!activeTheme.isNative() && qobject_cast<QDialog *>(popup)) {
            // 让窗口调色板只填充一次。额外的样式背景会叠加同一层半透明底色。
            popup->setAttribute(Qt::WA_TranslucentBackground);
            popup->setAttribute(Qt::WA_NoSystemBackground, false);
            popup->setAttribute(Qt::WA_StyledBackground, false);
          }
          // 菜单和下拉列表是独立窗口，首次显示前需启用带透明通道的绘制表面。
          if (!activeTheme.isNative() && popup->windowType() == Qt::Popup &&
              (qobject_cast<QMenu *>(popup) || qobject_cast<QComboBox *>(popup->parentWidget())))
            popup->setAttribute(Qt::WA_TranslucentBackground);
          break;
        }
    }
  }
  return QWidget::eventFilter(object, event);
}

bool MainWindow::event(QEvent *event) {
  // 首次显示前由外观设置中心应用保存的选择。独立使用主窗时才补上默认样式。
  if (event->type() == QEvent::Polish && styleSheet().isEmpty() && !activeTheme.isNative())
    setStyleSheet(composedStyle(activeTheme));
  // 等系统调色板传递到各控件后再刷新派生色。
  if (event->type() == QEvent::ApplicationPaletteChange)
    QTimer::singleShot(0, this, [this] {
      if (!activeTheme.overridesPalette() && !activeTheme.isNative())
        setStyleSheet(composedStyle(activeTheme));
      if (refreshPanels) refreshPanels();
    });
  return QWidget::event(event);
}

MainWindow::MainWindow(TabManager &tabManager, QWidget *parent)
    : QWidget(parent, Qt::Window | Qt::FramelessWindowHint) {
  setAttribute(Qt::WA_TranslucentBackground);
  qApp->installEventFilter(this);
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
  if (tabManager.banner) layout->addWidget(tabManager.banner);

  auto *pages = new QScrollArea(this);
  pages->setFrameShape(QFrame::NoFrame);
  pages->setWidgetResizable(true);
  auto *pageContainer = new QWidget;
  pageContainer->setObjectName("launcherPages");
  auto *pageContainerLayout = new PageLayout(pageContainer);
  pages->setWidget(pageContainer);
  pages->viewport()->setAutoFillBackground(false);
  pageContainer->setAutoFillBackground(false);
  body = new QHBoxLayout;
  body->setContentsMargins(14, 4, 14, 10);
  body->setSpacing(14);
  auto *dock = new QFrame(this);
  dock->setObjectName("functionDock");
  dockLayout = new QVBoxLayout(dock);
  dockLayout->setContentsMargins(7, 8, 7, 8);
  dockLayout->setSpacing(5);
  tabManager.setupDock(dockLayout);
  body->addWidget(dock, 0, Qt::AlignVCenter);
  body->addWidget(pages, 1);
  layout->addLayout(body, 1);
  auto *side = new InstanceSidebar(this);
  side->setFrameShape(QFrame::NoFrame);
  side->setWidgetResizable(true);
  side->setObjectName("instanceSidebar");
  side->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  if (tabManager.sidebar) {
    side->setWidget(tabManager.sidebar);
    tabManager.sidebar->setAutoFillBackground(false);
    tabManager.sidebar->layout()->setContentsMargins(12, 16, 12, 14);
  }
  body->addWidget(side);
  auto *toggle = sidebarToggle = new QToolButton(this);
  toggle->setObjectName("sidebarToggle");
  toggle->setToolTip(tr("展开或收起实例库"));
  toggle->setAccessibleName(toggle->toolTip());
  toggle->setFixedSize(24, 48);
  toggle->setCheckable(true);
  toggle->setArrowType(Qt::RightArrow);
  body->insertWidget(2, toggle, 0, Qt::AlignVCenter);
  const auto updateSide = [=, &tabManager, this] {
    auto *page = pageContainerLayout->currentWidget();
    const bool enabled = tabManager.sidebar && tabManager.sidebarPages.contains(page);
    toggle->setVisible(enabled);
    toggle->setArrowType(toggle->isChecked() ? Qt::LeftArrow : Qt::RightArrow);
    side->setVisible(enabled && !toggle->isChecked());
    if (refreshPanels) refreshPanels();
  };
  pages->setObjectName("workspace");
  connect(toggle, &QToolButton::toggled, this, updateSide);
  connect(pageContainerLayout, &QStackedLayout::currentChanged, this, updateSide);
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
  updateSide();
  side->viewport()->setAutoFillBackground(false);
  auto *banner = tabManager.banner;
  auto *controls = pageContainer->findChild<QWidget *>("launchControls");
  wallpaper = new zml::render::Wallpaper(this, topBar, dock, side, pages, banner, toggle, notice, controls);
  // Native mode uses platform widgets, including the home page's local text and launch controls.
  QList<QPair<QPointer<QWidget>, QString>> homeStyles;
  if (auto *home = pageContainer->findChild<QWidget *>("launchHome"))
    for (auto *child : home->findChildren<QWidget *>())
      if (!child->styleSheet().isEmpty())
        homeStyles.append({child, child->styleSheet()});
  refreshPanels = [this, side, dock, pages, banner, toggle, pageContainerLayout,
                   notice, homeStyles] {
    // 原生主题不加载卡片样式，保留正文底色以保证可读性。
    auto *page = pageContainerLayout->currentWidget();
    const bool nativePanel = activeTheme.isNative() && page && page->objectName() != "launchHome";
    pages->setProperty("glass", page && (nativePanel || !page->property("standaloneCards").toBool()));
    auto fill = palette().window().color();
    const auto tint = [&fill](int alpha) {
      fill.setAlpha(alpha);
      return fill.name(QColor::HexArgb);
    };
    const auto apply = [native = activeTheme.isNative()](QWidget *widget, const QString &sheet) {
      if (!widget) return;
      const auto desired = native ? QString{} : sheet;
      if (widget->styleSheet() != desired) widget->setStyleSheet(desired);
    };
    for (const auto &[widget, sheet] : homeStyles)
      apply(widget, sheet);
    pages->viewport()->setAutoFillBackground(nativePanel);
    apply(notice, "color:#c6d1db;background:rgba(5,16,29,70);border-radius:8px;padding:2px;");

    if (banner)
      apply(banner, QString("QFrame#gettingStartedStep {background:%1; border-radius:10px;}").arg(tint(202)));
    apply(toggle, QString(
        "QToolButton {background:%1;border:none;border-radius:12px;padding:0;}"
        "QToolButton:hover {background:palette(midlight);}"
        "QToolButton:focus {border:2px solid palette(text);}").arg(tint(185)));
    apply(dock, QString(
        "QFrame#functionDock {background:%1; border:1px solid #55ffffff; border-radius:20px;}"
        "QToolButton {background:transparent;border:none;border-radius:13px;}"
        "QToolButton:hover {background:palette(midlight);}"
        "QToolButton:focus {border:2px solid palette(text);}"
        "QToolButton:checked {background:palette(highlight);}").arg(tint(178)));
    apply(side, QString(
        "QScrollArea#instanceSidebar {background:%1;border:1px solid #55ffffff;border-radius:17px;}"
        "QScrollArea#instanceSidebar QTreeWidget {background:transparent;}").arg(tint(174)));
    apply(pages, pages->property("glass").toBool() ? QString(
        "QScrollArea#workspace {background:%1; border-radius:16px; padding:3px;}").arg(tint(183)) : QString{});
  };
  refreshPanels();
  connect(topBar, &TopBar::switchPage, this,
          [pageContainerLayout, pages, &tabManager](int tabId) {
            pageContainerLayout->setCurrentWidget(
                tabManager.tabContents[tabId]);
            pageContainerLayout->invalidate();
            pages->horizontalScrollBar()->setValue(0);
            pages->verticalScrollBar()->setValue(0);
          });
}
