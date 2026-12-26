#include "Download/AriaManager.hpp"
#include "Fixtures.hpp"
#include "AppContext/AppContext.hpp"
#include "Gui/DownloadCenterWidget.hpp"
#include "Gui/DownloadListWidget.hpp"
#include "Gui/DownloadTaskWidget.hpp"
#include "Gui/MainWindow.hpp"
#include "Gui/TabManager.hpp"
#include "InstallVersion/GameInstaller.hpp"
#include "ModLibrary/ModInstaller.hpp"
#include "ModLibrary/ResourceInstaller.hpp"
#include "Update/LauncherUpdater.hpp"
#include "../java-runtime/RuntimeFixture.hpp"
#include "../modupdates/Fixture.hpp"
#include "../player-services/TestHttpServer.hpp"
#include <QSignalSpy>
#include <QtTest>
#include <memory>

using State = DownloadTask::State;
using Category = DownloadTask::Category;

// Deliberately bypass normal application startup, real configuration and
// accounts.
AppContext::AppContext()
    : osType(QSysInfo::kernelType()),
      cpuArch(QSysInfo::currentCpuArchitecture()) {}
void jvmInfo::configureConfig(ArrayConfigManager<jvmInfo> &manager) {
  manager.bind("path", &jvmInfo::path);
  manager.bind("version", &jvmInfo::version);
  manager.bind("name", &jvmInfo::name);
}

namespace {
// 与主窗口使用同一组导航和下载控件，省去账号、首启设置等无关初始化。
struct InstallerWindow {
  TabManager tabs;
  DownloadListWidget *home;
  DownloadCenterWidget *center;
  std::unique_ptr<MainWindow> window;

  InstallerWindow(DownloadManager &downloads, GameInstaller &installer)
      : home(new DownloadListWidget(&downloads)),
        center(new DownloadCenterWidget(downloads)) {
    tabs.createTab("首页", home);
    tabs.createTab("下载中心", center);
    QObject::connect(&installer, &GameInstaller::installationTaskAdded, home,
                     [this](const QString &, const DownloadTaskPtr &task) {
                       home->addTask(task);
                     });
    window = std::make_unique<MainWindow>(tabs);
    window->show();
  }

  DownloadTaskWidget *openTask(const DownloadTaskPtr &task) {
    auto *bar = window->findChild<QTabBar *>("launcherTabs");
    if (!bar || !home->isVisible() || !home->widgetForTask(task))
      return nullptr;
    QTest::mouseClick(bar, Qt::LeftButton, Qt::NoModifier,
                      bar->tabRect(1).center());
    QCoreApplication::processEvents();
    return center->isVisible() ? center->list()->widgetForTask(task) : nullptr;
  }
};

void complete(FakeDownloads &manager, DownloadTaskPtr task,
              const QByteArray &bytes) {
  QVERIFY(fixture::write(QDir(task->directory()).filePath(task->fileName()),
                         bytes));
  manager.updateTask(task, State::Complete, bytes.size(), bytes.size());
  // 重复、迟到的状态通知不能再次触发发布。
  emit manager.taskChanged(task);
}

QByteArray releaseInfo() {
  const auto name = LauncherUpdater::packageName();
  const auto base =
      "https://github.com/" + LauncherUpdater::repository() + "/releases/";
  const QJsonObject asset{
      {"name", name},
      {"size", 120},
      {"state", "uploaded"},
      {"browser_download_url", base + "download/v1.3.0/" + name},
      {"digest", "sha256:" + QString(64, '1')}};
  return QJsonDocument(QJsonObject{{"tag_name", "v1.3.0"},
                                   {"draft", false},
                                   {"prerelease", false},
                                   {"html_url", base + "tag/v1.3.0"},
                                   {"assets", QJsonArray{asset}}})
      .toJson();
}
} // namespace

