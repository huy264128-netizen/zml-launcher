#pragma once

#include "Gui/LauncherTheme.hpp"
#include <QWidget>
#include <functional>
#include <optional>

class AppContext;
class MainWindow;
class TabManager;
class TopBar;
class QBoxLayout;
class QTabBar;
class QLabel;
class QListWidget;
class QPushButton;
class QScrollArea;
class ThemePreview;

// 顶栏和常规设置共用一个独立页面。候选仅影响预览，成功写盘后再切换主窗。
class ThemePage final : public QWidget {
  Q_OBJECT

public:
  struct Services {
    std::function<bool()> canSave;
    std::function<void()> notifyChanged;
  };
  ThemePage(TabManager &tabs, AppContext &context, Services services);
  void attach(MainWindow &window, bool skipStartupTheme = false);
  const LauncherTheme::Theme &current() const { return applied; }
  QString notice() const { return startupNotice + wallpaperNotice; }
  void open();

signals:
  void currentChanged();

protected:
  void showEvent(QShowEvent *event) override;
  void resizeEvent(QResizeEvent *event) override;
  bool event(QEvent *event) override;

private:
  enum class Phase { Ready, Choosing, Importing, Saving };
  void build();
  void updateWallpaper(const QImage &image);
  void refreshPreview();
  void arrange();
  void phaseChanged(Phase next);
  void group(const QString &title);
  void addCard(const QString &key, LauncherTheme::Source source);
  void rebuild(const QString &preferred);
  void select();
  bool allowed(QLabel *message = nullptr);
  void browse();
  void save();
  void cancel();
  void display(LauncherTheme::Theme theme);

  TabManager &tabs;
  AppContext &context;
  Services services;
  MainWindow *host = nullptr;
  TopBar *bar = nullptr;
  LauncherTheme::Theme applied;
  QString startupNotice, wallpaperNotice;
  const QDir profile;
  QString baseline;
  std::optional<LauncherTheme::Theme> candidate;
  Phase phase = Phase::Ready;
  QBoxLayout *content = nullptr;
  QListWidget *list = nullptr;
  QScrollArea *sampleArea = nullptr;
  ThemePreview *preview = nullptr;
  QImage currentWallpaper;
  QLabel *wallpaperPreview = nullptr;
  QLabel *caption = nullptr, *status = nullptr, *currentLabel = nullptr;
  QLabel *details = nullptr, *previewLogo = nullptr;
  QTabBar *navigation = nullptr;
  QPushButton *importButton = nullptr, *restore = nullptr, *apply = nullptr;
};
