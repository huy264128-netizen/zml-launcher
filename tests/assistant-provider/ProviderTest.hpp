#pragma once
#include <QObject>

class ProviderTest final : public QObject {
  Q_OBJECT
private slots:
  void protocolProfiles();
  void reasoningEffort();
  void budget();
  void trimmedLoop();
  void mixedToolAndText();
  void chatLoop_data();
  void chatLoop();
  void fragmented();
  void rejectedStream_data();
  void rejectedStream();
  void malformedResponseAndPairing();
  void approvalsAndLimit();
  void capabilityErrors();
  void catalogCancellation();
  void catalog();
  void catalogStates();
  void httpErrors();
  void existingProtocols();
};
