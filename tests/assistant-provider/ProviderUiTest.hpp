#pragma once
#include <QObject>

class ProviderUiTest final : public QObject {
  Q_OBJECT
private slots:
  void init();
  void presetAndProbe();
  void catalogFeedback();
  void switchThroughSettingsAndChat_data();
  void switchThroughSettingsAndChat();
  void instanceBudgetAndTools();
  void credentialsAndRollback();
  void profileIdentity();
  void legacyAndMalformedRecords();
};
