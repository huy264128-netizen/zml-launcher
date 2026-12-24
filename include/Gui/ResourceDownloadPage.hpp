#pragma once

#include "GameInstance/dotMinecraft.hpp"
#include "ModLibrary/ModInstaller.hpp"
#include "ModSource/ModrinthSource.hpp"
#include <QWidget>

class AppContext;
class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QPushButton;

class ResourceDownloadPage final : public QWidget {
  Q_OBJECT
public:
  explicit ResourceDownloadPage(AppContext &context, DownloadManager &downloads,
                                std::function<void(DownloadTaskPtr)> taskAdded,
                                QWidget *parent = nullptr);
  void reloadInstances();
  bool selectInstance(const QString &gameDirectory);

signals:
  void modsChanged(const QString &gameDirectory);

private:
  struct InstanceTarget {
    DotMinecraft root;
    QDir gameDir;
    QString name;
    ModFilter filter;
    InstanceModIndex mods;
  };

  const InstanceTarget *selectedInstance() const;
  void updateInstanceInfo();
  void onInstanceChanged();
  void search(bool nextPage);
  void loadVersions(bool nextPage);
  void showVersion(int row);
  void setBusy(bool busy);
  void installSelected();
  void resolveForInstance(const ModRef &ref, const ModFilter &filter,
                          const QDir &target, ModLibrary library,
                          ModHashIndex index, InstanceModIndex instanceMods,
                          InstanceModLock::Ptr reservation,
                          QSet<QString> optional = {}, bool confirmed = false);
  void runInstall(ModLibrary library, QDir target, QList<PlannedMod> files,
                  QList<ModRemoval> removals, InstanceModIndex instanceMods,
                  QList<SkippedMod> preSkipped,
                  InstanceModLock::Ptr reservation);
  void requestDependencyNames(const ModRelease &release);

  AppContext &context;
  DownloadManager &downloads;
  std::function<void(DownloadTaskPtr)> taskAdded;
  QHash<QString, QString> dependencyNames;
  QSet<QString> requestedNames;

  ModrinthSource modrinth;
  const QHash<QString, ModSource *> sources{
      {QStringLiteral("modrinth"), &modrinth}};
  bool pendingReload = false;
  QWidget *controls;
  QLabel *status;
  QComboBox *instancePicker;
  QLabel *instanceSummary;
  QComboBox *sourcePicker;
  QLineEdit *keyword;
  QListWidget *projects;
  QComboBox *versions;
  QPlainTextEdit *details;
  QPushButton *moreProjects;
  QPushButton *moreVersions;
  QPushButton *installButton;
  QCheckBox *confirmModDependencies;
  QList<InstanceTarget> instanceTargets;
  ModSearchQuery currentSearch;
  QList<ModSummary> projectResults;
  QList<ModRelease> releaseResults;
  QString projectCursor;
  QString releaseCursor;
};
