#pragma once

#include "InstallVersion/PackExport.hpp"
#include <QDialog>
#include <optional>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QStackedWidget;
class QTabWidget;
class QTreeWidget;

class PackExportDialog final : public QDialog {
  Q_OBJECT
public:
  explicit PackExportDialog(QDir game, QWidget *parent = nullptr);
  ~PackExportDialog() override;
  void reject() override;

private:
  void clearPreview();
  void scan();
  void showPlan();
  void refreshIndex();
  void updateSelection();
  void save();
  void setBusy(bool busy, const QString &message);
  PackExport::Selection selection() const;

  QDir game;
  std::optional<PackExport> plan;
  std::stop_source stop;
  bool busy = false;
  QWidget *form;
  QLineEdit *name;
  QLineEdit *versionId;
  QLineEdit *destination;
  QComboBox *lookup;
  QStackedWidget *pages;
  QTabWidget *tabs;
  QString indexError;
  QTreeWidget *downloads;
  QTreeWidget *issues;
  QTreeWidget *configs;
  QTreeWidget *excluded;
  QPlainTextEdit *contents;
  QPlainTextEdit *index;
  QCheckBox *allowPartial;
  QLabel *summary;
  QLabel *status;
  QProgressBar *progress;
  QPushButton *previewButton;
  QPushButton *saveButton;
  QPushButton *closeButton;
};
