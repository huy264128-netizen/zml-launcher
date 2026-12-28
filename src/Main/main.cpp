#include "GameRunner/JniProcessGameRunner.hpp"
#include "GameRunner/NativeImageGameRunner.hpp"
#include "AppContext/AppContext.hpp"
#include "Download/AriaManager.hpp"
#include "Gui/LauncherPages.hpp"
#include "Gui/LauncherStyle.hpp"
#include "Gui/LauncherTranslations.hpp"
#include "Gui/HomePage.hpp"
#include "Gui/MainWindow.hpp"
#include "Gui/ThemePage.hpp"
#include "Gui/TabManager.hpp"
#include "InstallVersion/GameInstaller.hpp"
#include <QApplication>
#include <QIcon>
#include <QTimer>

int main(int argc, char *argv[]) {
  if (NativeImageGameRunner::isHost(argc, argv))
    return NativeImageGameRunner::runHost(argc, argv);
  if (JniProcessGameRunner::isHost(argc, argv))
    return JniProcessGameRunner::runHost(argc, argv);
  QApplication app(argc, argv);
  QApplication::setStyle(new LauncherStyle);
  QCoreApplication::setApplicationName("ZML Launcher");
  QApplication::setWindowIcon(QIcon(QStringLiteral(":/assets/zml.png")));
#ifdef Q_OS_LINUX
  QGuiApplication::setDesktopFileName(QStringLiteral("zml"));
#endif
  LauncherTranslations translations;
  AppContext context;
  translations.install(context.settings.language);
  AriaManager downloads;
  GameInstaller managementInstaller(downloads, nullptr, false);
  TabManager tabManager;
  auto *home = registerLauncherPages(tabManager, context, downloads, managementInstaller);
  auto *themes = new ThemePage(tabManager, context,
      {.canSave = [home] { return home->canModifyGlobalSettings(); },
       .notifyChanged = [home] { home->notifyLauncherSettingsChanged(); }});
  MainWindow mainWindow(tabManager);
  themes->attach(mainWindow, app.arguments().contains("--no-theme"));
  mainWindow.show();
  if (context.requireInit) QTimer::singleShot(0, home, &HomePage::openLauncherSettings);
  return app.exec();
}