class ConsumerTest : public QObject {
  Q_OBJECT

private slots:
  void closeDuringRegistration() {
    QTemporaryDir dir;
    AppContext context;
    DotMinecraft game(context);
    game.dotMinecraftDirectory = QDir(dir.path());
    FakeDownloads manager;
    auto owner = std::make_unique<GameInstaller>(manager, nullptr, false);
    auto pack = std::make_shared<Modpack>(game.dotMinecraftDirectory);
    VersionInstallFile file;
    file.path = pack->game.filePath("mods/cancel.jar");
    file.url = QUrl("https://fixture.invalid/cancel.jar");
    file.size = 5;
    file.sha1 = fixture::hash("first", QCryptographicHash::Sha1);
    pack->files.append(file);
    const auto other = manager.download({"https://fixture.invalid/keep"}, dir.path(), "keep");
    connect(&manager, &DownloadManager::taskAdded, this, [&](const DownloadTaskPtr &) {
      owner.reset();
    });
    owner->downloadModpack(game, pack);
    QTRY_VERIFY(!owner);
    QCOMPARE(manager.tasks().size(), 2);
    const auto abandoned = manager.tasks().last();
    QTRY_COMPARE(abandoned->state(), State::Removed);
    QTRY_VERIFY(!QDir(abandoned->directory()).exists());
    QVERIFY(!other->isTerminal());
    QVERIFY(!QFileInfo::exists(file.path));
    QVERIFY(manager.cancelTask(other));
  }

  void realManagedRetry() {
    if (AriaInstaller::executablePath().isEmpty())
      QSKIP("requires preinstalled aria2c");
    QTemporaryDir dir;
    HttpFixture server;
    QVERIFY(dir.isValid() && server.listen(QHostAddress::LocalHost));
    AppContext context;
    DotMinecraft game(context);
    game.dotMinecraftDirectory = QDir(dir.path());
    AriaManager manager;
    GameInstaller installer(manager, nullptr, false);
    InstallerWindow ui(manager, installer);
    QSignalSpy added(&installer, &GameInstaller::installationTaskAdded);
    QSignalSpy failed(&installer, &GameInstaller::installationFailed);
    QSignalSpy done(&installer, &GameInstaller::installationFinished);
    auto pack = std::make_shared<Modpack>(game.dotMinecraftDirectory);
    VersionInstallFile file;
    file.path = pack->game.filePath("mods/retry.jar");
    file.url = QUrl(server.url("recover"));
    file.size = server.quick.size();
    file.sha1 = fixture::hash(server.quick, QCryptographicHash::Sha1);
    pack->files.append(file);
    installer.downloadModpack(game, pack);
    QTRY_COMPARE(added.size(), 1);
    const auto task = added.first().at(1).value<DownloadTaskPtr>();
    QTRY_COMPARE_WITH_TIMEOUT(task->state(), State::Retryable, 8000);
    QCOMPARE(done.size() + failed.size(), 0);
    QVERIFY(!QFileInfo::exists(file.path));
    auto *card = ui.openTask(task);
    QVERIFY(card && card->isVisible());
    auto *retry = card->findChild<QPushButton *>("downloadRetry");
    QVERIFY(retry && retry->isVisible());
    server.recovered = true;
    QTest::mouseClick(retry, Qt::LeftButton);
    QCOMPARE(manager.tasks().size(), 1);
    QCOMPARE(manager.tasks().first(), task);
    QVERIFY(!manager.retryTask(task));
    QTRY_COMPARE_WITH_TIMEOUT(done.size() + failed.size(), 1, 5000);
    QCOMPARE(done.size(), 1);
    QCOMPARE(added.size(), 1);
    QCOMPARE(task->attempt(), 2);
    QCOMPARE(fixture::read(file.path), server.quick);
    emit manager.taskChanged(task);
    QTest::qWait(300);
    QCOMPARE(done.size(), 1);
    QCOMPARE(failed.size(), 0);
    QVERIFY(!manager.retryTask(task));
  }

