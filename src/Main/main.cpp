#include "GameRunner/JniProcessGameRunner.hpp"
#include "Account/OAuth.hpp"
#include "Main/JniHostCli.hpp"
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

#ifdef Q_OS_LINUX
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QStandardPaths>

namespace {
bool ensureDesktopEntry() {
  const auto applications = QStandardPaths::writableLocation(QStandardPaths::ApplicationsLocation);
  if (applications.isEmpty()) return false;
  const auto path = QDir(applications).filePath("zml.desktop");
  const auto installed = QStandardPaths::locate(QStandardPaths::ApplicationsLocation, "zml.desktop");
  // 发行包和用户自己创建的入口由原安装者维护。
  if (!installed.isEmpty() && installed != path) return true;

  const QByteArray header = "[Desktop Entry]\nType=Application\nName=ZML Launcher\n"
                            "NoDisplay=true\nTerminal=false\nX-ZML-Portable=true\nExec=";
  QByteArray previous;
  const QFileInfo entry(path);
  if (entry.isSymLink()) return entry.isFile();
  if (entry.exists()) {
    QFile file(path);
    if (!entry.isFile() || !file.open(QIODevice::ReadOnly)) return false;
    previous = file.read(65536);
    if (!previous.startsWith(header)) return true;
  }

  // Qt 在构造 QApplication 时就可能请求 Portal 注册，此时还不能调用 applicationFilePath()。
  auto exe = QFileInfo(QStringLiteral("/proc/self/exe")).canonicalFilePath();
  if (exe.isEmpty() || exe.contains('\n') || exe.contains('\r')) return false;
  // Exec 先按桌面文件格式反转义，再解析引号与字段代码，不经过 shell。
  exe.replace('\\', "\\\\").replace('"', "\\\"").replace('$', "\\$").replace('`', "\\`");
  exe.replace('\\', "\\\\").replace('%', "%%");
  // GIO 在展开 %% 前检查首个程序是否存在。仅含 % 的路径需放在参数位置。
  const auto content = header + (exe.contains('%') ? "/usr/bin/env -- \"" : "\"") + exe.toUtf8() + "\"\n";
  if (previous == content) return true;
  if (!QDir().mkpath(applications)) return false;
  QSaveFile output(path);
  return output.open(QIODevice::WriteOnly) && output.write(content) == content.size() && output.commit();
}
}
#endif

#include "GameRunner/GameProcess.hpp"
int main(int argc, char *argv[]) {
#ifdef ZML_SANDBOX
    if (const int result = sandboxHelper()) return result > 0 ? 0 : 1;
#endif
  if (NativeImageGameRunner::isHost(argc, argv))
    return NativeImageGameRunner::runHost(argc, argv);
  if (JniProcessGameRunner::isHost(argc, argv))
    return JniProcessGameRunner::runHost(argc, argv);
  if (JniHostCli::requested(argc, argv)) {
    QCoreApplication app(argc, argv);
    AriaManager downloads;
    MinecraftAuthSession auth;
    return JniHostCli::run(app, downloads, auth);
  }
#ifdef Q_OS_LINUX
  if (!ensureDesktopEntry())
    qWarning("ZML: could not prepare the user desktop entry for portal registration.");
  QGuiApplication::setDesktopFileName(QStringLiteral("zml"));
#endif
  QApplication app(argc, argv);
  QApplication::setStyle(new LauncherStyle);
  QCoreApplication::setApplicationName("ZML Launcher");
  QApplication::setWindowIcon(QIcon(QStringLiteral(":/assets/zml.png")));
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
