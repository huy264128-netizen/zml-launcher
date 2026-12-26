#include "AutomationTest.hpp"

#include <QApplication>
#include <QThreadPool>
#include <QStandardPaths>

#if __has_include("GameRunner/RunSessionManager.hpp")
#include "GameRunner/RunSessionManager.hpp"
static_assert(std::is_same_v<decltype(&RunSessionManager::gameStarted),
    void (RunSessionManager::*)(const QString &, const QUuid &)>);
static_assert(std::is_same_v<decltype(&RunSessionManager::gameExited),
    void (RunSessionManager::*)(const QString &, const QUuid &, int, bool)>);
#endif

bool AutomationTest::put(const QString &path, const QByteArray &bytes) {
  QFile file(path);
  return QDir().mkpath(QFileInfo(path).absolutePath()) && file.open(QIODevice::WriteOnly) &&
         file.write(bytes) == bytes.size() && file.flush();
}

QByteArray AutomationTest::read(const QString &path) {
  QFile file(path);
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

void AutomationTest::makeInstance(SyncTarget &target, const QString &name) {
  target = {};
  target.root = QDir(tmp->filePath("game"));
  target.game = QDir(target.root.filePath("instances/" + name));
  target.version.minecraftVersion = "1.21.5";
  QVERIFY(put(target.game.filePath("zml/config.json"), R"({"minecraftVersion":"1.21.5"})"));
  QVERIFY(put(target.game.filePath("config/options.toml"), "value=1"));
  target.hashes.initialize(target.root, {target.game.absolutePath()});
  target.mods.initialize(target.game);
  target.mods.ready().waitForFinished();
}

void AutomationTest::createService() {
  service = std::make_unique<InstanceAutomation>(profile, *manager);
  service->setTargetResolver([this](const QDir &game) -> std::optional<SyncTarget> {
    if (a.game == game) return a;
    if (b.game == game) return b;
    return {};
  });
  connect(this, &AutomationTest::started, service.get(), &InstanceAutomation::gameStarted);
  connect(this, &AutomationTest::exited, service.get(), &InstanceAutomation::gameExited);
}

void AutomationTest::init() {
  tmp = std::make_unique<QTemporaryDir>();
  QVERIFY(tmp->isValid());
  profile = QDir(tmp->filePath("profile"));
  QVERIFY(profile.mkpath("."));
  makeInstance(a, "甲");
  makeInstance(b, "乙");
  account = {};
  binding = {};
  manager = std::make_unique<StorageManager>(profile);
  QTRY_COMPARE(manager->state(), StorageManager::State::Ready);
  createService();
}

void AutomationTest::cleanup() {
  service.reset();
  QThreadPool::globalInstance()->waitForDone();
  manager.reset();
  a = {};
  b = {};
  tmp.reset();
}

void AutomationTest::bindLocal(bool mods, bool manifest) {
  account.provider = Provider::Local;
  account.name = "fixture";
  account.rootDirectory = tmp->filePath("cloud");
  QVERIFY(QDir().mkpath(account.rootDirectory));
  QSignalSpy saved(manager.get(), &StorageManager::finished);
  QVERIFY(manager->save(account));
  QTRY_COMPARE(saved.size(), 1);
  QVERIFY2(saved.first().last().toString().isEmpty(), qPrintable(saved.first().last().toString()));
  account = manager->accounts().first();
  binding = {account.uuid, QUuid::createUuid(), true, mods, manifest, {}};
  remote = QDir(tmp->filePath("cloud/zml-sync-v1-" + binding.channel.toString(QUuid::Id128)));
  OK(InstanceSync::bind(a.game, account, binding));
  OK(InstanceSync::bind(b.game, account, binding));
}

void AutomationTest::optIn(const QDir &game, SyncMode mode, bool full) {
  Policy p;
  p.sync = mode;
  p.fullOnExit = full;
  const auto access = service->approval(game, mode);
  OK(access);
  OK(service->savePolicy(game, p, *access));
}

QUuid AutomationTest::exitGame(const QDir &game, int code, bool stopped) {
  const auto id = QUuid::createUuid();
  emit started(game.absolutePath(), id);
  emit exited(game.absolutePath(), id, code, stopped);
  return id;
}

int AutomationTest::revisions() const {
  return int(remote.entryList({"r-*.json"}, QDir::Files).size());
}

void AutomationTest::disabledByDefault() {
  QCOMPARE(service->policy(a.game).value(), Policy{});
  OK(service->watch(a.game));
  exitGame(a.game);
  service->checkDue(QDateTime::currentDateTimeUtc().addDays(10));
  QVERIFY(service->activeJob(a.game).isNull());
  QVERIFY(service->history(a.game).isEmpty());
  auto held = InstanceModLock::acquire(a.game);
  OK(held);
  OK(service->beforeChange(a.game, Change::Install, *held));
  EXPECT_OUTCOME(a.game, Outcome::Disabled);
  QVERIFY(service->history(a.game).first().mayProceed());
  QVERIFY(!profile.exists("automation"));
  QVERIFY(!a.root.exists("zml/snapshots"));
}

int main(int argc, char **argv) {
  if (argc == 2 && QByteArray(argv[1]) == "--fixture-exit") return 0;
  QApplication app(argc, argv);
  QStandardPaths::setTestModeEnabled(true);
  AutomationTest tests;
  return QTest::qExec(&tests, argc, argv);
}
