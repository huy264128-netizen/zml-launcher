#include "Account/OAuth.hpp"
#include "AppContext/AppContext.hpp"
#include "Automation/InstanceAutomation.hpp"
#include "CloudStorage/StorageManager.hpp"
#include "Download/DownloadManager.hpp"
#include "GameInstance/InstanceLifecycle.hpp"
#include "GameRunner/JniProcessGameRunner.hpp"
#include "GameRunner/NativeImageGameRunner.hpp"
#include "Gui/HomePage.hpp"
#include "Gui/InstanceAutomationDialog.hpp"
#include "Gui/MainWindow.hpp"
#include "../../player-services/TestHttpServer.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QCryptographicHash>
#include <QMessageBox>
#include <QNetworkProxy>
#include <QPushButton>
#include <QSaveFile>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <QtTest>

using namespace zml::automation;
using namespace zml::storage;

namespace {
bool put(const QString &path, const QByteArray &bytes) {
  QSaveFile file(path);
  return QDir().mkpath(QFileInfo(path).absolutePath()) && file.open(QIODevice::WriteOnly) &&
         file.write(bytes) == bytes.size() && file.commit();
}

class NoDownloads final : public DownloadManager {
public:
  int attempts = 0;
  DownloadTaskPtr download(QStringList urls, QString directory, QString name) override {
    ++attempts;
    auto task = DownloadTaskPtr::create(urls, directory, name);
    updateTask(task, DownloadTask::State::Failed, 0, 0, "No downloads allowed in this test");
    return task;
  }
  void refreshTask(const DownloadTaskPtr &) override {}
};

QJsonObject descriptor(const QByteArray &bytes) {
  const auto hash = QCryptographicHash::hash(bytes, QCryptographicHash::Sha1).toHex();
  return {{"sha1", QString::fromLatin1(hash)}, {"size", bytes.size()}, {"url", "https://fixture.invalid/data"}};
}

void temporaryProfile(AppContext &context) {
  TestHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  MicrosoftOnlineProfile account;
  account.uuid = QUuid::createUuid();
  account.refreshToken = "test-only";
  server.respond = [&](const ApiRequest &request) -> ApiResponse {
    if (request.path == "/token") return {200, R"({"access_token":"ms-test","refresh_token":"test-only"})"};
    if (request.path == "/xbl" || request.path == "/xsts")
      return {200, R"({"Token":"test","NotAfter":"2099-01-01T00:00:00.000Z","DisplayClaims":{"xui":[{"uhs":"fixture","xid":"222"}]}})"};
    if (request.path == "/login") return {200, R"({"access_token":"fixture-token-AutoUser","expires_in":3600})"};
    if (request.path == "/rights") return {200, R"({"items":[{"name":"game_minecraft"}]})"};
    if (request.path == "/profile")
      return {200, QJsonDocument(QJsonObject{{"name", "AutoUser"}, {"id", account.uuid.toString(QUuid::Id128)}}).toJson()};
    return {404, "{}"};
  };
  MinecraftAuthSession auth;
  auth.setEndpoints({server.url("/token"), server.url("/xbl"), server.url("/xsts"),
                     server.url("/login"), server.url("/rights"), server.url("/profile")});
  QSignalSpy ready(&auth, &MinecraftAuthSession::authenticated);
  QSignalSpy errors(&auth, &MinecraftAuthSession::failed);
  auth.refresh(account);
  QTRY_VERIFY_WITH_TIMEOUT(!ready.isEmpty() || !errors.isEmpty(), 5000);
  QVERIFY2(errors.isEmpty(), qPrintable(errors.value(0).value(0).toString()));
  context.OnlineProfiles = {ready.first().first().value<MicrosoftOnlineProfile>()};
  QVERIFY(context.OnlineProfiles.first().launchAccount());
}
} // namespace

class LauncherAutomationTest final : public QObject {
  Q_OBJECT
private slots:
  void launch_data() {
    QTest::addColumn<QString>("backend");
    QTest::addColumn<bool>("stop");
    QTest::newRow("external-java") << QString("process") << false;
    QTest::newRow("jni-host") << QString("jni") << false;
    QTest::newRow("stopped") << QString("process") << true;
  }