  void realGameCancellation() {
    if (AriaInstaller::executablePath().isEmpty())
      QSKIP("requires preinstalled aria2c");
    QTemporaryDir dir;
    HttpFixture server;
    QVERIFY(dir.isValid() && server.listen(QHostAddress::LocalHost));
    AppContext context;
    DotMinecraft game(context);
    game.dotMinecraftDirectory = QDir(dir.path());
    AriaManager manager;
    GameInstaller installer(manager, nullptr, false);
    InstallerWindow ui(manager, installer);
    QSignalSpy added(&installer, &GameInstaller::installationTaskAdded);
    QSignalSpy failed(&installer, &GameInstaller::installationFailed);
    QSignalSpy done(&installer, &GameInstaller::installationFinished);
    installer.installVanilla(
        game, {"demo", "release", QUrl(server.url("slow")), {}, {}}, "temp",
        true);
    QTRY_COMPARE(added.size(), 1);
    const auto task = added.first().at(1).value<DownloadTaskPtr>();
    QCOMPARE(task->category(), Category::Game);
    QTRY_COMPARE_WITH_TIMEOUT(task->state(), State::Active, 8000);
    auto *card = ui.openTask(task);
    QVERIFY(card && card->isVisible());
    auto *toggle = card->findChild<QPushButton *>("downloadToggle");
    QVERIFY(toggle && toggle->isVisible());
    QTest::mouseClick(toggle, Qt::LeftButton);
    QTRY_COMPARE(task->state(), State::Paused);
    QTest::qWait(550);
    QVERIFY(installer.isInstalling());
    QCOMPARE(done.size() + failed.size(), 0);
    QVERIFY(!QFileInfo::exists(dir.filePath("versions/temp/temp.json")));
    auto *cancel = card->findChild<QPushButton *>("downloadCancel");
    QVERIFY(cancel && cancel->isVisible());
    QTest::mouseClick(cancel, Qt::LeftButton);
    auto *box = card->findChild<QMessageBox *>("downloadCancelConfirmation");
    QVERIFY(box && box->isVisible());
    QCOMPARE(box->defaultButton(), box->button(QMessageBox::No));
    QTest::mouseClick(box->button(QMessageBox::Yes), Qt::LeftButton);
    QTRY_COMPARE(failed.size(), 1);
    QCOMPARE(task->state(), State::Removed);
    QCOMPARE(done.size(), 0);
    QVERIFY(!installer.isInstalling());
    QTRY_VERIFY(!QDir(task->directory()).exists());
    QVERIFY(!QFileInfo::exists(dir.filePath("versions/temp/temp.json")));
    QVERIFY(!manager.retryTask(task));
  }

#ifdef ZML_DOWNLOAD_WIRING
  void cancelOnlyRelatedTransfers() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    AppContext context;
    DotMinecraft game(context);
    game.dotMinecraftDirectory = QDir(dir.path());
    FakeDownloads manager;
    GameInstaller installer(manager, nullptr, false);
    QSignalSpy failed(&installer, &GameInstaller::installationFailed);
    QSignalSpy done(&installer, &GameInstaller::installationFinished);
    auto unrelated = manager.download({}, dir.path(), "keep");
    auto pack = std::make_shared<Modpack>(game.dotMinecraftDirectory);
    for (const QString &name : {QString("first.jar"), QString("second.jar")}) {
      VersionInstallFile file;
      file.path = pack->game.filePath("mods/" + name);
      file.url = QUrl("https://cdn.example.test/" + name);
      file.size = 100;
      pack->files.append(file);
    }
    installer.downloadModpack(game, pack);
    QTRY_COMPARE(manager.tasks().size(), 3);
    const auto first = manager.tasks().at(1);
    const auto second = manager.tasks().at(2);
    QVERIFY(manager.pauseTask(second));
    QVERIFY(manager.cancelTask(first));
    QTRY_COMPARE(failed.size(), 1);
    QCOMPARE(done.size(), 0);
    QCOMPARE(first->state(), State::Removed);
    QCOMPARE(second->state(), State::Removed);
    QCOMPARE(unrelated->state(), State::Waiting);
    QTRY_VERIFY(!QDir(first->directory()).exists());
    QVERIFY(!QDir(second->directory()).exists());
    QVERIFY(!pack->game.exists("mods/first.jar"));
    QVERIFY(!pack->game.exists("mods/second.jar"));
    emit manager.taskChanged(second);
    QCOMPARE(failed.size(), 1);
  }

  void ownerDestructionCancelsPrivateWork() {
    FakeDownloads manager;
    auto installer = std::make_unique<GameInstaller>(manager, nullptr, false);
    installer->fetchVanillaManifest();
    QTRY_COMPARE(manager.tasks().size(), 1);
    const auto task = manager.tasks().first();
    QVERIFY(manager.pauseTask(task));
    installer.reset();
    QTRY_COMPARE(task->state(), State::Removed);
    QTRY_VERIFY(!QDir(task->directory()).exists());
  }
