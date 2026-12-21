#pragma once

#include "Account/OAuth.hpp"
#include "AppContext/AppContext.hpp"
#include "GameRunner/OfflineLaunchController.hpp"
#include "Gui/TabManager.hpp"
#include "Download/DownloadTask.hpp"
#include <QStringConverter>
#include <QWidget>
#include <optional>

class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class GameInstaller;
class DownloadManager;
class QDialog;
class QVBoxLayout;
class InstanceTreeWidget;
class DownloadListWidget;

// 启动页；context 和 downloads 必须比页面存活更久。
class HomePage final : public QWidget {
    Q_OBJECT
public:
    HomePage(AppContext &context, DownloadManager &downloads, QWidget *parent = nullptr);
    ~HomePage() override;

public slots:
    void reloadDirectory(const QString &path);
    void addDownloadTask(DownloadTaskPtr task);

private:
    void loadDirectory();
    void selectVersion();
    void scanJava();
    void updateJavaHint();
    [[nodiscard]] QString effectiveJavaSelection() const;
    void refreshOnlineAccounts(const QUuid &selectUuid = {});
    [[nodiscard]] bool isBusy() const;
    void updatePlayer();
    void updateActions();
    void signInMicrosoftAccount();
    void refreshMicrosoftAccount();
    void removeMicrosoftAccount();
    void launchGame();
    void launchWithOnlineProfile(const MicrosoftOnlineProfile &profile);
    void showError(const QString &message, const QString &path = {});
    void appendLog(const QByteArray &bytes);
    AppContext &context;
    DownloadManager &downloads;
    std::optional<DotMinecraft> minecraft;
    OfflineLaunchController *controller;
    MinecraftAuthSession *authSession;
    bool loadingAccounts = true;
    bool savingAccounts = false;
    bool pendingOnlineLaunch = false;
    GameInstaller *installer = nullptr;
    TabManager contentTabs;
    QWidget *directoryControls;
    QWidget *treeContainer;
    QVBoxLayout *treeLayout;
    InstanceTreeWidget *instanceTree = nullptr;
    DownloadListWidget *downloadList;
    QDialog *settingsDialog;
    QWidget *settings;
    QLineEdit *gameRoot;
    QComboBox *versions;
    QComboBox *onlineAccounts;
    QPushButton *signInOnline;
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
    QPlainTextEdit *logs;
    QStringDecoder logDecoder{QStringDecoder::Utf8};
};
