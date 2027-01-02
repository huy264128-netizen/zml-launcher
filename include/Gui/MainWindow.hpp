#pragma once
#include "AppContext/VisualEffect.hpp"
#include "Gui/LauncherTheme.hpp"
#include <optional>
#include <QCoreApplication>
#include <QBoxLayout>
#include <QtWidgets>
class TabManager;
namespace zml::render { class Wallpaper; }
// 无边框主窗口：组合顶部栏与可切换的页面容器。
class MainWindow : public QWidget {
  Q_DECLARE_TR_FUNCTIONS(MainWindow)
public:
  // tabManager 在窗口存活期间必须保持有效。
  explicit MainWindow(TabManager &tabManager, QWidget *parent = nullptr);
  ~MainWindow() override;
  static QString composedStyle(const QString &themeStyle = {},
                               const std::optional<ThemeColors> &colors = {});
  static QString composedStyle(const LauncherTheme::Theme &theme);
  void setTheme(const LauncherTheme::Theme &theme);
  void setWallpaperTransparency(int percent);
  void setWallpaper(const QImage &image);
  void setVisualEffect(VisualEffect effect);

protected:
  void paintEvent(QPaintEvent *) override;
  void resizeEvent(QResizeEvent *) override;
  bool event(QEvent *event) override;
  bool eventFilter(QObject *object, QEvent *event) override;

private:
  zml::render::Wallpaper *wallpaper;
  QHBoxLayout *body;
  QVBoxLayout *dockLayout;
  QToolButton *sidebarToggle = nullptr;
  std::function<void()> refreshPanels;
  LauncherTheme::Theme activeTheme;
  std::optional<QPalette> originalToolTips;
};
