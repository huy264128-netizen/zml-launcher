#pragma once
#include "ModUpdate/CurseForgeUpdates.hpp"
#include <QDialog>

class QCheckBox;
class QComboBox;
class QLabel;
class QPlainTextEdit;
class QPushButton;
class QTreeWidget;

class ModUpdatesDialog final : public QDialog {
  Q_OBJECT
public:
  ModUpdatesDialog(DownloadManager &downloads, ModUpdate::Target current,
                   QList<ModUpdate::Target> packs, QStringList selection,
                   QWidget *parent = nullptr);
  ~ModUpdatesDialog() override;
  void reject() override;
  void enableMigration();
  void setChangeGuard(ModWriteGuard guard) { beforeWrite = std::move(guard); }
signals:
  void taskAdded(DownloadTaskPtr task);
  void updated(const QString &instance);
  void migrationRequested();

private:
  enum Mode { Mods, Pack, Packs, Undo };
  struct Row {
    ModUpdate::Target target;
    ModUpdate::Candidate candidate;
  };
  bool isCurse() const;
  bool ensureSource();
  void reset();
  void setBusy(bool value);
  void refreshSelection();
  void invalidate();
  void check();
  void showRows(QList<Row> result, QStringList messages);
  void localPack();
  void buildPreview();
  void nextPack();
  void displayPlans();
  void applyNext();
  ModUpdate::TaskAdded onTask();
  DownloadManager &downloads;
  ModUpdate::Target current;
  QList<ModUpdate::Target> packs;
  QStringList selection;
  ModUpdate::Cancellation cancelled;
  std::optional<ModUpdate::Catalog> catalog;
  QList<Row> rows;
  QList<QPair<int, int>> selected;
  QList<ModUpdate::SourcePlan> plans;
  ModWriteGuard beforeWrite;
  QStringList messages;
  bool busy = false;
  bool applying = false;
  bool recorded = false;
  bool migrationEnabled = false;
  QComboBox *mode, *source;
  QCheckBox *optionalFiles;
  QPushButton *migrate;
  QComboBox *channel;
  QLabel *hint;
  QLabel *status;
  QTreeWidget *table;
  QPlainTextEdit *changes;
  QPushButton *checkButton;
  QPushButton *localButton;
  QPushButton *all;
  QPushButton *none;
  QPushButton *previewButton;
  QPushButton *applyButton;
  QPushButton *closeButton;
};
