#include "AutomationTest.hpp"
#include "../../src/CloudStorage/Sync_p.hpp"

#include <QNetworkProxy>
#include <QSslConfiguration>
#include <algorithm>

namespace wire = zml::storage::sync;

void AutomationTest::previewAndUpload() {
  bindLocal(false, true);
  QVERIFY(put(a.game.filePath(level), "world"));
  QVERIFY(!service->savePolicy(a.game, Policy{.sync = SyncMode::Upload}));
  const auto approval = service->approval(a.game, SyncMode::Upload);
  OK(approval);
  QVERIFY(!service->savePolicy(a.game, Policy{.sync = SyncMode::Both}, *approval));
  QVERIFY(!service->savePolicy(b.game, Policy{.sync = SyncMode::Upload}, *approval));
  optIn(a.game, SyncMode::Preview);
  QSignalSpy previews(service.get(), &InstanceAutomation::previewReady);
  exitGame(a.game);
  EXPECT_OUTCOME(a.game, Outcome::Previewed);
  QCOMPARE(previews.size(), 1);
  const auto plan = previews.first().at(2).value<SyncPlan>();
  QCOMPARE(plan.items().size(), 2);
  QVERIFY(!remote.exists());
  QVERIFY(!a.game.exists("zml/cloud-sync"));
  optIn(a.game, SyncMode::Upload);
  createService(); // 本地目录身份和授权可跨会话复核。
  exitGame(a.game);
  EXPECT_OUTCOME(a.game, Outcome::Synced);
  QCOMPARE(revisions(), 1);
  QCOMPARE(service->history(a.game).first().transfer.uploadBytes, 5);
  exitGame(a.game);
  EXPECT_OUTCOME(a.game, Outcome::Unchanged);
  QCOMPARE(revisions(), 1);
  a.version.minecraftVersion = "1.21.6";
  exitGame(a.game);
  EXPECT_OUTCOME(a.game, Outcome::NeedsReview);
  QCOMPARE(revisions(), 1); // 清单是零文件组，变更仍属于覆盖。
}

void AutomationTest::directionGuard() {
  bindLocal();
  QVERIFY(put(a.game.filePath(level), "new"));
  optIn(a.game, SyncMode::Download);
  exitGame(a.game);
  EXPECT_OUTCOME(a.game, Outcome::NeedsReview);
  QVERIFY(!remote.exists());
  optIn(a.game, SyncMode::Upload);
  exitGame(a.game);
  EXPECT_OUTCOME(a.game, Outcome::Synced);
  optIn(b.game, SyncMode::Upload);
  exitGame(b.game);
  EXPECT_OUTCOME(b.game, Outcome::NeedsReview);
  QVERIFY(!b.game.exists(level));
  optIn(b.game, SyncMode::Download);
  exitGame(b.game);
  EXPECT_OUTCOME(b.game, Outcome::Synced);
  QCOMPARE(read(b.game.filePath(level)), "new");
  QCOMPARE(revisions(), 1);
  QVERIFY(b.game.rename("saves/世界", "removed"));
  exitGame(b.game);
  EXPECT_OUTCOME(b.game, Outcome::NeedsReview);
  QVERIFY(!b.game.exists(level)); // 用户删过的组不重新下载。
}

void AutomationTest::identicalBase() {
  bindLocal();
  QVERIFY(put(a.game.filePath(level), "same-world"));
  QVERIFY(put(b.game.filePath(level), "same-world"));
  optIn(a.game, SyncMode::Upload);
  exitGame(a.game);
  EXPECT_OUTCOME(a.game, Outcome::Synced);
  optIn(b.game, SyncMode::Preview);
  exitGame(b.game);
  EXPECT_OUTCOME(b.game, Outcome::Previewed);
  QVERIFY(!b.game.exists("zml/cloud-sync"));
  optIn(b.game, SyncMode::Download);
  exitGame(b.game);
  EXPECT_OUTCOME(b.game, Outcome::Unchanged);
  QVERIFY(b.game.exists("zml/cloud-sync"));
  QCOMPARE(service->history(b.game).first().transfer.downloadBytes, 0);
  QCOMPARE(service->history(b.game).first().transfer.uploadBytes, 0);
  QVERIFY(b.game.rename("saves/世界", "user-removed"));
  exitGame(b.game);
  EXPECT_OUTCOME(b.game, Outcome::NeedsReview);
  QVERIFY(!b.game.exists(level));
  QCOMPARE(revisions(), 1);
}

