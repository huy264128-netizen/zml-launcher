#pragma once

#include "Account/OAuth.hpp"
#include "AppContext/AppContext.hpp"
#include "GameRunner/RunSessionManager.hpp"
#include "File/HardLink.hpp"
#include "Gui/AccountsSettingsSection.hpp"
#include "Gui/JavaRuntimeDialog.hpp"
#include "Gui/TabManager.hpp"
#include <QWidget>
#include <optional>
#include <functional>

class JvmArgumentsPage;
class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class RunSessionsWidget;
class QMessageBox;
class QPushButton;
class GameInstaller;
class DownloadManager;
class QDialog;
class QProgressDialog;
class QStackedWidget;
class QTabBar;
class QToolButton;
class QScrollArea;
class QVBoxLayout;
class GettingStartedStep;
class InstanceManagementPage;
class LaunchDiagnosticsDialog;
class ServerDialog;
class LauncherUpdater;
class SkinService;

// 启动页；context 和 downloads 必须比页面存活更久。
class HomePage final : public QWidget {
    Q_OBJECT
public:
    HomePage(AppContext &context, DownloadManager &downloads, QWidget *parent = nullptr,
             GameInstaller *managementInstaller = nullptr, TabManager *navigation = nullptr);
    [[nodiscard]] InstanceManagementPage *instancePanel() const { return management; }
    void setPlayerSkin(QUuid player, const QImage &skin);
    ~HomePage() override;
    [[nodiscard]] RunSessionManager &runSessions() const { return *sessions; }
    [[nodiscard]] LauncherUpdater *launcherUpdater() const { return updater; }
    [[nodiscard]] SkinService *settingsSkinService() const { return settingsSkins; }
    [[nodiscard]] bool isClosing() const { return closing || bool(exitPrompt); }
    [[nodiscard]] bool canModifyGlobalSettings() const;
    [[nodiscard]] bool canStartSession() const {
        return !navigationBusy() && !loadingAccounts && !savingAccounts &&
               !(storageLeaseActive && storageLeaseActive());
    }
    [[nodiscard]] QString currentMinecraftDirectory() const;
    [[nodiscard]] QString selectedInstanceDirectory() const;
    bool openInstanceSettingsFor(const QString &root, const QString &game, const FileIdentity &identity);
    void refreshInstances(const DotMinecraft &root, const QString &restoredName);
    void setCloseGuard(std::function<bool()> pending) { backgroundActive = std::move(pending); }
    void setStorageLeaseGuard(std::function<bool()> reserved) { storageLeaseActive = std::move(reserved); }

