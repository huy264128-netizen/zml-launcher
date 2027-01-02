#pragma once
#include "File/HardLink.hpp"
#include "GameInstance/dotMinecraft.hpp"
#include "Download/DownloadTask.hpp"
#include "ModSource/ModInfo.hpp"
#include <QWidget>
#include <array>
#include <optional>

struct Modpack;
class PackImport;
class AppContext;
namespace zml::automation { class InstanceAutomation; }
class GameInstaller;
class InstanceTreeWidget;
class InstalledModsWidget;
class InstanceResourcesWidget;
class InstanceSettingsForm;
class QScrollArea;
class QTabWidget;
class TabManager;
class QComboBox;
class QLineEdit;
class QCheckBox;
class QLabel;
class QPushButton;
class QHBoxLayout;
class QVBoxLayout;
class QShowEvent;
class QTemporaryDir;

// context/installer 必须比页面存活更久。页面只持有自己的 DotMinecraft 快照。
class InstanceManagementPage final : public QWidget {
    Q_OBJECT
public:
    InstanceManagementPage(AppContext &context, GameInstaller &installer, QWidget *parent = nullptr,
                           TabManager *workspace = nullptr);
    ~InstanceManagementPage() override;
    int heightForWidth(int width) const override;
    static QDir defaultMinecraftDirectory();
    zml::automation::InstanceAutomation &automation() const { return *policies; }
    [[nodiscard]] bool hasActiveWork() const;
    [[nodiscard]] QString currentMinecraftDirectory() const;
    [[nodiscard]] QString selectedInstanceDirectory() const;
    void rescanRootsForStorage(const QStringList &roots);
    bool openLifecycleFor(const QString &root, const QString &game, const FileIdentity &identity,
                          QWidget *parent, bool snapshots = false);
    bool openAutomationFor(const QString &root, const QString &game, const FileIdentity &identity, QWidget *parent);
    void syncWatchers();
    bool addMinecraftDirectory(const QDir &directory);
    void refreshInstances(const DotMinecraft &root, const QString &restoredName);
    void importOnlineModpack(const QString &sourceId, const ModFile &file);

public slots:
    void refreshMods(const QString &gameDirectory);
    void refreshResources(const QString &gameDirectory);
    void selectDirectory(const QString &path);
    void newInstance();
    void importModpack(const QString &path, const QString &requestedName = {});

signals:
    void directoryLoaded();
    void treeInstanceSelected(const QString &name);
    void downloadModsRequested(const QString &gameDirectory);
    void downloadResourcesRequested(const QString &gameDirectory, ResourceKind kind, const QString &world);
    void instancesChanged(const QString &minecraftDirectory);
    void taskAdded(DownloadTaskPtr task);
    // 重扫不改变首页当前游戏根、启动选择或未提交的启动选项。
    void rootsRefreshed();
    void busyChanged();
    void selectedInstanceChanged(const QString &gameDirectory);
    void storageContextChanged();

protected:
    void showEvent(QShowEvent *event) override;

private:
    friend class HomePage;
    void setupHome(QWidget *runtime, QWidget *launchPanel);
    void fetchWhenVisible();
    void resetNewInstance();
    QVBoxLayout *sidebarLayout;
    QHBoxLayout *sidebarHeading;
    QWidget *navigation;
    QWidget *runtimePage = nullptr;
    bool availableName(const QString &name) const;
    QString importNameError(const QString &name) const;
    void clearToolPages();
    void showCurrentTool();
    void setupLifecyclePage();
    void setupMigrationPage();
    void openAutomation();
    void prefillVersion(const QDir &game, const VersionSpec &spec);
    void setupAutomation();
    void rescanRoots(const QString &onlyRoot = {}, const QString &published = {},
                     const QList<ModInfo> &verified = {});
    zml::automation::InstanceAutomation *policies;
    QSet<QString> watched;
    QString movingPath;
    QString pendingDirectory;
    QScrollArea *migrationPage;
    QPushButton *automationButton;
    QLabel *automationStatus;
    QScrollArea *lifecyclePage;
    QPushButton *importButton;
    QPushButton *chooseOptiFine;
    void reloadDirectories(const QString &selected = {});
    void loadDirectory();
    void rebuildTree();
    void editInstance(const QString &name);
    void refreshVersions();
    void refreshMmcVersions(const QString &hash);
    void updateMmcSelection();
    void refreshLoaders(bool reset);
    void setupSettings();
    void updateSettingCards();
    void resetOptiFineInstaller();
    void fetchManifests();
    void applyChanges();
    void readModpack(const QString &path, const QString &requestedName,
                     std::shared_ptr<QTemporaryDir> archive = {});
    void downloadPack(const std::shared_ptr<PackImport> &job, const QString &name);
    void installAndStore(const QString &name, const VersionSpec &spec, bool asVersion, bool create, std::shared_ptr<Modpack> pack = {});
    void commitInstance(const QString &name, const VersionSpec &spec, bool asVersion, bool create, const Version &dependency, const std::shared_ptr<Modpack> &pack,
                        InstanceModLock::Ptr held = {});
    void setBusy(bool value, QWidget *activeTool = nullptr);
    void fail(const QString &message);
    VersionSpec selectedSpec() const;
    AppContext &context;
    GameInstaller &installer;
    std::optional<DotMinecraft> minecraft;
    InstanceTreeWidget *tree = nullptr;
    QComboBox *directories;
    QComboBox *minecraftVersion;
    QComboBox *mmcVersion;
    std::array<QComboBox *, 8> loaders{};
    QLineEdit *instanceName;
    QCheckBox *asVersion;
    QLabel *heading;
    QLabel *status;
    QTabWidget *tabs;
    QTabWidget *resourceTabs;
    QWidget *settings;
    InstalledModsWidget *mods;
    QList<InstanceResourcesWidget *> resourcePages;
    InstanceSettingsForm *form;
    QScrollArea *settingsScroll;
    QLabel *loaderHint;
    QWidget *optiFineOptions;
    QWidget *directoryControls;
    QWidget *treeHost;
    QVBoxLayout *treeLayout;
    QPushButton *newButton;
    QPushButton *apply;
    QPushButton *refresh;
    QPushButton *syncButton;
    void openInstanceSync();
    bool creating = true;
    bool busy = false;
    bool queried = false;
    VersionSpec editingSpec;
    std::optional<FileIdentity> editingIdentity;
};