void AutomationTest::conflictAndOverwrite() {
  bindLocal();
  optIn(a.game, SyncMode::Both);
  optIn(b.game, SyncMode::Both);
  QVERIFY(put(a.game.filePath(level), "remote"));
  exitGame(a.game);
  EXPECT_OUTCOME(a.game, Outcome::Synced);
  QVERIFY(put(b.game.filePath(level), "conflicting"));
  QVERIFY(put(b.game.filePath("saves/fresh/level.dat"), "new-world"));
  QSignalSpy previews(service.get(), &InstanceAutomation::previewReady);
  exitGame(b.game);
  EXPECT_OUTCOME(b.game, Outcome::NeedsReview);
  QCOMPARE(read(b.game.filePath(level)), "conflicting");
  QCOMPARE(revisions(), 1);
  const auto plan = previews.first().at(2).value<SyncPlan>();
  QVERIFY(std::ranges::any_of(plan.items(), &SyncItem::conflict));
  QCOMPARE(plan.items().size(), 2); // 即使另一个组安全，也不拆分有冲突的计划。
  QVERIFY(put(a.game.filePath(level), "overwrite"));
  exitGame(a.game);
  EXPECT_OUTCOME(a.game, Outcome::NeedsReview);
  const auto changed = previews.last().at(2).value<SyncPlan>();
  QVERIFY(!changed.items().first().conflict);
  QCOMPARE(revisions(), 1);
  QVERIFY(!b.game.exists("zml/cloud-sync"));
}

void AutomationTest::trustAndBranches() {
  bindLocal(true);
  QVERIFY(put(a.game.filePath("mods/test.jar"), "simulated-jar"));
  optIn(a.game, SyncMode::Upload);
  exitGame(a.game);
  EXPECT_OUTCOME(a.game, Outcome::Synced);
  optIn(b.game, SyncMode::Download);
  QSignalSpy previews(service.get(), &InstanceAutomation::previewReady);
  exitGame(b.game);
  EXPECT_OUTCOME(b.game, Outcome::NeedsReview);
  QVERIFY(previews.first().at(2).value<SyncPlan>().needsModTrust());
  QVERIFY(!b.game.exists("mods/test.jar"));
  wire::Groups groups;
  groups["instance"].version = {{"minecraft", "1.21.6"}};
  const auto bytes = wire::serialize(groups, {}, binding.channel);
  QVERIFY(put(remote.filePath(wire::revisionName(wire::sha256(bytes), {})), bytes));
  exitGame(b.game);
  EXPECT_OUTCOME(b.game, Outcome::NeedsReview);
  QVERIFY(previews.last().at(2).value<SyncPlan>().needsRevisionChoice());
  QCOMPARE(revisions(), 2);
}

