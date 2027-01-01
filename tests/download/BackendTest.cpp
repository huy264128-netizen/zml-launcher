#include "Download/MirrorSources.hpp"
#include "Download/AriaManager.hpp"
#include "Fixtures.hpp"

#include <QFile>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>
#include <future>

using State = DownloadTask::State;
using Action = DownloadTask::Action;
using Category = DownloadTask::Category;

static QByteArray readFile(const QString &path) {
  QFile file(path);
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

static bool noScratch(const QTemporaryDir &dir) {
  return QDir(dir.path())
      .entryList({".zml-transfer-*"}, QDir::Hidden | QDir::Dirs)
      .isEmpty();
}

class BackendTest : public QObject {
  Q_OBJECT
private slots:
  void registry() {
    FakeDownloads manager;
    QSignalSpy added(&manager, &DownloadManager::taskAdded);
    QSignalSpy changed(&manager, &DownloadManager::taskChanged);
    QSignalSpy forgotten(&manager, &DownloadManager::taskForgotten);
    auto a = manager.downloadFor(Category::Game,
                                 {"https://user:pass@host.test/x?q=token"}, ".",
                                 "a", "游戏清单");
    QCOMPARE(a->sourceHost(), "host.test");
    QCOMPARE(a->category(), Category::Game);
    QCOMPARE(a->displayName(), "游戏清单");
    QVERIFY(a->isManaged());
    manager.registerTask(a);
    auto b = DownloadTaskPtr::create(QStringList{}, ".", "b");
    manager.updateTask(a, State::Active, 50, 100, {}, 16);
    manager.updateTask(b, State::Active, 5, 0, {}, 3);
    QCOMPARE(added.size(), 2);
    QCOMPARE(manager.tasks().size(), 2);
    QCOMPARE(manager.summary().active, 2);
    QCOMPARE(manager.summary().knownReceived, 50);
    QCOMPARE(manager.summary().knownTotal, 100);
    QCOMPARE(manager.summary().received, 55);
    QCOMPARE(manager.summary().unknownSize, 1);
    QCOMPARE(manager.summary().bytesPerSecond, 19);
    QVERIFY(manager.pauseTask(a));
    QVERIFY(!manager.pauseTask(a));
    QVERIFY(a->isSuspended() && !a->isTerminal());
    QCOMPARE(manager.summary().bytesPerSecond, 3);
    QVERIFY(manager.resumeTask(a));
    QVERIFY(manager.cancelTask(a));
    QVERIFY(!manager.cancelTask(a));
    QVERIFY(!manager.retryTask(a));
    const auto notifications = changed.count();
    manager.updateTask(a, State::Complete, 100, 100);
    QCOMPARE(changed.count(), notifications);
    QCOMPARE(a->state(), State::Removed);
    QCOMPARE(manager.summary().cancelled, 1);
    manager.clearFinished();
    QCOMPARE(forgotten.size(), 1);
    QCOMPARE(manager.tasks(), QList<DownloadTaskPtr>{b});
    manager.updateTask(b, State::Failed, -1, -1, "fixture", 100);
    QCOMPARE(b->bytesPerSecond(), 0);
    QCOMPARE(b->completedBytes(), 0);
    auto copy = manager.retryTask(b);
    QVERIFY(copy && copy != b);
    QCOMPARE(copy->attempt(), 2);
    QVERIFY(!manager.retryTask(b));
    QCOMPARE(b->state(), State::Failed);
    manager.controls = false;
    QVERIFY(!manager.can(copy, Action::Pause));
  }

  void historyAndDestruction() {
    DownloadTaskPtr active;
    {
      FakeDownloads manager;
      active = manager.download({}, ".", "active");
      auto failed = manager.download({}, ".", "failed");
      manager.updateTask(failed, State::Failed, 0, 0, "error");
      for (int i = 0; i < DownloadManager::historyLimit + 75; ++i) {
        auto task = manager.download({}, ".", "ok");
        manager.updateTask(task, State::Complete, 1, 1);
      }
      QCOMPARE(manager.tasks().size(), DownloadManager::historyLimit + 1);
      QVERIFY(manager.tasks().contains(active));
      QVERIFY(manager.tasks().contains(failed));
      QCOMPARE(manager.summary().failed, 1);
    }
    QCOMPARE(active->state(), State::Removed);
  }

  void storageReservation() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    AriaManager manager;
    const QStringList urls{"http://127.0.0.1:1/example"};
    auto lease = manager.reserveStorageIfIdle();
    QVERIFY(lease && !manager.reserveStorageIfIdle());
    auto worker = lease;
    lease.reset();
    auto rejected = manager.downloadFor(Category::Resource, urls, dir.path(), "managed");
    QCOMPARE(rejected->state(), State::Failed);
    QVERIFY(rejected->error().contains("回收"));
    QVERIFY(!manager.retryTask(rejected));
    auto plain = manager.download(urls, dir.path(), "plain");
    QCOMPARE(plain->state(), State::Failed);
    QVERIFY(!manager.retryTask(plain));
    QVERIFY(!manager.isReady() && noScratch(dir));
    worker.reset();
    auto active = manager.downloadFor(Category::Resource, urls, dir.path(), "managed");
    QVERIFY(!active->isTerminal() && active != rejected);
    QVERIFY(!manager.reserveStorageIfIdle());
    QVERIFY(manager.pauseTask(active));
    QVERIFY(!manager.reserveStorageIfIdle());
    QVERIFY(manager.cancelTask(active));
    QCOMPARE(active->state(), State::Removed);
    QVERIFY(manager.reserveStorageIfIdle());
    QVERIFY(noScratch(dir));
  }

  void storageDuringRegistration() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    AriaManager manager;
    const auto reserve = manager.storageReserver();
    const QStringList urls{"http://127.0.0.1:1/example"};
    // 同步观察者可在 submit 返回前取消。此时任务已终止，生产方仍在登记栈内。
    int observed = 0;
    connect(&manager, &DownloadManager::taskAdded, &manager, [&](const DownloadTaskPtr &task) {
      ++observed;
      QVERIFY(manager.cancelTask(task));
      QCOMPARE(task->state(), State::Removed);
      QVERIFY(!std::async(std::launch::async, reserve).get());
    });
    for (bool managed : {false, true}) {
      const auto task = managed ? manager.downloadFor(Category::Game, urls, dir.path(), "game")
                                : manager.download(urls, dir.path(), "plain");
      QVERIFY(task && task->state() == State::Removed);
      QVERIFY(std::async(std::launch::async, reserve).get());
    }
    QCOMPARE(observed, 2);
    QVERIFY(!manager.isReady() && noScratch(dir));
  }

  void validationAndEarlyControls() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    AriaManager manager;
    QVERIFY(!manager.isReady());
    QCOMPARE(manager.concurrency(), 32);
    QVERIFY(!manager.setConcurrency(0));
    QVERIFY(!manager.setConcurrency(DownloadManager::maxConcurrency + 1));
    QVERIFY(manager.setConcurrency(DownloadManager::maxConcurrency));
    QCOMPARE(manager.concurrency(), DownloadManager::maxConcurrency);
    QVERIFY(manager.setConcurrency(32));
    QSignalSpy added(&manager, &DownloadManager::taskAdded);
    auto task =
        manager.download({"http://127.0.0.1:1/example"}, dir.path(), "name");
    QCOMPARE(manager.download(task->urls(), dir.path() + "/.", "name"), task);
    QCOMPARE(added.size(), 1);
    QCOMPARE(
        manager.download({"http://127.0.0.1:1/x"}, dir.path(), "name")->state(),
        State::Failed);
    QCOMPARE(manager.download({}, dir.path(), "name")->state(), State::Failed);
    QCOMPARE(
        manager.download({"file:///etc/passwd"}, dir.path(), "name")->state(),
        State::Failed);
    QCOMPARE(manager.download(task->urls(), dir.path(), "../name")->state(),
             State::Failed);
    QCOMPARE(manager.download(task->urls(), dir.path(), "a\\b")->state(),
             State::Failed);
    QVERIFY(manager.pauseTask(task));
    QCOMPARE(task->state(), State::Paused);
    QVERIFY(manager.resumeTask(task));
    QVERIFY(manager.cancelTask(task));
    QCOMPARE(task->state(), State::Removed);
    QCoreApplication::processEvents();
    QVERIFY(!manager.isReady());
    QVERIFY(noScratch(dir));
  }

  void sharedStartupAndRpc() {
    if (AriaInstaller::executablePath().isEmpty())
      QSKIP("requires preinstalled aria2c");
    AriaManager manager;
    int callbacks = 0;
    QString startupError;
    const auto ready = [&](bool ok, const QString &error) {
      ++callbacks;
      if (!ok)
        startupError = error;
    };
    manager.ensureReady(ready);
    manager.ensureReady(ready);
    QTRY_COMPARE_WITH_TIMEOUT(callbacks, 2, 9000);
    QVERIFY2(manager.isReady(), qPrintable(startupError));
    manager.ensureReady(ready);
    QCOMPARE(callbacks, 3);

    QJsonArray calls{QJsonObject{{"methodName", "aria2.getVersion"}},
                     QJsonObject{{"methodName", "aria2.getGlobalStat"},
                                 {"params", QJsonArray{}}}};
    QJsonArray results;
    QString failure;
    manager.sendRpc("system.multicall", {QJsonValue(calls)},
                    [&](const QJsonValue &response, const QString &error) {
                      failure = error;
                      results = response.toArray();
                    });
    QTRY_VERIFY(!results.isEmpty() || !failure.isEmpty());
    QVERIFY2(failure.isEmpty(), qPrintable(failure));
    QCOMPARE(results.size(), 2);
    const auto versions = results.at(0).toArray();
    const auto stats = results.at(1).toArray();
    QCOMPARE(versions.size(), 1);
    QCOMPARE(stats.size(), 1);
    QVERIFY(!versions.at(0).toObject().value("version").toString().isEmpty());
    QCOMPARE(stats.at(0).toObject().value("numActive").toString(), "0");
    QVERIFY(manager.tasks().isEmpty());

    manager.sendRpc(
        "aria2.tellStatus", {"1234567890123456"},
        [&](const QJsonValue &, const QString &error) { failure = error; });
    QTRY_VERIFY(!failure.isEmpty());
    QVERIFY(manager.isReady());
    QCOMPARE(callbacks, 3);
  }

  void resourceRouting() {
    using namespace zml::sources;
    const auto restore = qScopeGuard([] {
      Routes::setEnabled(Platform::Modrinth, {"official"});
      Routes::setEnabled(Platform::CurseForge, {"official"});
    });
    QVERIFY(Routes::setEnabled(Platform::Modrinth, {"mcim", "official"}));
    QVERIFY(Routes::setEnabled(Platform::CurseForge, {"mcim"}));
    FakeDownloads manager;
    const QString file = "https://cdn.modrinth.com/data/a%20b.jar";
    const QString edge = "https://edge.forgecdn.net/files/a.jar";
    const QString unchanged = "https://mediafilez.forgecdn.net/files/a.jar";
    for (auto category : {Category::Mod, Category::ModUpdate, Category::Resource, Category::Game}) {
      const auto task = manager.downloadFor(category, {file, edge, unchanged, edge + "?token=secret"}, ".", "a");
      QCOMPARE(task->urls(), QStringList({"https://mod.mcimirror.top/data/a%20b.jar", file,
                                         "https://mod.mcimirror.top/files/a.jar", unchanged, edge + "?token=secret"}));
    }
    QVERIFY(Routes::setEnabled(Platform::Modrinth, {"official", "mcim"}));
    QCOMPARE(fileUrls({file}), QStringList({file, "https://mod.mcimirror.top/data/a%20b.jar"}));
    QVERIFY(!Routes::setEnabled(Platform::Modrinth, {}));
    QVERIFY(!Routes::setEnabled(Platform::Modrinth, {"mcim", "mcim"}));
    QCOMPARE(Routes::enabled(Platform::Modrinth), QStringList({"official", "mcim"}));
  }

  void gameMirrors() {
    using namespace zml::sources;
    FakeDownloads manager;
    auto check = [&](Platform service, QString original, QString expected) {
      const QString mirror = "https://bmclapi2.bangbang93.com/" + expected;
      const QString url = "https://" + original;
      QVERIFY(Routes::setEnabled(service, {"bmclapi", "official"}));
      auto reset = qScopeGuard([&] { Routes::setEnabled(service, {"official"}); });
      for (auto category : {Category::Game, Category::Manifest}) {
        const auto task = manager.downloadFor(category, {url}, ".", "file");
        QCOMPARE(task->urls(), QStringList({mirror, url}));
      }
      QVERIFY(Routes::setEnabled(service, {"bmclapi"}));
      QCOMPARE(fileUrls({url}), QStringList({mirror}));
      QCOMPARE(fileUrls({url + "?x=1"}), QStringList({url + "?x=1"}));
    };
    check(Platform::Minecraft, "piston-meta.mojang.com/mc/game/version_manifest_v2.json", "mc/game/version_manifest_v2.json");
    check(Platform::Minecraft, "piston-data.mojang.com/v1/objects/a/client.jar", "v1/objects/a/client.jar");
    check(Platform::Assets, "resources.download.minecraft.net/ab/ab123", "assets/ab/ab123");
    check(Platform::Libraries, "libraries.minecraft.net/org/a.jar", "maven/org/a.jar");
    check(Platform::Forge, "maven.minecraftforge.net/net/a.jar.sha1", "maven/net/a.jar.sha1");
    check(Platform::NeoForge, "maven.neoforged.net/releases/net/neoforged/neoforge/a.jar", "maven/net/neoforged/neoforge/a.jar");
    check(Platform::Fabric, "meta.fabricmc.net/v2/versions", "fabric-meta/v2/versions");
    check(Platform::Quilt, "maven.quiltmc.org/repository/release/org/a.jar", "maven/org/a.jar");
  }

  void orderedTransfers() {
    if (AriaInstaller::executablePath().isEmpty())
      QSKIP("requires preinstalled aria2c");
    QTemporaryDir dir;
    HttpFixture server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    AriaManager manager;
    auto task = manager.downloadFor(Category::Resource,
        {server.url("missing"), server.url("fast"), server.url("unused")}, dir.path(), "item");
    QTRY_VERIFY_WITH_TIMEOUT(task->isTerminal() || task->isSuspended(), 12000);
    QCOMPARE(task->state(), State::Complete);
    QVERIFY(server.requests.value("missing") > 0);
    QCOMPARE(server.requests.value("fast"), 1);
    QCOMPARE(server.requests.value("unused"), 0);
    QCOMPARE(readFile(dir.filePath("item")), server.quick);
  }

  void realTransfers() {
    if (AriaInstaller::executablePath().isEmpty())
      QSKIP("aria2c must be preinstalled; never invoke the installer in tests");
    QTemporaryDir dir;
    HttpFixture server;
    QVERIFY(dir.isValid());
    QVERIFY(server.listen(QHostAddress::LocalHost));
    AriaManager manager;
    auto normal = manager.download({server.url("fast")}, dir.path());
    auto empty = manager.download({server.url("empty")}, dir.path());
    auto unknown = manager.download({server.url("unknown")}, dir.path());
    QTRY_VERIFY_WITH_TIMEOUT(normal->isTerminal(), 12000);
    QVERIFY2(normal->state() == State::Complete, qPrintable(normal->error()));
    QCOMPARE(readFile(dir.filePath("fast")), server.quick);
    QTRY_VERIFY_WITH_TIMEOUT(empty->isTerminal(), 10000);
    QVERIFY2(empty->state() == State::Complete, qPrintable(empty->error()));
    QVERIFY(QFileInfo::exists(dir.filePath("empty")));
    QTRY_VERIFY_WITH_TIMEOUT(unknown->isTerminal(), 10000);
    QVERIFY2(unknown->state() == State::Complete, qPrintable(unknown->error()));
    QCOMPARE(readFile(dir.filePath("unknown")), server.quick);
    QCOMPARE(manager.summary().complete, 3);
    QVERIFY(noScratch(dir));
    QCOMPARE(
        manager.download({server.url("other")}, dir.path(), "fast")->state(),
        State::Failed);
    QCOMPARE(readFile(dir.filePath("fast")), server.quick);
  }

  void pauseResumeCancelAndQueue() {
    if (AriaInstaller::executablePath().isEmpty())
      QSKIP("requires preinstalled aria2c");
    QTemporaryDir dir;
    HttpFixture server;
    QVERIFY(dir.isValid());
    QVERIFY(server.listen(QHostAddress::LocalHost));
    AriaManager manager;
    QVERIFY(manager.setConcurrency(1));
    auto first = manager.download({server.url("slow")}, dir.path(), "one");
    auto second = manager.download({server.url("slow-2")}, dir.path(), "two");
    QCOMPARE(manager.download(first->urls(), dir.path(), "one"), first);
    QTRY_VERIFY_WITH_TIMEOUT(
        first->bytesPerSecond() > 0 && first->completedBytes() > 0, 8000);
    QCOMPARE(second->state(), State::Waiting);
    QCOMPARE(server.requests.value("slow-2"), 0);
    QVERIFY(!QFileInfo::exists(dir.filePath("one")));
    QVERIFY(manager.pauseTask(first));
    QVERIFY(!manager.pauseTask(first));
    QTRY_COMPARE_WITH_TIMEOUT(first->state(), State::Paused, 4000);
    QCOMPARE(first->bytesPerSecond(), 0);
    QVERIFY(!first->isTerminal());
    const auto gid = first->gid();
    QString remoteState;
    manager.sendRpc("aria2.tellStatus", {gid, QJsonArray{"status"}},
                    [&](const auto &result, const auto &) {
                      remoteState =
                          result.toObject().value("status").toString();
                    });
    QTRY_COMPARE(remoteState, "paused");
    QTRY_COMPARE_WITH_TIMEOUT(second->state(), State::Active, 4000);
    QVERIFY(manager.resumeTask(first));
    QCOMPARE(first->state(), State::Waiting);
    QVERIFY(manager.cancelTask(second));
    QVERIFY(!manager.cancelTask(second));
    QTRY_COMPARE_WITH_TIMEOUT(second->state(), State::Removed, 4000);
    QVERIFY(!QFileInfo::exists(dir.filePath("two")));
    QTRY_COMPARE_WITH_TIMEOUT(first->state(), State::Complete, 10000);
    QCOMPARE(first->gid(), gid);
    QCOMPARE(readFile(dir.filePath("one")), server.slow);
    QVERIFY(noScratch(dir));
  }

  void retryAndLateCompletion() {
    if (AriaInstaller::executablePath().isEmpty())
      QSKIP("requires preinstalled aria2c");
    QTemporaryDir dir;
    HttpFixture server;
    QVERIFY(dir.isValid());
    QVERIFY(server.listen(QHostAddress::LocalHost));
    AriaManager manager;
    auto failed = manager.download({server.url("recover?secret=hidden")},
                                   dir.path(), "a");
    QTRY_COMPARE_WITH_TIMEOUT(failed->state(), State::Failed, 10000);
    QVERIFY(!failed->error().isEmpty());
    QVERIFY(!failed->error().contains("hidden"));
    QVERIFY(!QFileInfo::exists(dir.filePath("a")));
    server.recovered = true;
    {
      const auto held = manager.reserveStorageIfIdle();
      QVERIFY(held);
      QVERIFY(!manager.can(failed, Action::Retry));
      QVERIFY(!manager.retryTask(failed));
    }
    QVERIFY(manager.can(failed, Action::Retry));
    auto next = manager.retryTask(failed);
    QVERIFY(next && next != failed);
    QVERIFY(!manager.retryTask(failed));
    QTRY_COMPARE_WITH_TIMEOUT(next->state(), State::Complete, 5000);
    QVERIFY(next->gid() != failed->gid());
    QCOMPARE(failed->state(), State::Failed);
    QCOMPARE(readFile(dir.filePath("a")), server.quick);

    server.recovered = false;
    auto managed = manager.downloadFor(
        Category::Resource, {server.url("recover")}, dir.path(), "b");
    int terminals = 0;
    connect(&manager, &DownloadManager::taskChanged, &manager,
            [&](const auto &task) {
              if (task == managed && task->isTerminal())
                ++terminals;
            });
    QTRY_COMPARE_WITH_TIMEOUT(managed->state(), State::Retryable, 6000);
    QVERIFY(!managed->isTerminal());
    QVERIFY(!manager.reserveStorageIfIdle());
    QVERIFY(!managed->error().isEmpty());
    QCOMPARE(terminals, 0);
    QVERIFY(!manager.resumeTask(managed));
    server.recovered = true;
    QCOMPARE(manager.retryTask(managed), managed);
    QVERIFY(!manager.retryTask(managed));
    QTRY_COMPARE_WITH_TIMEOUT(managed->state(), State::Complete, 5000);
    QCOMPARE(terminals, 1);
    QCOMPARE(managed->attempt(), 2);
    QCOMPARE(readFile(dir.filePath("b")), server.quick);
    auto cancelled = manager.downloadFor(
        Category::Java, {server.url("missing")}, dir.path(), "c");
    QTRY_COMPARE_WITH_TIMEOUT(cancelled->state(), State::Retryable, 5000);
    QVERIFY(manager.cancelTask(cancelled));
    QCOMPARE(cancelled->state(), State::Removed);
    QVERIFY(!manager.retryTask(cancelled));
    QVERIFY(!QFileInfo::exists(dir.filePath("c")));
    QVERIFY(noScratch(dir));
  }

  void incompleteResponseAndDuplicateRetry() {
    if (AriaInstaller::executablePath().isEmpty())
      QSKIP("requires preinstalled aria2c");
    QTemporaryDir dir;
    HttpFixture server;
    QVERIFY(dir.isValid() && server.listen(QHostAddress::LocalHost));
    AriaManager manager;
    auto broken =
        manager.download({server.url("truncated")}, dir.path(), "one");
    QTRY_VERIFY_WITH_TIMEOUT(broken->isTerminal(), 10000);
    QCOMPARE(broken->state(), State::Failed);
    QVERIFY(!broken->error().isEmpty());
    QVERIFY(!QFileInfo::exists(dir.filePath("one")));
    QVERIFY(noScratch(dir));

    auto old = manager.download({server.url("slow")}, dir.path(), "two");
    QVERIFY(manager.cancelTask(old));
    auto fresh = manager.download(old->urls(), dir.path(), "two");
    QCOMPARE(fresh->attempt(), 1);
    QVERIFY(!manager.retryTask(old));
    QCOMPARE(manager.tasks().size(), 3);
    QCOMPARE(fresh->attempt(), 1);
    QVERIFY(manager.cancelTask(fresh));
    QFile external(dir.filePath("two"));
    QVERIFY(external.open(QIODevice::NewOnly | QIODevice::WriteOnly));
    QCOMPARE(external.write("keep"), 4);
    external.close();
    QVERIFY(!manager.retryTask(old));
    QCOMPARE(manager.tasks().size(), 3);
    QCOMPARE(readFile(dir.filePath("two")), "keep");
    QVERIFY(noScratch(dir));
  }

  void concurrentSlotsAndDestinationRace() {
    if (AriaInstaller::executablePath().isEmpty())
      QSKIP("requires preinstalled aria2c");
    QTemporaryDir dir;
    HttpFixture server;
    QVERIFY(dir.isValid() && server.listen(QHostAddress::LocalHost));
    AriaManager manager;
    QVERIFY(manager.setConcurrency(2));
    auto a = manager.download({server.url("slow-a")}, dir.path(), "one");
    auto b = manager.download({server.url("slow-b")}, dir.path(), "two");
    auto c = manager.download({server.url("slow-c")}, dir.path(), "three");
    QTRY_COMPARE_WITH_TIMEOUT(manager.summary().active, 2, 8000);
    QCOMPARE(c->state(), State::Waiting);
    QCOMPARE(server.requests.value("slow-c"), 0);
    QVERIFY(c->excludesStallTimeout());
    QVERIFY(manager.setConcurrency(1));
    QVERIFY(manager.cancelTask(a));
    QTRY_COMPARE(a->state(), State::Removed);
    QCOMPARE(server.requests.value("slow-c"), 0);
    QVERIFY(manager.setConcurrency(2));
    QTRY_COMPARE(c->state(), State::Active);
    QVERIFY(!c->excludesStallTimeout());
    QVERIFY(manager.cancelTask(b));
    QFile external(dir.filePath("three"));
    QVERIFY(external.open(QIODevice::NewOnly | QIODevice::WriteOnly));
    QCOMPARE(external.write("keep"), 4);
    external.close();
    QTRY_COMPARE_WITH_TIMEOUT(c->state(), State::Failed, 8000);
    QCOMPARE(readFile(dir.filePath("three")), "keep");
    QTRY_COMPARE(b->state(), State::Removed);
    QVERIFY(noScratch(dir));
  }

  void rpcChangesAndControlRaces() {
    if (AriaInstaller::executablePath().isEmpty())
      QSKIP("requires preinstalled aria2c");
    QTemporaryDir dir;
    HttpFixture server;
    QVERIFY(dir.isValid() && server.listen(QHostAddress::LocalHost));
    AriaManager manager;
    auto paused = manager.download({server.url("slow")}, dir.path(), "paused");
    QTRY_COMPARE_WITH_TIMEOUT(paused->state(), State::Active, 8000);
    QVERIFY(manager.pauseTask(paused));
    QTRY_COMPARE(paused->state(), State::Paused);
    // A low-level RPC consumer may independently remove a paused GID.
    QString removed;
    QString removalError;
    manager.sendRpc("aria2.remove", {paused->gid()},
                    [&](const auto &result, const auto &error) {
                      removed = result.toString();
                      removalError = error;
                    });
    QTRY_VERIFY(!removed.isEmpty() || !removalError.isEmpty());
    QVERIFY2(removalError.isEmpty(), qPrintable(removalError));
    QCOMPARE(removed, paused->gid());
    QString queryStatus;
    QString queryError;
    manager.sendRpc(
        "aria2.tellStatus", {paused->gid(), QJsonArray{"status", "errorCode"}},
        [&](const auto &result, const auto &error) {
          queryStatus = result.toObject().value("status").toString();
          queryError = error;
        });
    QTRY_VERIFY(!queryStatus.isEmpty() || !queryError.isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(paused->isTerminal(), 6000);
    QVERIFY2(
        paused->state() == State::Removed,
        qPrintable(paused->error() + " | " + queryStatus + " | " + queryError));
    QVERIFY(!QFileInfo::exists(dir.filePath("paused")));

    // Enqueue cancellation just behind pump(), while addUri is being sent.
    auto submitted =
        manager.download({server.url("fast")}, dir.path(), "submitted");
    bool hadGid = false;
    QTimer::singleShot(0, &manager, [&] {
      hadGid = !submitted->gid().isEmpty();
      QVERIFY(manager.cancelTask(submitted));
    });
    QTRY_COMPARE_WITH_TIMEOUT(submitted->state(), State::Removed, 5000);
    QVERIFY(hadGid);
    QVERIFY(!QFileInfo::exists(dir.filePath("submitted")));

    auto active =
        manager.download({server.url("slow-race")}, dir.path(), "race");
    QTRY_COMPARE(active->state(), State::Active);
    for (int i = 0; i < 200; ++i)
      manager.refreshTask(active);
    QVERIFY(manager.pauseTask(active));
    QVERIFY(manager.cancelTask(active));
    QTRY_COMPARE_WITH_TIMEOUT(active->state(), State::Removed, 5000);
    QVERIFY(!QFileInfo::exists(dir.filePath("race")));
    QVERIFY(noScratch(dir));
    QVERIFY(manager.isReady());
  }

  void boundedRetryWindow() {
    if (AriaInstaller::executablePath().isEmpty())
      QSKIP("requires preinstalled aria2c");
    QTemporaryDir dir;
    HttpFixture server;
    QVERIFY(dir.isValid() && server.listen(QHostAddress::LocalHost));
    AriaManager manager;
    auto task = manager.downloadFor(Category::Resource, {server.url("missing")},
                                    dir.path(), "pack.zip");
    QTRY_COMPARE_WITH_TIMEOUT(task->state(), State::Retryable, 8000);
    QVERIFY(task->retrySecondsLeft() > 0);
    QVERIFY(task->excludesStallTimeout());
    QVERIFY(manager.can(task, Action::Retry));
    QVERIFY(noScratch(dir));
    QTRY_COMPARE_WITH_TIMEOUT(task->state(), State::Failed, 25000);
    QVERIFY(!task->error().isEmpty());
    QVERIFY(!manager.retryTask(task));
    QVERIFY(!QFileInfo::exists(dir.filePath("pack.zip")));
    QCOMPARE(server.requests.value("missing"), 1);
  }

  void stopDuringWrite() {
    if (AriaInstaller::executablePath().isEmpty())
      QSKIP("requires preinstalled aria2c");
    QTemporaryDir dir;
    HttpFixture server;
    QVERIFY(dir.isValid() && server.listen(QHostAddress::LocalHost));
    DownloadTaskPtr task;
    {
      AriaManager manager;
      task = manager.download({server.url("slow")}, dir.path(), "pending");
      QTRY_VERIFY_WITH_TIMEOUT(task->completedBytes() > 0, 8000);
      QVERIFY(!task->isTerminal());
      QVERIFY(manager.pauseTask(task));
    }
    QCOMPARE(task->state(), State::Removed);
    QCOMPARE(task->bytesPerSecond(), 0);
    QVERIFY(!QFileInfo::exists(dir.filePath("pending")));
    QVERIFY(noScratch(dir));
  }

  void disconnectAndRestart() {
    if (AriaInstaller::executablePath().isEmpty())
      QSKIP("requires preinstalled aria2c");
    QTemporaryDir dir;
    HttpFixture server;
    QVERIFY(dir.isValid());
    QVERIFY(server.listen(QHostAddress::LocalHost));
    AriaManager manager;
    QSignalSpy stopped(&manager, &AriaManager::engineStopped);
    auto task = manager.download({server.url("slow")}, dir.path(), "target");
    QTRY_COMPARE_WITH_TIMEOUT(task->state(), State::Active, 7000);
    QVERIFY(manager.pauseTask(task));
    QTRY_COMPARE_WITH_TIMEOUT(task->state(), State::Paused, 5000);
    manager.sendRpc("aria2.forceShutdown", {}, {});
    QTRY_COMPARE_WITH_TIMEOUT(stopped.count(), 1, 8000);
    QCOMPARE(task->state(), State::Failed);
    QVERIFY(!task->error().isEmpty());
    QVERIFY(!QFileInfo::exists(dir.filePath("target")));
    QVERIFY(noScratch(dir));
    auto next = manager.retryTask(task);
    QVERIFY(next && next != task);
    QTRY_COMPARE_WITH_TIMEOUT(next->state(), State::Complete, 10000);
    QCOMPARE(readFile(dir.filePath("target")), server.slow);
  }
};

QTEST_GUILESS_MAIN(BackendTest)
#include "BackendTest.moc"
