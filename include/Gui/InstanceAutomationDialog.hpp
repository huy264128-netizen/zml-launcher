#pragma once

#include "Automation/InstanceAutomation.hpp"
#include <QDialog>
#include <QPointer>

class QCheckBox;
class QComboBox;
class QLabel;
class QPushButton;
class QSpinBox;
class QTreeWidget;

class InstanceAutomationDialog final : public QDialog {
  Q_OBJECT
public:
  InstanceAutomationDialog(zml::automation::InstanceAutomation &service, zml::storage::SyncTarget target,
                           QWidget *parent = nullptr);

signals:
  // 仅由用户在手动云同步中明确选择预填时发出，不能自动保存或安装。
  void versionRequested(VersionSpec version);

private:
  void load();
  void save();
  void refresh();
  void setStatus(const QString &text);
  void review();
  void reset();
  QPointer<zml::automation::InstanceAutomation> service;
  zml::storage::SyncTarget target;
  QCheckBox *beforeInstall, *beforeUpdate, *beforeDisable, *onExit;
  QSpinBox *interval, *keep;
  QComboBox *sync;
  QWidget *settings;
  QLabel *status, *destination;
  QTreeWidget *history;
  QPushButton *saveButton, *resetButton, *retryButton, *cancelButton, *reviewButton;
  bool invalidPolicy = false;
};
