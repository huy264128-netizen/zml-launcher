#pragma once

#include "GameInstance/dotMinecraft.hpp"
#include "PackMigration/PackMigration.hpp"
#include <QDialog>
#include <QPointer>

class QCheckBox;
class QComboBox;
class PackImport;
class GameInstaller;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QScrollArea;
class QTabWidget;

class PackMigrationDialog final : public QDialog {
  Q_OBJECT
public:
  PackMigrationDialog(DownloadManager &downloads, const DotMinecraft &root,
                      const Instance &instance, QWidget *parent = nullptr);
  ~PackMigrationDialog() override;
  int heightForWidth(int width) const override;
  void embedIn(QScrollArea *page);
  void setResolvedPack(PackMigration::ResolvedPack pack);
  // 完成或已撤销时返回 Accepted。已撤销时 publishedInstance
  // 为空，仍需重扫版本。
  QString publishedInstance() const { return published; }
  QString completionMessage() const { return completion; }
  QList<ModInfo> verifiedReleases() const { return resolved.pinned; }
  void reject() override;

signals:
  void taskAdded(DownloadTaskPtr task);
  void busyChanged(bool busy);
  void instancesChanged();

private:
  void setBusy(bool value);
  void updateActions();
  void invalidate();
  void buildPreview();
  void prepareCurseForge();
  void fetchCurseForge(std::shared_ptr<PackImport> job);
  void verifyCurseForge(std::shared_ptr<PackImport> job);
  void preparationFailed(const QString &message);
  void apply();
  void revert();

  DownloadManager &downloads;
  DotMinecraft root;
  PackMigration::Request request;
  PackMigration::ResolvedPack resolved;
  PackMigration::Plan plan;
  PackMigration::Cancellation cancel;
  PackMigration::Outcome outcome;
  QPointer<PackMigration::Operation> operation;
  QPointer<GameInstaller> fetching;
  std::function<void(const QList<PackMigration::Change> &)> setFiles;
  QString published, completion;
  bool busy = false, changed = false;
  QLineEdit *archive, *name;
  QCheckBox *saves, *optionalFiles;
  QComboBox *source;
  QTabWidget *tabs;
  QPlainTextEdit *summary;
  QProgressBar *progress;
  QLabel *status;
  QPushButton *choose, *previewButton, *applyButton, *undoButton, *closeButton;
};