  void launch() {
    QFETCH(QString, backend);
    QFETCH(bool, stop);
    QTemporaryDir room;
    QVERIFY(room.isValid());
    AppContext context(QDir(room.filePath("profile")));
    context.settings.autoInstallJava = false;
    context.settings.autoUpdateJava = false;
    context.settings.checkLauncherUpdates = false;
    context.settings.scanJavaOnStartup = false;
    temporaryProfile(context);
    QCOMPARE(context.OnlineProfiles.size(), 1);
    const QDir root(room.filePath("fixture"));
    const QDir game(root.filePath("versions/Auto"));
    QFile jar(AUTOMATION_JAR);
    QVERIFY(jar.open(QIODevice::ReadOnly));
    const auto bytes = jar.readAll();
    const QByteArray index = R"({"objects":{}})";
    auto assets = descriptor(index);
    assets.insert("id", "test");
    const QJsonArray args{"--username", "${auth_player_name}", "--accessToken", "${auth_access_token}",
                          "--gameDir", "${game_directory}"};
    QJsonObject metadata{{"id", "Auto"}, {"mainClass", "RunFixture"}, {"libraries", QJsonArray{}},
                         {"javaVersion", QJsonObject{{"majorVersion", 8}}}, {"assetIndex", assets},
                         {"downloads", QJsonObject{{"client", descriptor(bytes)}}},
                         {"arguments", QJsonObject{{"game", args}}}};
    QVERIFY(put(game.filePath("Auto.json"), QJsonDocument(metadata).toJson()));
    QVERIFY(put(game.filePath("Auto.jar"), bytes));
    QVERIFY(put(root.filePath("assets/indexes/test.json"), index));
    const auto world = DotMinecraft::open(root, context);
    QVERIFY(world && world->instances.size() == 1);
    context.minecraftDirs = {*world};
    auto &storage = context.storageAccounts();
    QTRY_COMPARE(storage.state(), StorageManager::State::Ready);
    StorageAccount account;
    account.provider = Provider::Local;
    account.name = "temporary";
    account.rootDirectory = room.filePath("cloud");
    QVERIFY(QDir().mkpath(account.rootDirectory));
    QVERIFY(storage.save(account));
    QTRY_COMPARE(storage.accounts().size(), 1);
    account = storage.accounts().first();
    const SyncBinding binding{account.uuid, QUuid::createUuid(), true, false, false, {}};
    QVERIFY(InstanceSync::bind(game, account, binding));

    NoDownloads downloads;
    TabManager tabs;
    auto *home = new HomePage(context, downloads);
    tabs.createTab("首页", home);
    MainWindow window(tabs);
    window.resize(1080, 720);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto &runs = home->runSessions();
    InstanceAutomation automation(context.launcherProfileDir, storage);
    connect(&runs, &RunSessionManager::gameStarted, &automation, &InstanceAutomation::gameStarted);
    connect(&runs, &RunSessionManager::gameExited, &automation, &InstanceAutomation::gameExited);
    auto resolve = [&](const QDir &dir) -> std::optional<SyncTarget> {
      for (const auto &mc : std::as_const(context.minecraftDirs)) {
        for (const auto &instance : mc.instances) {
          if (dir != instance.directory) continue;
          const auto &version = instance.versionAsInstance && instance.usingVersion
                                    ? instance.usingVersion->spec : instance.requiredVersion;
          return SyncTarget{mc.dotMinecraftDirectory, dir, version, mc.modHashIndex, instance.mods};
        }
      }
      return {};
    };
    automation.setTargetResolver(resolve);
    QVERIFY(automation.watch(game));
    const auto target = resolve(game);
    QVERIFY(target);
    InstanceAutomationDialog policy(automation, *target, &window);
    policy.show();
    QVERIFY(QTest::qWaitForWindowExposed(&policy));
    policy.findChild<QCheckBox *>("autoOnExit")->click();
    auto *mode = policy.findChild<QComboBox *>("autoSync");
    mode->setCurrentIndex(mode->findData(int(SyncMode::Upload)));
    QTimer consent;
    connect(&consent, &QTimer::timeout, this, [] {
      auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
      if (box && box->objectName() == "automationConfirm") box->button(QMessageBox::Yes)->click();
    });
    consent.start(5);
    policy.findChild<QPushButton *>("autoSave")->click();
    consent.stop();
    QCOMPARE(policy.result(), QDialog::Accepted);
    QVERIFY(automation.hasApproval(game));

    auto *tree = home->findChild<QTreeWidget *>("instanceTree");
    auto *launch = home->findChild<QPushButton *>("launchGame");
    auto *java = home->findChild<QComboBox *>("javaSelector");
    auto *selector = home->findChild<QComboBox *>("backendSelector");
    auto *profiles = home->findChild<QComboBox *>("onlineAccountSelector");
    QVERIFY(tree && launch && java && selector && profiles);
    QTreeWidgetItemIterator item(tree);
    while (*item && (*item)->data(0, Qt::UserRole).toString() != "Auto") ++item;
    QVERIFY(*item);
    tree->setCurrentItem(*item);
    QTest::keyClick(tree, Qt::Key_Return);
    profiles->setCurrentIndex(0);
    selector->setCurrentIndex(selector->findData(backend));
    java->setEditText(AUTOMATION_JAVA);
    QSignalSpy started(&runs, &RunSessionManager::gameStarted);
    QSignalSpy exited(&runs, &RunSessionManager::gameExited);
    QSignalSpy jobs(&automation, &InstanceAutomation::finished);
    QTRY_VERIFY(launch->isEnabled());
    QTest::mouseClick(launch, Qt::LeftButton);
    QTRY_COMPARE_WITH_TIMEOUT(started.size(), 1, 12000);
    QCOMPARE(started.first().at(0).toString(), game.canonicalPath());
    QVERIFY(!InstanceModLock::acquire(game));
    QVERIFY(jobs.isEmpty());
    const auto path = game.filePath("saves/Fixture/level.dat");
    QVERIFY(put(path, "fixture-progress"));
    if (stop) runs.stop(started.first().at(1).toUuid());
    else QVERIFY(put(game.filePath("exit"), "0"));
    QTRY_COMPARE_WITH_TIMEOUT(exited.size(), 1, 12000);
    QCOMPARE(exited.first().at(1), started.first().at(1));
    QCOMPARE(exited.first().at(3).toBool(), stop);
    QTRY_COMPARE_WITH_TIMEOUT(jobs.size(), 1, 12000);
    const auto report = jobs.first().at(0).value<zml::automation::Report>();
    QCOMPARE(report.trigger, Trigger::GameExit);
    QVERIFY2(report.outcome == (stop ? Outcome::NeedsReview : Outcome::Synced), qPrintable(report.message));
    QVERIFY(!report.snapshot.path.isEmpty());
    const auto snapshots = zml::lifecycle::snapshots(game);
    QVERIFY(snapshots && snapshots->size() == 1);
    const auto changes = zml::lifecycle::compareSnapshots(game, report.snapshot.path);
    QVERIFY(changes && changes->entries.isEmpty());
    const QDir channel(QDir(account.rootDirectory).filePath("zml-sync-v1-" + binding.channel.toString(QUuid::Id128)));
    QCOMPARE(channel.entryList({"r-*.json"}, QDir::Files).size(), stop ? 0 : 1);
    QCOMPARE(downloads.attempts, 0);
    QVERIFY(InstanceModLock::acquire(game));
  }
};

int main(int argc, char **argv) {
  if (JniProcessGameRunner::isHost(argc, argv)) return JniProcessGameRunner::runHost(argc, argv);
  if (NativeImageGameRunner::isHost(argc, argv)) return NativeImageGameRunner::runHost(argc, argv);
  QTemporaryDir home;
  if (!home.isValid()) return 2;
  for (const auto *key : {"HOME", "XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_CACHE_HOME", "TMPDIR"})
    qputenv(key, home.path().toUtf8());
  qputenv("DBUS_SESSION_BUS_ADDRESS", "unix:path=" + home.filePath("no-session").toUtf8());
  QApplication app(argc, argv);
  app.setQuitOnLastWindowClosed(false);
  QNetworkProxy::setApplicationProxy(QNetworkProxy::NoProxy);
  LauncherAutomationTest test;
  return QTest::qExec(&test, argc, argv);
}
#include "LauncherAutomationTest.moc"