void AutomationTest::bindingChange() {
  bindLocal();
  optIn(a.game, SyncMode::Upload);
  QVERIFY(put(a.game.filePath(level), "local"));
  QSignalSpy checks(manager.get(), &StorageManager::finished);
  auto edited = binding;
  edited.mods = true;
  OK(InstanceSync::bind(a.game, account, edited));
  exitGame(a.game);
  EXPECT_OUTCOME(a.game, Outcome::NeedsReview);
  QCOMPARE(checks.size(), 0);
  QVERIFY(!remote.exists());
  OK(InstanceSync::bind(a.game, account, binding));
  edited.channel = QUuid::createUuid();
  const auto change = connect(service.get(), &InstanceAutomation::previewReady, this,
                              [&](QUuid, QDir, SyncPlan) { OK(InstanceSync::bind(a.game, account, edited)); });
  exitGame(a.game);
  EXPECT_OUTCOME(a.game, Outcome::NeedsReview);
  QVERIFY(!remote.exists());
  disconnect(change);
  OK(InstanceSync::bind(a.game, account, binding));
  QVERIFY(QDir().rename(account.rootDirectory, tmp->filePath("old-cloud")));
  QVERIFY(QDir().mkpath(account.rootDirectory));
  exitGame(a.game);
  EXPECT_OUTCOME(a.game, Outcome::NeedsReview);
  QVERIFY(!remote.exists());
  optIn(a.game, SyncMode::Upload);
  service->setTargetResolver([this](const QDir &) { return b; });
  exitGame(a.game);
  EXPECT_OUTCOME(a.game, Outcome::NeedsReview);
  QVERIFY(!remote.exists());
}

void AutomationTest::multiInstanceQueue() {
  bindLocal();
  QVERIFY(put(a.game.filePath(level), "first"));
  optIn(a.game, SyncMode::Upload);
  optIn(b.game, SyncMode::Download);
  QList<QDir> sequence;
  connect(service.get(), &InstanceAutomation::stageChanged, this, [&](QUuid, QDir game, Stage stage) {
    if (stage == Stage::Checking) sequence.append(game);
  });
  exitGame(a.game);
  exitGame(b.game);
  EXPECT_OUTCOME(a.game, Outcome::Synced);
  EXPECT_OUTCOME(b.game, Outcome::Synced);
  QCOMPARE(sequence, QList<QDir>({a.game, b.game}));
  QCOMPARE(read(b.game.filePath(level)), "first");
  QCOMPARE(revisions(), 1);
}

void AutomationTest::cancelAndReenter() {
  bindLocal();
  optIn(a.game, SyncMode::Upload);
  QVERIFY(put(a.game.filePath(level), "before"));
  QSignalSpy previews(service.get(), &InstanceAutomation::previewReady);
  const auto cancel = connect(service.get(), &InstanceAutomation::previewReady, this,
                              [&](QUuid id, QDir, SyncPlan) { QVERIFY(service->cancel(id)); });
  exitGame(a.game);
  EXPECT_OUTCOME(a.game, Outcome::Cancelled);
  QVERIFY(!remote.exists());
  disconnect(cancel);
  const auto stale = connect(service.get(), &InstanceAutomation::previewReady, this,
                             [&](QUuid, QDir, SyncPlan) { QVERIFY(put(a.game.filePath(level), "changed")); });
  OK(service->retry(a.game));
  EXPECT_OUTCOME(a.game, Outcome::Failed);
  QCOMPARE(revisions(), 0);
  disconnect(stale);
  OK(service->retry(a.game));
  EXPECT_OUTCOME(a.game, Outcome::Synced);
  QCOMPARE(revisions(), 1);
  QCOMPARE(previews.size(), 3);
  QVERIFY(previews.first().at(2).value<SyncPlan>().id() != previews.last().at(2).value<SyncPlan>().id());
}

