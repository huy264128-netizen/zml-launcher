#pragma once

#include "GameInstance/dotMinecraft.hpp"
#include "ModLibrary/ModInstaller.hpp"
#include "ModSource/CurseForgeSource.hpp"
#include "ModSource/ModrinthSource.hpp"
#include <QHash>
#include <QNetworkAccessManager>
#include <QPixmap>
#include <QSet>
#include <QWidget>

class AppContext;
class QCheckBox;
class QComboBox;
class QFrame;
class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QPushButton;
class QToolButton;

class ResourceDownloadPage final : public QWidget {
  Q_OBJECT
public:
  explicit ResourceDownloadPage(AppContext &context, DownloadManager &downloads,
                                std::function<void(DownloadTaskPtr)> taskAdded,
                                QWidget *parent = nullptr);
  void setChangeGuards(ModChangeGuards guards) { protection = std::move(guards); }
  [[nodiscard]] bool hasActiveWork() const { return working; }
  void reloadInstances();
  void followInstance(const QString &directory);
  void sourceChanged(const QString &id);
  bool selectInstance(const QString &gameDirectory);
  bool selectResource(const QString &gameDirectory, ResourceKind selected,
                      const QString &world = {});

signals:
  void mirrorSettingsRequested(const QString &service);
  void modpackImportRequested(const QString &sourceId, const ModFile &file);
  void modsChanged(const QString &gameDirectory);
  void resourcesChanged(const QString &gameDirectory);
  void busyChanged();

protected:
  void changeEvent(QEvent *event) override;

private:
  struct InstanceTarget {
    DotMinecraft root;
    QDir gameDir;
    QString name;
    ModFilter filter;
    InstanceModIndex mods;
  };

  const InstanceTarget *selectedInstance() const;
  int selectedReleaseIndex() const;
  bool isReleaseCompatible(const ModRelease &release) const;
  bool isDownloadable(const ModFile &file) const;
  void updateInstanceInfo();
  void updateProjectHeader();
  void rebuildVersionList(int preferredReleaseIndex = -1);
  void requestProjectIcon(const QUrl &url);
  void fetchIcon(const QUrl &url, QStringList candidates);
  void applyLoadedIcon(const QUrl &url, const QPixmap &pixmap);
  QPixmap fallbackIcon(ResourceKind resourceKind) const;
  ResourceKind kind() const;
  void resetQuery();
  void reloadWorlds();
  bool canInstall() const;
  void installArchive();
  void checkArchive(const ModRef &ref, const ModFile &file,
                    std::function<void(ModFile)> start);
  void search(bool nextPage);
  void loadVersions(bool nextPage);
  void showVersion(int releaseIndex);
  void showDetailsMessage(const QString &text);
  void setBusy(bool busy);
  void installSelected();
  void resolveForInstance(const ModRef &ref, const ModFilter &filter,
                          const QDir &target, ModLibrary library,
                          ModHashIndex index, InstanceModIndex instanceMods,
                          InstanceModLock::Ptr reservation,
                          ModInstallChoices choices = {});
  void installPlan(ModLibrary library, QDir target, ModInstallPlan plan,
                   InstanceModIndex instanceMods, InstanceModLock::Ptr reservation);
  void runInstall(ModLibrary library, QDir target, QList<PlannedMod> files,
                  QList<ModRemoval> removals, InstanceModIndex instanceMods,
                  QList<SkippedMod> preSkipped,
                  InstanceModLock::Ptr reservation);
  void requestDependencyNames(const ModRelease &release);

  ModChangeGuards protection;
  AppContext &context;
  DownloadManager &downloads;
  std::function<void(DownloadTaskPtr)> taskAdded;
  QHash<QString, QString> dependencyNames;
  QSet<QString> requestedNames;

  ModrinthSource modrinth;
  CurseForgeSource curseForge;
  QNetworkAccessManager iconNetwork;
  QHash<QString, QPixmap> iconCache;
  QSet<QString> pendingIcons;
  const QHash<QString, ModSource *> sources{
      {QStringLiteral("modrinth"), &modrinth},
      {QStringLiteral("curseforge"), &curseForge}};
  bool working = false;
  bool pendingReload = false;
  bool pendingSourceChange = false;
  QWidget *controls;
  QLabel *status;
  QWidget *instanceRow;
  QWidget *packFilters;
  QLineEdit *packMinecraft;
  QComboBox *packLoader;
  QComboBox *instancePicker;
  QLabel *instanceSummary;
  QComboBox *sourcePicker;
  QComboBox *kindPicker;
  QLabel *worldLabel;
  QComboBox *worldPicker;
  QWidget *filePickerRow;
  QComboBox *filePicker;
  QLineEdit *keyword;
  QLabel *projectsCount;
  QListWidget *projects;
  QFrame *projectCard;
  QLabel *projectIcon;
  QLabel *projectTitle;
  QLabel *projectSummary;
  QPushButton *openProjectPage;
  QToolButton *toggleDetails;
  QLabel *versionsCount;
  QComboBox *channelFilter;
  QListWidget *versions;
  QPlainTextEdit *details;
  QPushButton *moreProjects;
  QPushButton *moreVersions;
  QPushButton *installButton;
  QCheckBox *confirmModDependencies;
  QString preferredDirectory;
  QList<InstanceTarget> instanceTargets;
  ModSearchQuery currentSearch;
  QList<ModSummary> projectResults;
  QList<ModRelease> releaseResults;
  QString projectCursor;
  QString releaseCursor;
};
