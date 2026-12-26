#pragma once

class AppContext;
class DownloadManager;
class GameInstaller;
class HomePage;
class TabManager;

// 注册真实主窗口的标签和跨页信号，引用对象由调用者持有直到窗口销毁。
HomePage *registerLauncherPages(TabManager &tabManager, AppContext &context, DownloadManager &downloads,
                                GameInstaller &managementInstaller);