#endif

#ifdef ZML_DOWNLOAD_LONG_TESTS
  void pausePastRealDeadlines() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    AppContext context;
    context.launcherProfileDir = QDir(dir.path());
    context.javaConfig = dir.filePath("java.json");
    FakeDownloads manager;
    GameInstaller game(manager, nullptr, false);
    zml::java::JavaRuntimeInstaller java(context, manager);
    QSignalSpy gameFailed(&game, &GameInstaller::manifestFetchFailed);
    QSignalSpy javaFailed(&java, &zml::java::JavaRuntimeInstaller::failed);
    game.fetchVanillaManifest();
    java.install(21);
    QTRY_COMPARE(manager.tasks().size(), 2);
    for (const auto &task : manager.tasks())
      QVERIFY(manager.pauseTask(task));
    // 清单限时 30 秒，Java 停滞限时 120 秒。使用生产常量和实际 Qt 事件循环。
    QTest::qWait(122000);
    QCOMPARE(gameFailed.size() + javaFailed.size(), 0);
    QVERIFY(java.busy());
    for (const auto &task : manager.tasks()) {
      QCOMPARE(task->state(), State::Paused);
      QVERIFY(manager.resumeTask(task));
      QVERIFY(manager.cancelTask(task));
    }
    QTRY_COMPARE(gameFailed.size(), 1);
    QTRY_COMPARE(javaFailed.size(), 1);
    QVERIFY(!QFileInfo::exists(context.javaConfig));
  }
#endif

  void manifestCancellation() {
    FakeDownloads manager;
    GameInstaller installer(manager, nullptr, false);
    QSignalSpy failed(&installer, &GameInstaller::manifestFetchFailed);
    QSignalSpy ready(&installer, &GameInstaller::ready);
    installer.fetchVanillaManifest();
    QTRY_COMPARE(manager.tasks().size(), 1);
    const auto task = manager.tasks().first();
    QVERIFY(manager.pauseTask(task));
    QTest::qWait(300);
    QCOMPARE(ready.size() + failed.size(), 0);
    QVERIFY(manager.cancelTask(task));
    QTRY_COMPARE(failed.size(), 1);
    manager.updateTask(task, State::Complete, 9, 9);
    emit manager.taskChanged(task);
    QCOMPARE(ready.size(), 0);
    QVERIFY(!installer.completedManifests.test(GameInstaller::Vanilla));
    QTRY_VERIFY(!QDir(task->directory()).exists());
  }

  void javaCancellationAndFreshInstall() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    AppContext context;
    context.launcherProfileDir = QDir(dir.path());
    context.javaConfig = dir.filePath("java.json");
    const auto target = zml::java::targetFor(context, 21);
    QVERIFY(target);
    const auto archive =
        JavaFixture::archiveBytes(*target, JavaFixture::files(*target));
    const auto manifest =
        JavaFixture::manifest(JavaFixture::entry(*target, archive));
    FakeDownloads manager;
    zml::java::JavaRuntimeInstaller installer(context, manager);
    QSignalSpy installed(&installer,
                         &zml::java::JavaRuntimeInstaller::installed);
    QSignalSpy failed(&installer, &zml::java::JavaRuntimeInstaller::failed);
    installer.install(21);
    QTRY_COMPARE(manager.tasks().size(), 1);
    complete(manager, manager.tasks().first(), manifest);
    QTRY_COMPARE(manager.tasks().size(), 2);
    const auto task = manager.tasks().last();
    QCOMPARE(task->category(), Category::Java);
    QVERIFY(manager.pauseTask(task));
    QTest::qWait(450);
    QVERIFY(installer.busy());
    QCOMPARE(installed.size() + failed.size(), 0);
    QVERIFY(manager.cancelTask(task));
    QTRY_COMPARE(failed.size(), 1);
    emit manager.taskChanged(task);
    QCOMPARE(installed.size(), 0);
    QVERIFY(!QFileInfo::exists(context.javaConfig));
    QVERIFY(context.jvmList.isEmpty());
    QTRY_VERIFY(!QDir(task->directory()).exists());
    installer.install(21);
    QTRY_COMPARE(manager.tasks().size(), 3);
    complete(manager, manager.tasks().last(), manifest);
    QTRY_COMPARE(manager.tasks().size(), 4);
    complete(manager, manager.tasks().last(), archive);
    QTRY_COMPARE(installed.size(), 1);
    QCOMPARE(context.jvmList.size(), 1);
    QCOMPARE(failed.size(), 1);