    [[nodiscard]] AccountsSettingsSection::Access accountsSettingsAccess() const;
    bool startSettingsAuth(QUuid request, QUuid target, AccountsSettingsSection::AuthDone done);
    bool cancelSettingsAuth(QUuid request);
    bool removeSettingsAccount(QUuid target, std::function<void(bool)> done);
    bool retryOnlineProfilesLoad();
    void applyGeneralSettingsChange();
    void applyJavaSettingsChange();
    void applyDefaultAccountChange();
    void notifyLauncherSettingsChanged();
    void notifySettingsAccessChanged();

public slots:
    void reloadDirectory(const QString &path);
    void openLauncherSettings();
    void showGettingStarted();
    void refreshLaunchOptions();

signals:
    void gameDirectorySaved(const QString &path);
    void settingsRequested(const QString &categoryKey);
    void settingsAccessChanged();
    void launcherSettingsChanged();
    void accountsStateChanged();
    void javaRuntimeAdded(const QString &home);
    void selectedInstanceChanged(const QString &gameDirectory);

protected:
    void showEvent(QShowEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void directoryLoaded();
    [[nodiscard]] bool directoryMatchesInput() const;
    void updateGettingStarted();
    void showLaunchSettings();
    void rebuildVersionList();
    void selectVersion();
    void refreshJava(bool scan);
    void openJavaRuntime(QWidget *parent, int major, JavaRuntimeDialog::Mode mode, const QUuid &runId = {});
    void nextJavaRequest();
    void editJvmArguments();
    void copyLaunchCommand();
    bool saveLaunchSettings(RunSessionManager::Reservation held = {});
    void updateJavaHint();
    [[nodiscard]] QString effectiveJavaSelection() const;
    void refreshOnlineAccounts(const QUuid &selectUuid = {});
    [[nodiscard]] QString accountHint() const;
    [[nodiscard]] bool isBusy() const;
    [[nodiscard]] bool navigationBusy() const;
    [[nodiscard]] bool canLaunchSelected() const;
    [[nodiscard]] RunSession *selectedRun() const;
    void refreshSession(RunSession *session);
    void nextRefresh();
    void updatePlayer();
    void updateActions();
    void connectAuthentication();
    void cancelAuthentication();
    void openDiagnostics();
    void refreshDiagnosticsPage();
    void repairDiagnosticsVersion(const std::shared_ptr<const Version> &snapshot);
    GameInstaller &homeInstaller();
    void openServers();
    void refreshServersPage(bool reloadBookmarks);
    void joinServer(const QString &address);
    void launchGame(const QString &server = {});
    void setLaunchStatus(const QString &message);
    void showError(const QString &message, const QString &path = {});
    AppContext &context;
    DownloadManager &downloads;
    InstanceManagementPage *management;
    TabManager *workspace = nullptr;
    void registerWorkspace(TabManager &tabs, QWidget *panel);
    QHash<QUuid, QIcon> avatars;
    QHash<QUuid, SkinService *> avatarRequests;
    void fetchAvatar(QUuid player, const QJsonValue &skins);
    void updateAvatar();
    QLabel *heroTitle = nullptr;
    QLabel *heroDetails = nullptr;
    // 实例树和启动设置始终使用同一个目录，切换目录由实例面板负责。
    std::optional<DotMinecraft> &minecraft;
    RunSessionManager *sessions;
    RunSessionsWidget *sessionViews;
    MinecraftAuthSession *authSession;
    LauncherUpdater *updater;
    SkinService *settingsSkins;
    bool loadingAccounts = true;
    bool onlineLoadFailed = false;
    bool reloadingAccounts = false;
    bool savingAccounts = false;
    QUuid settingsAuthRequest;
    QUuid settingsAuthTarget;
    AccountsSettingsSection::AuthDone settingsAuthDone;
    struct RefreshRequest { QUuid runId, account; };
    struct JavaRequest { QUuid runId; int major; bool updating; };
    QList<RefreshRequest> refreshQueue;
    RefreshRequest refreshing;
    QList<JavaRequest> javaQueue;
    QPointer<JavaRuntimeDialog> javaPrompt;
    QPointer<QWidget> closeWindow;
    QPointer<QMessageBox> exitPrompt;
    bool closing = false;
    bool closeScheduled = false;
    QString pendingReload;
    std::function<bool()> backgroundActive;
    std::function<bool()> storageLeaseActive;
    QPointer<QProgressDialog> closeProgress;
    [[nodiscard]] bool pendingWork() const;
    void continueClosing();
    void handleOnlineProfilesReady(bool ok, const QString &err);
    GameInstaller *installer = nullptr;
    std::shared_ptr<Version> repairTarget;
    QMetaObject::Connection repairDownloads;
    TabManager contentTabs;
    GettingStartedStep *guide;
    QToolButton *guideButton;
    QTabBar *homeTabs = nullptr;
    QStackedWidget *homeStack = nullptr;
    QScrollArea *launchSettingsScroll;
    QWidget *launchSettingsPage = nullptr;
    ServerDialog *serverPage = nullptr;
    bool serverTargetCaptured = false;
    QString serverTargetPath;
    QString serverAccountId;
    LaunchDiagnosticsDialog *diagnosticsPage = nullptr;
    JvmArgumentsPage *jvmPage = nullptr;
    QPushButton *editArguments;
    QPushButton *exportCommand;
    QPushButton *saveSettings;
    QLabel *settingsStatus;
    QWidget *settings;
    QLineEdit *gameRoot;
    QComboBox *versions;
    QComboBox *onlineAccounts;
    QLabel *authStatus;
    QComboBox *java;
    QLabel *javaAutoHint;
    QCheckBox *graalVM;
    QCheckBox *sandboxMode;
#ifdef Q_OS_LINUX
    QCheckBox *primeRun;
#endif
    QComboBox *backend;
    QLabel *uuid;
    QLabel *workingDirectory;
    QLabel *backendNote;
    QLabel *launchHint;
    QLabel *status;
    QLabel *error;
    QPushButton *launch;
};
