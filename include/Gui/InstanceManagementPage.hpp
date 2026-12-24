#pragma once
#include "GameInstance/dotMinecraft.hpp"
#include "Download/DownloadTask.hpp"
#include <QWidget>
#include <array>
#include <optional>

struct Modpack;
class AppContext;
class GameInstaller;
class InstanceTreeWidget;
class InstalledModsWidget;
class QTabWidget;
class QComboBox;
class QLineEdit;
class QCheckBox;
class QLabel;
class QPushButton;
class QVBoxLayout;
class QShowEvent;

// context/installer 必须比页面存活更久。页面只持有自己的 DotMinecraft 快照。
class InstanceManagementPage final : public QWidget {
    Q_OBJECT
public:
    InstanceManagementPage(AppContext &context, GameInstaller &installer, QWidget *parent = nullptr);
    ~InstanceManagementPage() override;
    static QDir defaultMinecraftDirectory();
    bool addMinecraftDirectory(const QDir &directory);

public slots:
    void refreshMods(const QString &gameDirectory);
    void selectDirectory(const QString &path);
    void newInstance();
    void importModpack(const QString &path, const QString &requestedName = {});

signals:
    void downloadModsRequested(const QString &gameDirectory);
    void instancesChanged(const QString &minecraftDirectory);
    void taskAdded(DownloadTaskPtr task);

protected:
    void showEvent(QShowEvent *event) override;

private:
    bool availableName(const QString &name) const;
    QPushButton *importButton;
    QPushButton *chooseOptiFine;
    void reloadDirectories(const QString &selected = {});
    void loadDirectory();
    void rebuildTree();
    void editInstance(const QString &name);
    void refreshVersions();
    void refreshLoaders(bool reset);
    void resetOptiFineInstaller();
    void fetchManifests();
    void applyChanges();
    void installAndStore(const QString &name, const VersionSpec &spec, bool asVersion, bool create, std::shared_ptr<Modpack> pack = {});
    void commitInstance(const QString &name, const VersionSpec &spec, bool asVersion, bool create, const Version &dependency, const std::shared_ptr<Modpack> &pack);
    void setBusy(bool value);
    void fail(const QString &message);
    VersionSpec selectedSpec() const;
    AppContext &context;
    GameInstaller &installer;
    std::optional<DotMinecraft> minecraft;
    InstanceTreeWidget *tree = nullptr;
    QComboBox *directories;
    QComboBox *minecraftVersion;
    std::array<QComboBox *, 8> loaders{};
    QLineEdit *instanceName;
    QCheckBox *asVersion;
    QLabel *heading;
    QLabel *status;
    QTabWidget *tabs;
    InstalledModsWidget *mods;
    QWidget *form;
    QWidget *directoryControls;
    QWidget *treeHost;
    QVBoxLayout *treeLayout;
    QPushButton *newButton;
    QPushButton *apply;
    QPushButton *refresh;
    bool creating = true;
    bool busy = false;
    bool queried = false;
    VersionSpec editingSpec;
};
