#pragma once

#include "GameInstance/InstanceLifecycle.hpp"
#include <QDialog>
#include <functional>

class QLabel;
class QComboBox;
class QProgressBar;
class QPushButton;
class QScrollArea;
class QTabWidget;
class QTreeWidget;

// 持有目录值，不持有 DotMinecraft 或实例列表的引用。没有实例也可导入。
class InstanceLifecycleDialog final : public QDialog {
  Q_OBJECT
public:
  InstanceLifecycleDialog(QDir root, std::optional<QDir> game, QWidget *parent = nullptr);
  int heightForWidth(int width) const override;
  void embedIn(QScrollArea *page);
  void refreshCurrentTab();
  QString publishedInstance() const { return published; }
  QString completionMessage() const { return completion; }
  void reject() override;
  void showSnapshots();
  void importInstance(const QString &path, const QString &requestedName = {});

signals:
  void busyChanged(bool busy);
  void contentsChanged();

private:
  using Preview = zml::lifecycle::RestorePreview;
  template <class Work, class Done> void run(const QString &message, Work work, Done done);
  void preview(std::function<zml::lifecycle::Result<Preview>()> prepare);
  void confirm(const Preview &plan);
  void setBusy(bool value);
  void reloadSnapshots();
  void reloadVersions();
  void compare(bool configuration);
  void showDifference(const zml::lifecycle::SnapshotDiff &diff, bool configuration);
  void reloadWorlds();
  void updateActions();
  void snapshot(const QString &world = {}, bool configuration = false);
  void saveZip(zml::lifecycle::ArchiveKind kind, const QString &world = {});
  void importWorld(bool directory, const QString &copy = {});
  void recoverSnapshot(bool configuration = false);
  QString selectedWorld() const;
  QDir root;
  QDir game;
  QString published;
  QString completion;
  QTabWidget *tabs;
  QTreeWidget *history;
  QTreeWidget *versions;
  QComboBox *compareTarget;
  QTreeWidget *worlds;
  QPushButton *recover;
  QPushButton *recoverVersion;
  QPushButton *compareVersion;
  QPushButton *compareDisk;
  QWidget *worldActions;
  QLabel *status;
  QProgressBar *progress;
  QPushButton *closeButton;
  bool busy = false;
};