#ifdef ZML_DOWNLOAD_WIRING
    installer.install(21);
    QTRY_COMPARE(manager.tasks().size(), 5);
    const auto pending = manager.tasks().last();
    QVERIFY(manager.pauseTask(pending));
    installer.cancel();
    QTRY_COMPARE(pending->state(), State::Removed);
    QVERIFY(!installer.busy());
    QCOMPARE(installed.size(), 1);
    QCOMPARE(failed.size(), 1);
#endif
  }

  void updaterCancellation() {
    if (LauncherUpdater::packageName().isEmpty())
      QSKIP("no release package on this architecture");
    using Phase = LauncherUpdater::State;
    QTemporaryDir dir;
    TestHttpServer http;
    QVERIFY(dir.isValid() && http.listen(QHostAddress::LocalHost));
    http.respond = [](const auto &) -> ApiResponse {
      return {200, releaseInfo(), "application/json", {}, 0};
    };
    const auto target = dir.filePath("test-binary");
    QVERIFY(fixture::write(target, "original"));
    FakeDownloads manager;
    LauncherUpdater updater(manager);
    updater.useLoopback(http.serverPort(), target);
    updater.check();
    QTRY_COMPARE(updater.state(), Phase::Available);
    updater.download();
    QCOMPARE(manager.tasks().size(), 1);
    const auto task = manager.tasks().first();
    QCOMPARE(task->category(), Category::LauncherUpdate);
    QVERIFY(manager.pauseTask(task));
    QCOMPARE(updater.state(), Phase::Downloading);
    QVERIFY(manager.cancelTask(task));
    QCOMPARE(updater.state(), Phase::Error);
    emit manager.taskChanged(task);
    updater.installConfirmed();
    QCOMPARE(fixture::read(target), "original");
    QTRY_VERIFY(!QDir(task->directory()).exists());
#ifdef ZML_DOWNLOAD_WIRING
    updater.check();
    QTRY_COMPARE(updater.state(), Phase::Available);
    updater.download();
    const auto other = manager.tasks().last();
    QVERIFY(manager.pauseTask(other));
    updater.cancel();
    QCOMPARE(updater.state(), Phase::Idle);
    QCOMPARE(other->state(), State::Removed);
    QCOMPARE(fixture::read(target), "original");
#endif
  }

  void resourceCancellationAndCommitOnce() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QDir root(dir.path()), game(dir.filePath("instances/example"));
    QVERIFY(game.mkpath("."));
    const InstanceResources resources(game, ModLibrary(root));
    const auto zip = fixture::zip(
        {{"pack.mcmeta", R"({"pack":{"pack_format":16,"description":"Test"}})"},
         {"assets/example/file", "data"}});
    const auto file =
        fixture::file("pack.zip", zip, "https://cdn.example.test/archive.zip");
    const auto target = game.filePath("resourcepacks/pack.zip");
    FakeDownloads manager;
    int calls = 0;
    QString error;
    auto begin = [&] {
      installResource(manager, resources, {}, {"modrinth", "demo", "r1"}, file,
                      {}, [&](const auto result) {
                        ++calls;
                        error = result ? QString{} : result.error();
                      });
    };
    begin();
    QTRY_VERIFY(!manager.tasks().isEmpty() || calls);
    QVERIFY2(!manager.tasks().isEmpty(), qPrintable(error));
    auto task = manager.tasks().last();
#ifdef ZML_DOWNLOAD_WIRING
    QCOMPARE(task->category(), Category::Resource);
