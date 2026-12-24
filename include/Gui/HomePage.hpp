#pragma once

#include "Account/OAuth.hpp"
#include "AppContext/AppContext.hpp"
#include "GameRunner/OfflineLaunchController.hpp"
#include "Gui/TabManager.hpp"
#include "Download/DownloadTask.hpp"
#include <QWidget>
#include <optional>

class QComboBox;
class QLabel;
class QLineEdit;
class GameLogWidget;
class QPushButton;
class GameInstaller;
class DownloadManager;
class QDialog;
class QVBoxLayout;
class InstanceTreeWidget;
class DownloadListWidget;
class LauncherSettingsDialog;

// 启动页；context 和 downloads 必须比页面存活更久。
class HomePage final : public QWidget {
    Q_OBJECT
public:
    HomePage(AppContext &context, DownloadManager &downloads, QWidget *parent = nullptr);
    ~HomePage() override;

public slots:
    void reloadDirectory(const QString &path);
    void addDownloadTask(DownloadTaskPtr task);
    void openLauncherSettings();
    void refreshLaunchOptions();

signals:
    void gameDirectorySaved(const QString &path);

private:
    void loadDirectory();
    void selectVersion();
    void refreshJava(bool scan);
    void editJvmArguments();
    bool saveLaunchSettings();
    void updateJavaHint();
    [[nodiscard]] QString effectiveJavaSelection() const;
    void refreshOnlineAccounts(const QUuid &selectUuid = {});
    [[nodiscard]] bool isBusy() const;
    void updatePlayer();
    void updateActions();
    void connectAuthentication();
    void cancelAuthentication();
    void signInMicrosoftAccount();
    void refreshMicrosoftAccount();
    void removeMicrosoftAccount();
    void openDiagnostics();
    GameInstaller &homeInstaller();
    void openServers();
    void launchGame(const QString &server = {});
    void launchWithOnlineProfile(const MicrosoftOnlineProfile &profile, const QString &server);
    void showError(const QString &message, const QString &path = {});
    AppContext &context;
    DownloadManager &downloads;
    std::optional<DotMinecraft> minecraft;
    OfflineLaunchController *controller;
    MinecraftAuthSession *authSession;
    bool loadingAccounts = true;
    bool savingAccounts = false;
    std::optional<QString> pendingOnlineLaunch; // 刷新期间保留本次加入地址，空字符串表示普通启动。
    GameInstaller *installer = nullptr;
    std::shared_ptr<Version> repairTarget;
    QString lastLaunchDirectory;
    std::optional<int> lastExit;
    TabManager contentTabs;
    QWidget *directoryControls;
    QWidget *treeContainer;
    QVBoxLayout *treeLayout;
    InstanceTreeWidget *instanceTree = nullptr;
    DownloadListWidget *downloadList;
    QDialog *settingsDialog;
    QPointer<LauncherSettingsDialog> launcherSettings;
    QPushButton *openDefaults;
    QPushButton *editArguments;
    QPushButton *saveSettings;
    QLabel *settingsStatus;
    QWidget *settings;
    QLineEdit *gameRoot;
    QComboBox *versions;
    QComboBox *onlineAccounts;
    QPushButton *signInOnline;
    QPushButton *cancelLogin;
    QPushButton *refreshOnline;
    QPushButton *removeOnline;
    QLabel *authStatus;
    QComboBox *java;
    QLabel *javaAutoHint;
    QComboBox *backend;
    QLabel *uuid;
    QLabel *workingDirectory;
    QLabel *backendNote;
    QLabel *status;
    QLabel *error;
    QPushButton *launch;
    QPushButton *stop;
    GameLogWidget *logs;
};
