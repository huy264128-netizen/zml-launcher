#pragma once

#include "Agent/AssistantSettings.hpp"
#include <QDialog>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;

class AssistantSettingsDialog final : public QDialog {
public:
  explicit AssistantSettingsDialog(zml::agent::AssistantSettings &settings,
                                   QWidget *parent = nullptr);
  void reject() override;

private:
  void populate();
  void edited();
  void refresh();
  zml::agent::AssistantConfig candidate() const;
  void apply(bool temporary);
  void clearConfig();
  void testConnection();
  void testFinished(const QString &message);

  zml::agent::AssistantSettings &settings;
  zml::agent::Agent *test = nullptr;
  QWidget *fields;
  QComboBox *protocol;
  QLineEdit *url, *name, *key;
  QCheckBox *noKey, *stream;
  QSpinBox *timeout;
  QLabel *status, *loadError;
  QPushButton *defaults, *check, *retry, *clear, *useOnce, *save, *cancel;
  QString feedback;
  bool submitting = false;
};