#endif
    QVERIFY(manager.pauseTask(task));
    QTest::qWait(350);
    QCOMPARE(calls, 0);
    QVERIFY(manager.cancelTask(task));
    QTRY_COMPARE(calls, 1);
    QVERIFY(!error.isEmpty());
    emit manager.taskChanged(task);
    QVERIFY(!QFileInfo::exists(target));
    begin();
    QTRY_COMPARE(manager.tasks().size(), 2);
    task = manager.tasks().last();
    complete(manager, task, zip);
    QTRY_COMPARE(calls, 2);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(fixture::read(target), zip);
    emit manager.taskChanged(task);
    QTest::qWait(100);
    QCOMPARE(calls, 2);
  }

  void modInstallCancellation() {
    fixture::Fixture f;
    FakeDownloads manager;
    const auto release = f.add("alpha", 1, "alpha.jar");
    PlannedMod item;
    item.ref = {"modrinth", "alpha", release.releaseId};
    item.title = "Alpha";
    item.file = release.files.first();
    item.version = release.version;
    item.isRoot = true;
    int calls = 0;
    ModInstallOutcome outcome;
    installMods(
        manager, f.t.library(), instanceModDirectory(f.t.instance, true),
        {item}, {}, f.t.index, [](const auto &) {},
        [&](ModInstallOutcome result) {
          ++calls;
          outcome = std::move(result);
        });
    QTRY_VERIFY(!manager.tasks().isEmpty() || calls);
    QVERIFY2(!manager.tasks().isEmpty(), qPrintable(outcome.error));
    auto task = manager.tasks().last();
    QCOMPARE(task->category(), Category::Mod);
    QVERIFY(manager.pauseTask(task));
    QCOMPARE(calls, 0);
    QVERIFY(manager.cancelTask(task));
    QTRY_COMPARE(calls, 1);
    QVERIFY(!outcome.error.isEmpty());
    emit manager.taskChanged(task);
    QCOMPARE(calls, 1);
    QCOMPARE(outcome.installedCount, 0);
    QVERIFY(!f.t.instance.exists("mods/alpha.jar"));
  }

  void modUpdateCancellation() {
    fixture::Fixture f;
    f.add("alpha", 1, "old.jar");
    f.add("alpha", 2, "new.jar");
    QVERIFY(f.install("alpha"));
    const auto plan = f.select({{"old.jar", "alpha2"}});
    QVERIFY2(ModUpdate::executable(plan), qPrintable(ModUpdate::preview(plan)));
    const auto before = fixture::read(f.t.instance.filePath("mods/old.jar"));
    const auto index = fixture::read(f.t.instance.filePath("zml/mods.json"));
    auto cancelled = std::make_shared<std::atomic_bool>(false);
    FakeDownloads manager;
    int calls = 0;
    QString error;
    auto begin = [&] {
      ModUpdate::apply(
          manager, plan, {},
          [&](ModUpdate::Result<void> result) {
            ++calls;
            if (!result)
              error = result.error();
          },
          cancelled);
    };
    begin();
    QTRY_VERIFY(!manager.tasks().isEmpty() || calls);
    QVERIFY2(!manager.tasks().isEmpty(), qPrintable(error));
    auto task = manager.tasks().first();
    QVERIFY(manager.pauseTask(task));
    QTest::qWait(350);
    QCOMPARE(calls, 0);
    QVERIFY(manager.cancelTask(task));
    QTRY_COMPARE(calls, 1);
    QVERIFY(!error.isEmpty());
    emit manager.taskChanged(task);
    QCOMPARE(calls, 1);
    QCOMPARE(fixture::read(f.t.instance.filePath("mods/old.jar")), before);
    QCOMPARE(fixture::read(f.t.instance.filePath("zml/mods.json")), index);
    QVERIFY(!f.t.instance.exists("mods/new.jar"));
#ifdef ZML_DOWNLOAD_WIRING
    QCOMPARE(task->category(), Category::ModUpdate);
    QVERIFY(cancelled->load());
    cancelled->store(false);
    begin();
    QTRY_COMPARE(manager.tasks().size(), 2);
    auto pending = manager.tasks().last();
    QVERIFY(manager.pauseTask(pending));
    cancelled->store(true);
    QTRY_COMPARE(calls, 2);
    QCOMPARE(pending->state(), State::Removed);
    QCOMPARE(fixture::read(f.t.instance.filePath("mods/old.jar")), before);
#endif
  }
};

QTEST_MAIN(ConsumerTest)
#include "ConsumerTest.moc"
