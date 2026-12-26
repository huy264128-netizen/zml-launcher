#ifdef ZML_TEST_AUTOMATION_STORAGE
#include "AutomationTest.hpp"
#include "Storage/StorageAudit.hpp"
#include <QtConcurrentRun>

// 通过存储审计接口和窗口读取自动生成的清单。保留建议不能授权删除任何恢复点。
void AutomationTest::retentionPreview() {
  const Policy policy{.beforeUpdate = true, .fullOnExit = true, .keepFull = 1};
  OK(service->savePolicy(a.game, policy));
  QSignalSpy suggestions(service.get(), &InstanceAutomation::retentionRequested);
  {
    auto lock = InstanceModLock::acquire(a.game);
    OK(lock);
    OK(InstanceAutomation::protectChange(profile, a.game, Change::Update, *lock));
    QVERIFY(put(a.game.filePath("config/options.toml"), "value=2"));
    OK(InstanceAutomation::protectChange(profile, a.game, Change::Update, *lock));
  }
  QVERIFY(put(a.game.filePath(level), "old save"));
  exitGame(a.game);
  EXPECT_OUTCOME(a.game, Outcome::Saved);
  const auto previous = service->history(a.game).first().snapshot.path;
  QCOMPARE(suggestions.size(), 0);
  QVERIFY(put(a.game.filePath(level), "new save"));
  exitGame(a.game);
  EXPECT_OUTCOME(a.game, Outcome::Saved);
  QTRY_COMPARE(suggestions.size(), 1);
  const auto suggestion = suggestions.first();
  QCOMPARE(suggestion.at(0).value<QDir>(), a.game);
  QCOMPARE(suggestion.at(1).toInt(), policy.keepFull);
  const auto latest = suggestion.at(2).toString();
  QCOMPARE(latest, service->history(a.game).first().snapshot.path);
  QCOMPARE(service->history(a.game).first().snapshot.fullCount, 2);

  Request request;
  request.roots = {a.root.absolutePath()};
  request.readReferences = [latest](const QString &root) -> zml::storage::Result<References> {
    if (!QFileInfo(latest).isDir()) return std::unexpected(QStringLiteral("恢复点不可用。"));
    References refs;
    refs.retainedPaths.append(QDir(root).relativeFilePath(latest));
    return refs;
  };
  const auto audit = QtConcurrent::run([request] { return zml::storage::preview(request); }).result();
  OK(audit);
  const auto &report = audit->report();
  QVERIFY2(report.warnings.isEmpty(), qPrintable(report.warnings.join('\n')));
  QVERIFY(report.total.snapshotReuseBytes > 0);
  QCOMPARE(report.estimate({Kind::SnapshotObject}).items, 0);
  int objects = 0;
  for (const auto &item : report.items) {
    if (item.kind != Kind::SnapshotObject) continue;
    ++objects;
    QCOMPARE(item.state, State::Referenced);
  }
  QVERIFY(objects >= 4);
  QCOMPARE(lc::snapshots(a.game)->size(), 2);
  QCOMPARE(lc::configurationVersions(a.game)->size(), 2);
  OK(lc::previewRestore(a.game, previous));
  OK(lc::previewRestore(a.game, latest));
  QCOMPARE(read(a.game.filePath(level)), "new save");
}
#endif