void AutomationTest::webDavSession() {
  const QUrl url(qEnvironmentVariable("ZML_AUTOMATION_URL"));
  if (url.isEmpty()) QSKIP("Run via the isolated WebDAV fixture.");
  QCOMPARE(url.host(), "127.0.0.1");
  QCOMPARE(url.scheme(), "https");
  QCOMPARE(url.path(), "/dav/");
  const auto control = qEnvironmentVariable("ZML_AUTOMATION_CONTROL");
  const auto caPath = qEnvironmentVariable("ZML_AUTOMATION_CA");
  QCOMPARE(QFileInfo(control).dir(), QDir::home());
  QCOMPARE(QFileInfo(caPath).dir(), QDir::home());
  QVERIFY(QDir::home().dirName().startsWith("zml-automation-webdav-"));
  QVERIFY(qEnvironmentVariable("DBUS_SESSION_BUS_ADDRESS").startsWith("unix:"));
  QNetworkProxy::setApplicationProxy(QNetworkProxy::NoProxy);
  auto ssl = QSslConfiguration::defaultConfiguration();
  const auto ca = QSslCertificate::fromData(read(caPath));
  QCOMPARE(ca.size(), 1);
  ssl.setCaCertificates(ca);
  QSslConfiguration::setDefaultConfiguration(ssl);
  account.provider = Provider::WebDav;
  account.endpoint = url.toString();
  account.username = "fixture";
  account.password = "only-in-temporary-keychain";
  account.name = "automation";
  QSignalSpy completions(manager.get(), &StorageManager::finished);
  QVERIFY(manager->save(account));
  QTRY_COMPARE_WITH_TIMEOUT(completions.size(), 1, 10000);
  QVERIFY2(completions.last().last().toString().isEmpty(), qPrintable(completions.last().last().toString()));
  account = manager->accounts().first();
  QVERIFY(account.password.isEmpty());
  binding = {account.uuid, QUuid::createUuid(), true, false, false, {}};
  OK(InstanceSync::bind(a.game, account, binding));
  const QByteArray data = "temporary-progress";
  QVERIFY(put(a.game.filePath(level), data));
  optIn(a.game, SyncMode::Upload);
  createService();
  exitGame(a.game);
  EXPECT_OUTCOME(a.game, Outcome::NeedsReview);
  QCOMPARE(completions.size(), 1); // 新会话未确认时，连检测请求也不能发。
  optIn(a.game, SyncMode::Upload);
  account.password = "rotated-test-only";
  QVERIFY(manager->save(account));
  QTRY_COMPARE(completions.size(), 2);
  QVERIFY(completions.last().last().toString().isEmpty());
  exitGame(a.game);
  EXPECT_OUTCOME(a.game, Outcome::NeedsReview);
  QCOMPARE(completions.size(), 2);
  account.password = "only-in-temporary-keychain";
  QVERIFY(manager->save(account));
  QTRY_COMPARE(completions.size(), 3);
  QVERIFY(completions.last().last().toString().isEmpty());
  optIn(a.game, SyncMode::Upload);
  const auto command = "PUT b-" + wire::sha256(data).toLatin1();
  QVERIFY(put(control, "pause " + command));
  exitGame(a.game);
  QTRY_COMPARE_WITH_TIMEOUT(read(control), "waiting", 10000);
  QVERIFY(service->cancel(service->activeJob(a.game)));
  EXPECT_OUTCOME(a.game, Outcome::Cancelled);
  QVERIFY(put(control, command));
  OK(service->retry(a.game));
  EXPECT_OUTCOME(a.game, Outcome::Failed);
  QVERIFY(put(control, {}));
  OK(service->retry(a.game));
  EXPECT_OUTCOME(a.game, Outcome::Synced);
  QCOMPARE(service->history(a.game).first().transfer.uploadBytes, data.size());
  exitGame(a.game);
  EXPECT_OUTCOME(a.game, Outcome::Unchanged);
  const QDir policies(profile.filePath("automation"));
  const auto names = policies.entryList({"*.json"}, QDir::Files);
  QCOMPARE(names.size(), 1);
  const auto saved = read(policies.filePath(names.first()));
  QVERIFY(!saved.contains(account.password.toUtf8()));
  QVERIFY(!saved.contains(account.endpoint.toUtf8()));
  QVERIFY(!saved.contains("rotated-test-only"));
  for (const auto &report : service->history(a.game)) {
    QVERIFY(!report.message.contains(account.password));
    QVERIFY(!report.message.contains("rotated-test-only"));
  }
}
