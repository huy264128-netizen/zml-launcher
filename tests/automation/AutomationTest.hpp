#pragma once
#include "Automation/InstanceAutomation.hpp"
#include "CloudStorage/StorageManager.hpp"
#include "GameInstance/InstanceLifecycle.hpp"

#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

using namespace zml::automation;
using namespace zml::storage;
namespace lc = zml::lifecycle;

#define OK(expression) do { const auto result_ = (expression); if (!result_) QFAIL(qPrintable(result_.error())); } while(false)
#define WAIT_FINISHED(game) QTRY_VERIFY_WITH_TIMEOUT(service->activeJob(game).isNull(), 12000)
#define EXPECT_OUTCOME(game, result) do { WAIT_FINISHED(game); QVERIFY(!service->history(game).isEmpty()); \
  const auto report_ = service->history(game).first(); \
  QVERIFY2(report_.outcome == result, qPrintable(QString::number(int(report_.outcome)) + " " + report_.message)); } while(false)

class AutomationTest final : public QObject {
  Q_OBJECT
  std::unique_ptr<QTemporaryDir> tmp;
  std::unique_ptr<StorageManager> manager;
  std::unique_ptr<InstanceAutomation> service;
  QDir profile;
  SyncTarget a, b;
  StorageAccount account;
  SyncBinding binding;
  QDir remote;
  const QString level = QStringLiteral("saves/世界/level.dat");

  static bool put(const QString &path, const QByteArray &bytes);
  static QByteArray read(const QString &path);
  void makeInstance(SyncTarget &target, const QString &name);
  void createService();
  void bindLocal(bool mods = false, bool manifest = false);
  void optIn(const QDir &game, SyncMode mode, bool full = false);
  QUuid exitGame(const QDir &game, int code = 0, bool stopped = false);
  int revisions() const;

signals:
  void started(const QString &game, const QUuid &id);
  void exited(const QString &game, const QUuid &id, int code, bool stopped);

private slots:
  void init();
  void cleanup();
  void disabledByDefault();
  void policyIsolation();
  void beforeChangeAndRestore();
  void gateCancelFailure();
  void scheduledExitCoalescing();
#ifdef ZML_TEST_AUTOMATION_STORAGE
  void retentionPreview();
#endif
  void realProcessExit();
  void rapidRestartAndForget();
  void crossProcessExclusion();
  void wallClockSchedule();
  void serviceShutdown();
  void shutdownDuringSignal();
  void manualSyncExclusion();
  void failedSnapshotRetry();
  void replacedInstance();
  void previewAndUpload();
  void directionGuard();
  void identicalBase();
  void conflictAndOverwrite();
  void trustAndBranches();
  void bindingChange();
  void multiInstanceQueue();
  void cancelAndReenter();
  void dialogControls();
  void manualManifest();
  void webDavSession();
};
