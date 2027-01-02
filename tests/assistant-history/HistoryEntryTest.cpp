#include "../../src/Agent/HistoryAssistantInternal_p.hpp"
#include "../../src/CloudStorage/Sync_p.hpp"
#include "../agent-tasks/TaskScenario.hpp"
#include "../assistant-entry/AssistantUi.hpp"
#include "../assistant-provider/ProviderServer.hpp"
#include "AppContext/AppContext.hpp"
#include "Automation/InstanceAutomation.hpp"
#include "CloudStorage/StorageManager.hpp"
#include "Gui/SettingsPage.hpp"
#include <QCheckBox>
#include <QDirIterator>
#include <QFile>
#include <QLineEdit>
#include <QLockFile>
#include <QScopeGuard>
#include <QSemaphore>
#include <QTabBar>
#include <QToolButton>
#include <QThreadPool>
#include <QtConcurrentRun>
#include <QtTest>
#include <archive.h>
#include <archive_entry.h>
#include <filesystem>
#include <qt6keychain/keychain.h>

using namespace launcher_test;
using namespace zml::agent;
namespace lc = zml::lifecycle;
namespace st = zml::storage;
namespace au = zml::automation;

namespace {
const QString accountId = "827788cb-272a-44a7-b89c-db5c77cfb110";
const QString channelId = "5d9c47cd-2d7c-43d4-bf20-3be2b2e156c6";

QJsonObject result(const ProviderServer &server, const QString &id) {
  if (server.requests.isEmpty())
    return {};
  const auto input = server.requests.constLast()["input"].toArray();
  for (const auto &entry : input) {
    const auto item = entry.toObject();
    if (item["type"] == "function_call_output" && item["call_id"] == id)
      return QJsonDocument::fromJson(item["output"].toString().toUtf8())
          .object();
  }
  return {};
}

bool put(const QDir &dir, const QString &path, const QByteArray &bytes) {
  QFile file(dir.filePath(path));
  return QFileInfo(file).dir().mkpath(".") &&
         file.open(QIODevice::WriteOnly | QIODevice::Truncate) &&
         file.write(bytes) == bytes.size() && file.flush();
}
QByteArray get(const QDir &dir, const QString &path) {
  QFile file(dir.filePath(path));
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}
QJsonObject runReview(const ToolReview &review, std::stop_token stop = {}) {
  QEventLoop loop;
  QJsonObject report;
  review.apply(&loop, stop, [&](QJsonObject value) {
    report = std::move(value);
    loop.quit();
  });
  QTimer::singleShot(10000, &loop, &QEventLoop::quit);
  if (report.isEmpty())
    loop.exec();
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  return report;
}
QJsonObject previewDirection(const QString &direction) {
  return {{"action", "preview"}, {"direction", direction}};
}
QJsonObject usePlan(const QJsonObject &result,
                    const QString &action = "apply") {
  return {{"action", action}, {"planRef", result.value("planRef")}};
}
bool redacted(const QJsonObject &value) {
  const auto data = QJsonDocument(value).toJson();
  return !data.contains(QDir::homePath().toUtf8()) &&
         !data.contains("PRIVATE_") && !data.contains(channelId.toUtf8()) &&
         !data.contains(accountId.toUtf8()) && !data.contains("level.dat") &&
         !data.contains("r.0.0.mca");
}

bool dummyMod(const QDir &dir) {
  if (!dir.mkpath("mods"))
    return false;
  const auto filename = dir.filePath("mods/synthetic.jar");
  // 归档只包含描述文件，不含任何字节码。
  const QByteArray manifest =
      R"({"id":"synthetic","version":"1.0","name":"Synthetic"})";
  auto *out = archive_write_new();
  if (!out)
    return false;
  const auto cleanup = qScopeGuard([&] { archive_write_free(out); });
  if (archive_write_set_format_zip(out) != ARCHIVE_OK ||
      archive_write_open_filename(
          out, QFile::encodeName(filename).constData()) != ARCHIVE_OK)
    return false;
  auto *entry = archive_entry_new();
  if (!entry)
    return false;
  const auto freeEntry = qScopeGuard([&] { archive_entry_free(entry); });
  archive_entry_set_pathname(entry, "fabric.mod.json");
  archive_entry_set_filetype(entry, AE_IFREG);
  archive_entry_set_perm(entry, 0644);
  archive_entry_set_size(entry, manifest.size());
  return archive_write_header(out, entry) == ARCHIVE_OK &&
         archive_write_data(out, manifest.constData(), manifest.size()) ==
             manifest.size() &&
         archive_write_close(out) == ARCHIVE_OK;
}

struct Fixture {
  const QDir home{qEnvironmentVariable("ZML_TEST_HOME")};
  const QDir root{home.filePath("game")};
  const QDir game{root.filePath("instances/Solo")};
  const QDir peer{root.filePath("instances/Other")};
  const QDir remote{home.filePath("PRIVATE_STORAGE_LOCATION")};
  st::StorageAccount account;
  st::SyncBinding binding{
      QUuid(accountId), QUuid(channelId), true, false, true, {}};
  Fixture() {
    account.uuid = QUuid(accountId);
    account.name = "PRIVATE_ACCOUNT";
    account.provider = st::Provider::Local;
    account.rootDirectory = remote.absolutePath();
    account.isDefault = true;
  }
};

class HistoryEntryTest final : public QObject, private Fixture {
  Q_OBJECT
private slots:
  void launcher() {
    const bool english = qEnvironmentVariable("ZML_TEST_LANG") == "en";
    QVERIFY(st::InstanceSync::bind(game, account, binding));
    const auto saved = lc::createWorldSnapshot(game, "Aster", "PRIVATE_LABEL");
    QVERIFY(saved);
    QVERIFY(put(game, "saves/Aster/level.dat", "PRIVATE_ASTER_CHANGED"));
    QVERIFY(put(game, "saves/Pine/level.dat", "PRIVATE_PINE_CHANGED"));
    QWidget *window = nullptr;
    for (auto *item : QApplication::topLevelWidgets())
      if (item->isVisible() && item->findChild<ChatPage *>())
        window = item;
    QVERIFY(window);
    window->resize(1260, 820);
    auto *tabs = window->findChild<QTabBar *>("launcherTabs");
    auto *page = window->findChild<ChatPage *>();
    auto *settings = window->findChild<SettingsPage *>("settingsPage");
    QVERIFY(tabs && page && settings);
    int tab = -1;
    for (int i = 0; i < tabs->count(); ++i)
      if (tabs->tabText(i) == (english ? "Assistant" : "助手"))
        tab = i;
    QVERIFY(tab >= 0);
    const auto open = [&] {
      QTest::mouseClick(tabs->window()->findChildren<QToolButton *>("dockButton").at(tab), Qt::LeftButton);
    };
    open();
    AssistantUi ui{page};
    QTRY_VERIFY(page->isVisible() && ui.ready() && ui.choose->isEnabled());
    QCOMPARE(ui.picker->currentData().toString(), game.absolutePath());
    ui.choose->click();
    QTRY_VERIFY(settings->isVisible() &&
                settings->currentPageKey() == "assistant");
    auto *url = settings->findChild<QLineEdit *>("assistantBaseUrl");
    auto *stream = settings->findChild<QCheckBox *>("assistantStream");
    auto *models = settings->findChild<QComboBox *>("assistantModelCombo");
    auto *save = settings->findChild<QPushButton *>("saveAssistantSettings");
    QVERIFY(url && stream && models && save);
    ProviderServer server;
    server.catalog = {QByteArrayLiteral(
        R"({"data":[{"id":"fallback"},{"id":"history-model"}]})")};
    url->setText(QString("http://127.0.0.1:%1/v1").arg(server.serverPort()));
    stream->setChecked(false);
    QTRY_COMPARE(models->count(), 2);
    models->setCurrentIndex(models->findText("history-model"));
    QVERIFY(save->isEnabled());
    save->click();
    QVERIFY(confirmProfile(settings, true));
    QTRY_COMPARE(ui.choose->text(), "history-model  ▾");
    open();
    QTRY_VERIFY(page->isVisible());
    const auto details = [&] {
      auto *editor =
          ui.card() ? ui.card()->findChild<QPlainTextEdit *>("changePreview")
                    : nullptr;
      return editor ? editor->toPlainText() : QString{};
    };
    server.replies = {{batch({call("instance_history", "list",
                                   {{"action", "world_snapshots"}}),
                              call("sync_status", "local")})},
                      {answer}};
    ui.ask("Check the available world snapshots and local sync scope.");
    QTRY_VERIFY(ui.sessions->isEnabled());
    const auto list = result(server, "list")["items"].toArray();
    QCOMPARE(list.size(), 1);
    const auto ref = list.first().toObject()["ref"].toString();
    QCOMPARE(ref, detail::maintenance::worldRef(*saved));
    QCOMPARE(result(server, "local")["bound"], true);
    QCOMPARE(result(server, "local")["remoteChecked"], false);

    server.replies = {
        {batch({call("instance_history", "scope",
                     {{"action", "restore_preview"}, {"from", ref}})})},
        {answer}};
    ui.ask("Check the impact of restoring Aster.");
    QTRY_VERIFY(ui.sessions->isEnabled());
    QCOMPARE(result(server, "scope")["scope"], "oneWorld");
    QCOMPARE(result(server, "scope")["change"].toInt(), 1);
    QCOMPARE(result(server, "scope")["changed"], false);
    auto *mode = page->findChild<QComboBox *>("approvalMode");
    auto *receipt = page->findChild<QLabel *>("instanceActionResult");
    QVERIFY(mode && mode->isEnabled() && receipt);
    QCOMPARE(mode->count(), 2);
    mode->setCurrentIndex(1);
    QVERIFY(mode->toolTip().contains(english ? "each time" : "逐次确认"));
    const QJsonObject restore{{"action", "restore"}, {"from", ref}};
    server.replies = {{batch({call("manage_instance", "refuse", restore)})},
                      {answer}};
    ui.ask("Review the restore first.");
    QTRY_VERIFY(ui.card());
    QVERIFY(details().contains("Aster") && !details().contains("Pine"));
    QVERIFY(details().contains(english ? "Only restore" : "仅恢复世界"));
    QVERIFY(!ui.card()->findChild<QCheckBox *>("rememberApproval"));
    QVERIFY(ui.respond(false));
    QTRY_VERIFY(ui.sessions->isEnabled());
    QCOMPARE(result(server, "refuse")["status"], "declined");
    QCOMPARE(get(game, "saves/Aster/level.dat"), "PRIVATE_ASTER_CHANGED");
    QCOMPARE(lc::snapshots(game)->size(), 1);

    server.replies = {{batch({call("manage_instance", "restore", restore)})},
                      {batch({call("maintenance_status", "restored")})},
                      {answer}};
    ui.ask("Restore only Aster from this snapshot.");
    QTRY_VERIFY(ui.card());
    QVERIFY(details().contains("level.dat") && !details().contains("PRIVATE_"));
    QVERIFY(ui.respond(true));
    QTRY_VERIFY(ui.sessions->isEnabled());
    QCOMPARE(result(server, "restore")["status"], "applied");
    QCOMPARE(result(server, "restored")["scope"], "oneWorld");
    QVERIFY(
        result(server, "restored")["previousRef"].toString().startsWith("w"));
    QCOMPARE(ui.badge("restore"), english ? "Succeeded" : "成功");
    QVERIFY(receipt->isVisible());
    QVERIFY(receipt->text().contains(english ? "Restored one world"
                                             : "已恢复一个世界"));
    QCOMPARE(get(game, "saves/Aster/level.dat"), "PRIVATE_Solo_A");
    QCOMPARE(get(game, "saves/Pine/level.dat"), "PRIVATE_PINE_CHANGED");
    QCOMPARE(lc::snapshots(game)->size(), 2);

    QCOMPARE(mode->currentIndex(), 1);
    const auto preview = previewDirection("upload");
    server.replies = {{batch({call("manage_sync", "skip", preview)})},
                      {answer}};
    ui.ask("Check this instance's sync target.");
    QTRY_VERIFY(ui.card());
    QVERIFY(details().contains(account.name));
    QVERIFY(!ui.card()->findChild<QCheckBox *>("rememberApproval"));
    QVERIFY(ui.respond(false));
    QTRY_VERIFY(ui.sessions->isEnabled());
    QCOMPARE(result(server, "skip")["status"], "declined");
    QVERIFY(remote.isEmpty());
    server.replies = {{batch({call("manage_sync", "preview", preview)})},
                      {answer}};
    ui.ask("Preview uploading this instance.");
    QTRY_VERIFY(ui.card());
    QVERIFY(details().contains(account.name));
    QVERIFY(ui.respond(true));
    QTRY_VERIFY(ui.sessions->isEnabled());
    QVERIFY(receipt->isVisible());
    QVERIFY(receipt->text().contains(english ? "Sync has not started"
                                             : "尚未同步"));
    auto plan = result(server, "preview");
    QCOMPARE(plan["status"], "applied");
    QCOMPARE(plan["previewOnly"], true);
    QCOMPARE(plan["transferStatus"], "not_started");
    QCOMPARE(plan["canApply"], true);
    QVERIFY(!plan["planRef"].toString().isEmpty());
    QVERIFY(remote.isEmpty());

    server.replies = {{batch({call("manage_sync", "decline", usePlan(plan))})},
                      {answer}};
    ui.ask("Review the transfer.");
    QTRY_VERIFY(ui.card());
    QVERIFY(!ui.card()->findChild<QCheckBox *>("rememberApproval"));
    QVERIFY(ui.respond(false));
    QTRY_VERIFY(ui.sessions->isEnabled());
    QCOMPARE(result(server, "decline")["status"], "declined");
    QVERIFY(remote.isEmpty());
    const auto declinedRef = plan["planRef"].toString();
    server.replies = {{batch({call("manage_sync", "again", preview)})},
                      {answer}};
    ui.ask("Start over with a new preview.");
    QTRY_VERIFY(ui.card());
    QVERIFY(ui.respond(true));
    QTRY_VERIFY(ui.sessions->isEnabled());
    plan = result(server, "again");
    QCOMPARE(plan["canApply"], true);
    QVERIFY(!plan["planRef"].toString().isEmpty() &&
            plan["planRef"] != declinedRef);
    QVERIFY(remote.isEmpty());
    server.replies = {{batch({call("manage_sync", "apply", usePlan(plan))})},
                      {batch({call("maintenance_status", "synced")})},
                      {answer}};
    ui.ask("Upload according to that preview.");
    QTRY_VERIFY(ui.card());
    QVERIFY(details().contains("Aster") && details().contains("Pine"));
    QVERIFY(!ui.card()->findChild<QCheckBox *>("rememberApproval"));
    {
      // 暂留唯一工作线程，保证审批后可以观察到同步任务的真实运行状态。
      auto *pool = QThreadPool::globalInstance();
      const auto count = pool->maxThreadCount();
      pool->setMaxThreadCount(1);
      auto held = std::make_shared<QSemaphore>();
      auto started = std::make_shared<QSemaphore>();
      auto paused = QtConcurrent::run([held, started] {
        started->release();
        held->tryAcquire(1, 10000);
      });
      const auto resume = qScopeGuard([&] {
        held->release();
        paused.waitForFinished();
        pool->setMaxThreadCount(count);
      });
      QVERIFY(started->tryAcquire(1, 3000));
      QVERIFY(ui.respond(true));
      const auto phaseVisible = [&] {
        for (auto *label : page->findChildren<QLabel *>())
          if (label->isVisible() &&
              label->text().contains(english ? "Verifying the sync plan"
                                             : "正在复核同步计划"))
            return true;
        return false;
      };
      QTRY_VERIFY(phaseVisible());
      QVERIFY(!ui.sessions->isEnabled() && remote.isEmpty());
    }
    QTRY_VERIFY(ui.sessions->isEnabled());
    const auto synced = result(server, "synced");
    QCOMPARE(result(server, "apply")["transferStatus"], "completed");
    QCOMPARE(synced["kind"], "sync");
    QCOMPARE(synced["status"], "applied");
    QCOMPARE(synced["direction"], "upload");
    QVERIFY(synced["uploadBytes"].toInteger() > 0);
    QCOMPARE(ui.badge("apply"), english ? "Succeeded" : "成功");
    QVERIFY(receipt->isVisible());
    QVERIFY(receipt->text().contains(english ? "Sync complete" : "同步完成"));
    QCOMPARE(ui.picker->currentData().toString(), game.absolutePath());
    for (const auto &request : std::as_const(server.requests))
      QVERIFY(redacted(request));
    QCOMPARE(QKeychain::fixture.reads, 0);
    QCOMPARE(QKeychain::fixture.writes, 0);
    QVERIFY(window->close());
  }

private:
  std::unique_ptr<AppContext> context;
  std::unique_ptr<au::InstanceAutomation> automation;
  InstanceServices services;
  bool allowed = true;
  int refreshes = 0;

  ToolSpec tool(const QDir &selected, const QString &name) const {
    for (const auto &target : instanceTargets(*context, {}, services))
      if (target.directory == selected.absolutePath())
        for (const auto &item : instanceTools(target))
          if (item.name == name)
            return item;
    return {};
  }
  ToolSpec actions() const { return tool(game, "manage_instance"); }
  QJsonObject history(const QJsonObject &args) const {
    return tool(game, "instance_history").invoke(args);
  }
  QJsonObject status() const {
    return tool(game, "maintenance_status").invoke({});
  }
  static QJsonObject restore(const QString &ref) {
    return {{"action", "restore"}, {"from", ref}};
  }
  static QJsonObject check(const QString &ref) {
    return {{"action", "restore_preview"}, {"from", ref}};
  }
  static QJsonObject perform(const ToolSpec &item, const QJsonObject &args) {
    const auto review = item.preview(args);
    return review ? runReview(*review) : review.error();
  }
  static QString first(const QJsonObject &list) {
    return list["items"].toArray().at(0).toObject()["ref"].toString();
  }
  QJsonObject sync(const QDir &which, const QJsonObject &args) const {
    return perform(tool(which, "manage_sync"), args);
  }
  QJsonObject plan(const QDir &which, const QString &direction) const {
    return sync(which, previewDirection(direction));
  }
  bool connectBoth() {
    return st::InstanceSync::bind(game, account, binding) &&
           st::InstanceSync::bind(peer, account, binding);
  }
  bool push() const {
    const auto candidate = plan(game, "upload");
    return candidate["canApply"].toBool() &&
           sync(game, usePlan(candidate))["transferStatus"] == "completed";
  }
  static bool kept(const QDir &instance, const QString &item,
                   const QByteArray &expected) {
    QDirIterator it(instance.filePath("zml/cloud-sync"), QDir::Files,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
      const auto path = it.next();
      if (path.endsWith("/" + item) && get(instance, path) == expected)
        return true;
    }
    return false;
  }

private slots:
  void init() {
    if (qEnvironmentVariable("ZML_HISTORY_SCENARIO") == "launcher")
      return;
    context = std::make_unique<AppContext>(
        QDir(home.filePath("config/ZML Launcher")));
    QCOMPARE(context->minecraftDirs.size(), 1);
    QCOMPARE(context->minecraftDirs.first().instances.size(), 2);
    auto &manager = context->storageAccounts();
    QTRY_COMPARE(manager.state(), st::StorageManager::State::Ready);
    QCOMPARE(manager.accounts().size(), 1);
    QCOMPARE(manager.accounts().first().uuid, account.uuid);
    automation = std::make_unique<au::InstanceAutomation>(
        context->launcherProfileDir, manager);
    services.maintenance = detail::maintenance::workspace(
        *context, *automation, [this] { return allowed; });
    services.instancesChanged = [this](const QString &where,
                                       const QString &restoredName) {
      QCOMPARE(where, root.absolutePath());
      QVERIFY(restoredName.isEmpty() || restoredName == "Solo" ||
              restoredName == "Other");
      ++refreshes;
      context->initializeInstances(context->minecraftDirs.first());
    };
    QCOMPARE(actions().name, "manage_instance");
  }
  void cleanup() {
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QCOMPARE(QKeychain::fixture.reads, 0);
    QCOMPARE(QKeychain::fixture.writes, 0);
  }
  void contract() {
    const auto listing = tool(game, "instance_history");
    QVERIFY(listing.run && !listing.prepare);
    QCOMPARE(listing.schema()["additionalProperties"], false);
    QCOMPARE(history({})["total"].toInt(-1), 0);
    QVERIFY(history({{"action", "snapshot_preview"}, {"offset", 0}})
                .contains("error"));
    QVERIFY(
        history({{"action", "versions"}, {"from", "fake"}}).contains("error"));
    QVERIFY(history({{"action", "compare"}, {"from", "fake"}, {"newName", "x"}})
                .contains("error"));
    QVERIFY(
        history({{"action", "restore_preview"}, {"from", peer.absolutePath()}})
            .contains("error"));
    QVERIFY(!actions().preview(
        {{"action", "restore"}, {"from", "fake"}, {"force", true}}));
    QVERIFY(!actions().preview(
        {{"action", "restore"}, {"from", "fake"}, {"files", "saves"}}));
    QVERIFY(actions().invoke({{"action", "snapshot"}}).contains("error"));
    QCOMPARE(status()["status"], "no_recent_operation");
    QVERIFY(tool(game, "manage_sync").name.isEmpty());
    QVERIFY(st::InstanceSync::bind(game, account, binding));
    const auto service = tool(game, "manage_sync");
    QVERIFY(service.prepare && !service.run && !service.query);
    const auto schema = service.schema();
    QCOMPARE(schema["additionalProperties"], false);
    QCOMPARE(schema["properties"].toObject().keys(),
             QStringList({"action", "direction", "planRef", "revisionRef"}));
    QVERIFY(!service.preview({{"action", "apply"}, {"planRef", "fake"}}));
    QVERIFY(!service.preview({{"action", "preview"}}));
    QVERIFY(!service.preview({{"action", "preview"},
                              {"direction", "upload"},
                              {"path", peer.absolutePath()}}));
    QVERIFY(!service.preview({{"action", "preview"},
                              {"direction", "both"},
                              {"revisionRef", "unknown"}}));
    QVERIFY(!service.preview({{"action", "bind"}, {"account", accountId}}));
    QVERIFY(!service.preview(
        {{"action", "apply"}, {"planRef", "fake"}, {"trustMods", true}}));
    QVERIFY(!changeApproval("manage_sync", previewDirection("upload")));
    QVERIFY(!changeApproval("manage_instance",
                            restore("w00000000000000000000000")));
    QVERIFY(tool(peer, "manage_sync").name.isEmpty());
    QVERIFY(remote.isEmpty());
    QCOMPARE(status()["status"], "no_recent_operation");
  }

  void versionChanges() {
    const auto a = lc::createConfigurationVersion(game, "PRIVATE_BASE");
    QVERIFY(a);
    const auto old = detail::historyRef(false, *a);
    QVERIFY(put(
        game, "zml/config.json",
        R"({"minecraftVersion":"1.21.1","quiltVersion":"0.26","selectedJvm":"PRIVATE_JVM","useGraalVM":true})"));
    QVERIFY(put(game, "zml/jvmArgs.json", R"([{"arguments":["-Xmx2G"]}])"));
    QVERIFY(put(game, "config/example.json", R"({"setting":"PRIVATE_NEW"})"));
    QVERIFY(put(game, "saves/Aster/level.dat", "PRIVATE_WORLD"));
    QVERIFY(dummyMod(game));
    for (int i = 0; i < 17; ++i)
      QVERIFY(
          put(game, QString("config/PRIVATE_%1.txt").arg(i), "PRIVATE_VALUE"));
    const auto b = lc::createConfigurationVersion(game, "PRIVATE_NEXT",
                                                  lc::SnapshotSource::Update);
    QVERIFY(b);
    const auto latest = detail::historyRef(false, *b);
    const auto revisions = history({{"action", "versions"}});
    QVERIFY(redacted(revisions));
    QCOMPARE(first(revisions), latest);
    QCOMPARE(revisions["items"].toArray().first().toObject()["source"],
             "update");
    QJsonObject args{{"action", "compare"}, {"from", old}, {"to", latest}};
    auto summary = history(args);
    QVERIFY(redacted(summary));
    const auto impact = summary["impact"].toObject();
    QCOMPARE(impact["minecraftChanged"], true);
    QCOMPARE(impact["loaderChanged"], true);
    const auto groups = impact["byGroup"].toObject();
    QVERIFY(!groups.contains("worlds"));
    QCOMPARE(groups["settings"].toObject()["added"].toInt(), 17);
    QCOMPARE(groups["settings"].toObject()["modified"].toInt(), 1);
    QCOMPARE(groups["mods"].toObject()["added"].toInt(), 1);
    QVERIFY(groups.contains("runtime"));
    QVERIFY(impact["notes"].toArray().size() >= 3);
    QCOMPARE(summary["nextOffset"].toInt(), 12);
    int total = 0;
    bool versions = false, lines = false;
    do {
      QVERIFY(redacted(summary));
      QCOMPARE(summary["impact"].toObject(), impact);
      for (const auto &value : summary["changes"].toArray()) {
        const auto change = value.toObject();
        ++total;
        if (change["field"] == "minecraftVersion")
          versions =
              change["before"] == "1.20.4" && change["after"] == "1.21.1";
        if (change["area"] == "file")
          lines |= change["addedLines"].toInt() > 0 &&
                   change["removedLines"].toInt() > 0;
      }
      if (!summary.contains("nextOffset"))
        break;
      QCOMPARE(summary["nextOffset"].toInt(), total);
      args["offset"] = total;
      summary = history(args);
    } while (total < 100);
    QCOMPARE(total, impact["total"].toInt());
    QVERIFY(versions && lines);
    const auto same = history({{"action", "compare"}, {"from", latest}});
    QCOMPARE(same["to"], "disk");
    QCOMPARE(same["impact"].toObject()["total"].toInt(-1), 0);
    QVERIFY(history({{"action", "compare"}, {"from", latest}, {"to", "s123"}})
                .contains("error"));
  }

  void backupScope() {
    QVERIFY(st::InstanceSync::bind(game, account, binding));
    const auto small = history({{"action", "configuration_preview"}});
    const auto full = history({{"action", "snapshot_preview"}});
    QVERIFY(redacted(small) && redacted(full));
    QCOMPARE(small["includesWorlds"], false);
    QCOMPARE(small["includesScreenshots"], false);
    QCOMPARE(full["includesSyncBinding"], false);
    QCOMPARE(full["filesByGroup"].toObject()["worlds"].toInt(), 2);
    QCOMPARE(full["filesByGroup"].toObject()["screenshots"].toInt(), 1);
    QVERIFY(full["bytes"].toInteger() > small["bytes"].toInteger());
    QCOMPARE(lc::snapshots(game)->size(), 0);
    QCOMPARE(lc::configurationVersions(game)->size(), 0);
    const auto card = actions().preview({{"action", "snapshot"}});
    QVERIFY(card);
    const auto file = game.filePath("saves/Aster/level.dat");
    const auto oldTime = QFileInfo(file).lastModified();
    QVERIFY(put(game, "saves/Aster/level.dat", "PRIVATE_Solo_X"));
    QFile current(file);
    QVERIFY(current.open(QIODevice::ReadWrite));
    QVERIFY(current.setFileTime(oldTime, QFileDevice::FileModificationTime));
    current.close();
    QCOMPARE(runReview(*card)["status"], "failed");
    QCOMPARE(lc::snapshots(game)->size(), 0);
    const auto approved = actions().preview({{"action", "configuration"}});
    QVERIFY(approved);
    const auto saved = runReview(*approved);
    QVERIFY(redacted(saved));
    QCOMPARE(saved["status"], "applied");
    QCOMPARE(saved["files"], small["files"]);
    QCOMPARE(saved["bytes"], small["bytes"]);
    QCOMPARE(saved["ref"], first(history({})));
    QCOMPARE(status()["operationRef"], saved["operationRef"]);
    QCOMPARE(runReview(*approved)["status"], "failed");
    QCOMPARE(lc::configurationVersions(game)->size(), 1);
    const auto all = perform(actions(), {{"action", "snapshot"}});
    QCOMPARE(all["ref"], first(history({{"action", "snapshots"}})));
    QCOMPARE(all["filesByGroup"], full["filesByGroup"]);
    QCOMPARE(all["uploaded"], false);
    QVERIFY(remote.isEmpty());
  }

  void configurationRestore() {
    QVERIFY(st::InstanceSync::bind(game, account, binding));
    const auto cloud = get(game, "zml/cloud-sync.json");
    const auto saved = perform(actions(), {{"action", "configuration"}});
    const auto ref = saved["ref"].toString();
    QVERIFY(ref.startsWith("v"));
    QVERIFY(put(
        game, "zml/config.json",
        R"({"minecraftVersion":"1.21.1","forgeVersion":"52","selectedJvm":"PRIVATE_JVM","selectedOnlineAccount":"PRIVATE_SAVED"})"));
    QVERIFY(put(game, "config/example.json", "PRIVATE_CHANGED"));
    QVERIFY(put(game, "saves/Pine/level.dat", "PRIVATE_LATER"));
    QVERIFY(put(game, "screenshots/example.png", "PRIVATE_MORE"));
    const auto preview = history(check(ref));
    QVERIFY(redacted(preview));
    QCOMPARE(preview["scope"], "configuration");
    QCOMPARE(preview["targetVersions"].toObject()["minecraftVersion"],
             "1.20.4");
    QCOMPARE(preview["otherWorldsPreserved"], true);
    QCOMPARE(preview["savesCurrentFirst"], true);
    QCOMPARE(preview["selectIndividualFiles"], false);
    QCOMPARE(preview["syncBindingPreserved"], true);
    QCOMPARE(lc::configurationVersions(game)->size(), 1);
    const auto done = perform(actions(), restore(ref));
    QVERIFY(redacted(done));
    QCOMPARE(done["status"], "applied");
    QCOMPARE(done["replaced"], preview["change"]);
    QCOMPARE(done["byGroup"], preview["byGroup"]);
    QCOMPARE(refreshes, 1);
    const auto config =
        QJsonDocument::fromJson(get(game, "zml/config.json")).object();
    QCOMPARE(config["minecraftVersion"], "1.20.4");
    QCOMPARE(config["selectedOnlineAccount"], "PRIVATE_SAVED");
    QCOMPARE(get(game, "saves/Pine/level.dat"), "PRIVATE_LATER");
    QCOMPARE(get(game, "screenshots/example.png"), "PRIVATE_MORE");
    QCOMPARE(get(game, "zml/cloud-sync.json"), cloud);
    QCOMPARE(get(game, "config/example.json"),
             R"({"setting": "PRIVATE_SETTING"})");
    QCOMPARE(lc::configurationVersions(game)->size(), 2);
    const auto undo = done["previousRef"].toString();
    QVERIFY(undo.startsWith("v"));
    QCOMPARE(first(history({})), undo);
    QCOMPARE(history(check(ref))["wouldChange"], false);
    const auto unchanged = actions().preview(restore(ref));
    QVERIFY(!unchanged);
    QCOMPARE(unchanged.error()["status"], "unchanged");
    QCOMPARE(perform(actions(), restore(undo))["status"], "applied");
    QCOMPARE(get(game, "config/example.json"), "PRIVATE_CHANGED");
    QCOMPARE(get(game, "saves/Pine/level.dat"), "PRIVATE_LATER");
    QCOMPARE(refreshes, 2);
  }
  void fullRestore() {
    QVERIFY(st::InstanceSync::bind(game, account, binding));
    const auto cloud = get(game, "zml/cloud-sync.json");
    const auto ref =
        perform(actions(), {{"action", "snapshot"}})["ref"].toString();
    QVERIFY(ref.startsWith('s'));
    QVERIFY(put(game, "saves/Aster/level.dat", "PRIVATE_NEW"));
    QVERIFY(put(game, "screenshots/late.png", "PRIVATE_LATE"));
    QVERIFY(QFile::remove(game.filePath("screenshots/example.png")));
    auto rename = check(ref);
    rename["newName"] = "Copy";
    QVERIFY(history(rename).contains("error"));
    const auto preview = history(check(ref));
    QVERIFY(redacted(preview));
    QCOMPARE(preview["scope"], "instance");
    QCOMPARE(preview["otherWorldsPreserved"], false);
    QCOMPARE(preview["byGroup"]
                 .toObject()["screenshots"]
                 .toObject()["added"]
                 .toInt(),
             1);
    QCOMPARE(preview["byGroup"]
                 .toObject()["screenshots"]
                 .toObject()["removed"]
                 .toInt(),
             1);
    const auto review = actions().preview(restore(ref));
    QVERIFY(review && review->details.contains("screenshots/late.png"));
    QVERIFY(put(game, "saves/Pine/level.dat", "PRIVATE_NEWER"));
    QCOMPARE(runReview(*review)["status"], "failed");
    QCOMPARE(get(game, "saves/Aster/level.dat"), "PRIVATE_NEW");
    QCOMPARE(get(game, "screenshots/late.png"), "PRIVATE_LATE");
    QCOMPARE(refreshes, 0);
    const auto report = perform(actions(), restore(ref));
    QCOMPARE(report["status"], "applied");
    QCOMPARE(report["created"], false);
    QCOMPARE(report["removed"].toInt(), 1);
    QVERIFY(report["previousRef"].toString().startsWith('s'));
    QCOMPARE(get(game, "saves/Aster/level.dat"), "PRIVATE_Solo_A");
    QCOMPARE(get(game, "saves/Pine/level.dat"), "PRIVATE_Solo_B");
    QCOMPARE(get(game, "screenshots/example.png"), "PRIVATE_SCREEN");
    QVERIFY(!game.exists("screenshots/late.png"));
    QCOMPARE(get(game, "zml/cloud-sync.json"), cloud);
    QCOMPARE(get(peer, "saves/Aster/level.dat"), "PRIVATE_Other_A");
    QCOMPARE(refreshes, 1);
    QCOMPARE(
        perform(actions(), restore(report["previousRef"].toString()))["status"],
        "applied");
    QCOMPARE(get(game, "saves/Pine/level.dat"), "PRIVATE_NEWER");
    QCOMPARE(get(game, "screenshots/late.png"), "PRIVATE_LATE");
  }
  void worldRestore() {
    const auto a = lc::createWorldSnapshot(game, "Aster", "PRIVATE_FIRST");
    QVERIFY(a);
    const auto firstRef = detail::maintenance::worldRef(*a);
    QVERIFY(put(game, "saves/Aster/level.dat", "PRIVATE_LATER"));
    const auto b = lc::createWorldSnapshot(game, "Aster", "PRIVATE_SECOND");
    const auto other = lc::createWorldSnapshot(game, "Pine", "PRIVATE_PINE");
    QVERIFY(b && other);
    const auto diff = history({{"action", "compare"},
                               {"from", firstRef},
                               {"to", detail::maintenance::worldRef(*b)}});
    QVERIFY(redacted(diff));
    QCOMPARE(diff["scope"], "oneWorld");
    QCOMPARE(diff["impact"]
                 .toObject()["byGroup"]
                 .toObject()["worlds"]
                 .toObject()["modified"]
                 .toInt(),
             1);
    QVERIFY(history({{"action", "compare"},
                     {"from", firstRef},
                     {"to", detail::maintenance::worldRef(*other)}})
                .contains("error"));
    QCOMPARE(history({{"action", "snapshots"}})["total"].toInt(-1), 0);
    QCOMPARE(history({{"action", "world_snapshots"}})["total"].toInt(), 3);
    auto args = restore(firstRef);
    for (const auto *name : {"Pine", "Aster", "../new", "x/y", "NUL", "a\\b",
                             ".hidden", "bad\nname"}) {
      args["newName"] = name;
      QVERIFY2(!actions().preview(args), name);
    }
    args["newName"] = "Aster Copy";
    args["action"] = "restore_preview";
    const auto info = history(args);
    QCOMPARE(info["createsTarget"], true);
    QCOMPARE(info["savesCurrentFirst"], false);
    args["action"] = "restore";
    const auto create = perform(actions(), args);
    QCOMPARE(create["status"], "applied");
    QCOMPARE(create["created"], true);
    QVERIFY(!create.contains("previousRef"));
    QCOMPARE(get(game, "saves/Aster Copy/level.dat"), "PRIVATE_Solo_A");
    QCOMPARE(get(game, "saves/Aster/level.dat"), "PRIVATE_LATER");
    QVERIFY(!actions().preview(args));
    const auto approved = actions().preview(restore(firstRef));
    QVERIFY(approved);
    QVERIFY(put(game, "saves/Pine/level.dat", "PRIVATE_PINE_CHANGED"));
    const auto done = runReview(*approved);
    QCOMPARE(done["status"], "applied");
    const auto previous = done["previousRef"].toString();
    QVERIFY(previous.startsWith('w'));
    QCOMPARE(get(game, "saves/Aster/level.dat"), "PRIVATE_Solo_A");
    QCOMPARE(perform(actions(), restore(previous))["status"], "applied");
    QCOMPARE(get(game, "saves/Aster/level.dat"), "PRIVATE_LATER");
    QCOMPARE(get(game, "saves/Pine/level.dat"), "PRIVATE_PINE_CHANGED");
    QCOMPARE(get(game, "saves/Aster Copy/level.dat"), "PRIVATE_Solo_A");
  }
  void archivedWorld() {
    const auto archived = lc::archiveWorld(game, "Aster");
    QVERIFY(archived && !game.exists("saves/Aster"));
    const auto ref = detail::maintenance::worldRef(*archived);
    QCOMPARE(first(history({{"action", "world_snapshots"}})), ref);
    const auto preview = history(check(ref));
    QCOMPARE(preview["createsTarget"], true);
    QCOMPARE(preview["add"].toInt(), 1);
    const auto card = actions().preview(restore(ref));
    QVERIFY(card);
    QVERIFY(put(game, "zml/disabled-resources/saves/Aster/level.dat",
                "PRIVATE_DISABLED"));
    QCOMPARE(runReview(*card)["status"], "failed");
    QVERIFY(!actions().preview(restore(ref)));
    QVERIFY(!game.exists("saves/Aster"));
    QVERIFY(QDir(game).rename("zml/disabled-resources/saves/Aster",
                              "zml/disabled-resources/saves/Renamed"));
    const auto created = perform(actions(), restore(ref));
    QCOMPARE(created["created"], true);
    QVERIFY(!created.contains("previousRef"));
    QCOMPARE(get(game, "saves/Aster/level.dat"), "PRIVATE_Solo_A");
    QCOMPARE(get(game, "zml/disabled-resources/saves/Renamed/level.dat"),
             "PRIVATE_DISABLED");
  }
  void unsafeHistory() {
    const auto file = lc::createWorldSnapshot(game, "Aster", "test");
    QVERIFY(file);
    const auto ref = detail::maintenance::worldRef(*file);
    QVERIFY(put(game, "saves/Aster/level.dat", "PRIVATE_CHANGED"));
    const auto old = actions();
    QVERIFY(!old.preview(restore(*file)));
    QVERIFY(!tool(peer, "manage_instance").preview(restore(ref)));
    QVERIFY(
        tool(peer, "instance_history").invoke(check(ref)).contains("error"));
    const auto card = old.preview(restore(ref));
    QVERIFY(card);
    const QDir source(*file);
    const auto manifest = source.filePath("zml-instance.json");
    std::error_code ec;
    std::filesystem::create_hard_link(
        QFileInfo(manifest).filesystemFilePath(),
        QFileInfo(home, "synthetic-link").filesystemFilePath(), ec);
    QVERIFY(!ec);
    QVERIFY(!old.preview(restore(ref)));
    QVERIFY(QFile::remove(home.filePath("synthetic-link")));
    QVERIFY(QDir(source).rename("zml-instance.json", "original.json"));
    QVERIFY(QFile::copy(source.filePath("original.json"), manifest));
    QCOMPARE(runReview(*card)["status"], "failed");
    QVERIFY(!game.exists("saves/Aster Copy"));
    const auto nextCard = old.preview(restore(ref));
    QVERIFY(nextCard);
    QVERIFY(put(source, "game/level.dat", "PRIVATE_TAMPERED"));
    const auto failed = runReview(*nextCard);
    QVERIFY(redacted(failed));
    QCOMPARE(failed["status"], "failed");
    QCOMPARE(get(game, "saves/Aster/level.dat"), "PRIVATE_CHANGED");
    QVERIFY(!old.preview(restore(ref)));
    QVERIFY(QDir(source).rename("zml-instance.json", "moved.json"));
    QVERIFY(QFile::link(source.filePath("moved.json"), manifest));
    QVERIFY(!old.preview(restore(ref)));
    const auto before = old.preview({{"action", "configuration"}});
    QVERIFY(before);
    QVERIFY(QDir(root).rename("instances/Solo", "instances/Held"));
    QVERIFY(put(game, "zml/config.json", R"({"minecraftVersion":"1.20.4"})"));
    QCOMPARE(runReview(*before)["status"], "failed");
    QVERIFY(!old.preview({{"action", "configuration"}}));
    QCOMPARE(get(root, "instances/Held/saves/Aster/level.dat"),
             "PRIVATE_CHANGED");
    QCOMPARE(get(peer, "saves/Aster/level.dat"), "PRIVATE_Other_A");
  }
  void rollback() {
    QVERIFY(put(game, "config/sub/z.txt", "PRIVATE_A"));
    const auto saved = perform(actions(), {{"action", "configuration"}});
    const auto ref = saved["ref"].toString();
    QVERIFY(ref.startsWith('v'));
    QVERIFY(put(game, "config/example.json", "PRIVATE_FIRST"));
    QVERIFY(put(game, "config/sub/z.txt", "PRIVATE_SECOND"));
    const auto card = actions().preview(restore(ref));
    QVERIFY(card);
    const auto path = game.filePath("config/sub");
    const auto permissions = QFile::permissions(path);
    const auto reset =
        qScopeGuard([&] { QFile::setPermissions(path, permissions); });
    QVERIFY(QFile::setPermissions(path, QFile::ReadOwner | QFile::ExeOwner));
    if (QFileInfo(path).isWritable())
      QSKIP("Directory is still writable for this user");
    const auto result = runReview(*card);
    QCOMPARE(result["status"], "failed");
    QVERIFY(redacted(result));
    QCOMPARE(get(game, "config/example.json"), "PRIVATE_FIRST");
    QCOMPARE(get(game, "config/sub/z.txt"), "PRIVATE_SECOND");
    QCOMPARE(lc::configurationVersions(game)->size(), 2);
    QCOMPARE(status()["status"], "failed");
    QCOMPARE(refreshes, 0);
    const auto historyList = history({});
    QCOMPARE(historyList["items"].toArray().first().toObject()["source"],
             "beforeRestore");
  }

  void syncRoundTrip() {
    QVERIFY(put(peer, "zml/config.json",
                R"({"minecraftVersion":"1.21.1","forgeVersion":"52"})"));
    context->initializeInstances(context->minecraftDirs.first());
    QVERIFY(connectBoth());
    const auto upload = plan(game, "upload");
    QVERIFY(redacted(upload));
    QCOMPARE(upload["previewOnly"], true);
    QCOMPARE(upload["transferStatus"], "not_started");
    QCOMPARE(upload["uploadGroups"].toInt(), 3);
    QVERIFY(upload["canApply"].toBool());
    QVERIFY(!status().contains("planRef") && !status().contains("items"));
    QVERIFY(!tool(peer, "manage_sync").preview(usePlan(upload)));
    QVERIFY(remote.isEmpty());
    const auto review = tool(game, "manage_sync").preview(usePlan(upload));
    QVERIFY(review && review->details.contains("Aster"));
    QVERIFY(!tool(game, "manage_sync").preview(usePlan(upload)));
    const auto sent = runReview(*review);
    QVERIFY(redacted(sent));
    QCOMPARE(sent["status"], "applied");
    QCOMPARE(sent["transferStatus"], "completed");
    QCOMPARE(sent["uploadBytes"], upload["estimate"].toObject()["uploadBytes"]);
    QVERIFY(sent["uploadBytes"].toInteger() > 0);
    QCOMPARE(refreshes, 1);
    QCOMPARE(runReview(*review)["status"], "failed");
    QVERIFY(!tool(game, "manage_sync").preview(usePlan(upload)));
    const auto download = plan(peer, "download");
    QVERIFY(redacted(download));
    QCOMPARE(download["downloadGroups"].toInt(), 3);
    QCOMPARE(download["revisionCount"].toInt(), 1);
    QCOMPARE(get(peer, "saves/Aster/level.dat"), "PRIVATE_Other_A");
    const auto receive = sync(peer, usePlan(download));
    QVERIFY(redacted(receive));
    QCOMPARE(receive["transferStatus"], "completed");
    QCOMPARE(receive["preservedCopy"], true);
    QCOMPARE(receive["receivedManifest"], true);
    QCOMPARE(receive["runtimeVersionChanged"], false);
    QCOMPARE(receive["downloadBytes"], sent["uploadBytes"]);
    QCOMPARE(get(peer, "saves/Aster/level.dat"), "PRIVATE_Solo_A");
    QVERIFY(kept(peer, "local/saves/Aster/level.dat", "PRIVATE_Other_A"));
    QVERIFY(get(peer, "zml/config.json").contains("1.21.1"));
    QCOMPARE(status()["operationRef"], sent["operationRef"]);
    QCOMPARE(refreshes, 2);
    const auto same = plan(peer, "both");
    QCOMPARE(same["groups"].toInt(-1), 0);
    QCOMPARE(same["transferStatus"], "not_started");
    QCOMPARE(same["canApply"], false);
    QVERIFY(!same.contains("planRef"));
  }

  void syncStale() {
    QVERIFY(connectBoth());
    const auto service = tool(game, "manage_sync");
    const auto old = plan(game, "upload");
    const auto newer = plan(game, "upload");
    QVERIFY(!old["planRef"].toString().isEmpty());
    QVERIFY(old["planRef"] != newer["planRef"]);
    QVERIFY(!service.preview(usePlan(old)));
    auto args = usePlan(newer);
    args["direction"] = "download";
    QVERIFY(!service.preview(args));
    args = usePlan(newer);
    args["trustMods"] = true;
    QVERIFY(!service.preview(args));
    const auto apply = service.preview(usePlan(newer));
    QVERIFY(apply);
    QVERIFY(put(game, "saves/Aster/level.dat", "PRIVATE_EDITED"));
    const auto drifted = runReview(*apply);
    QCOMPARE(drifted["status"], "failed");
    QCOMPARE(drifted["requiresVerification"], true);
    QVERIFY(redacted(drifted));
    QVERIFY(!service.preview(usePlan(newer)));
    QVERIFY(remote.isEmpty());
    const auto previous = plan(game, "upload");
    const auto obsolete = service.preview(usePlan(previous));
    QVERIFY(obsolete);
    QCOMPARE(perform(actions(), {{"action", "configuration"}})["status"],
             "applied");
    QCOMPARE(runReview(*obsolete)["status"], "failed");
    QCOMPARE(status()["action"], "configuration");
    QVERIFY(remote.isEmpty());
    const auto checked = plan(game, "upload");
    const auto pending = service.preview(usePlan(checked));
    QVERIFY(pending);
    QVERIFY(put(game, "zml/config.json", R"({"minecraftVersion":"1.20.5"})"));
    QCOMPARE(runReview(*pending)["status"], "failed");
    QVERIFY(remote.isEmpty());
    QVERIFY(put(game, "zml/config.json",
                R"({"minecraftVersion":"1.20.4","fabricVersion":"0.16.0"})"));
    const auto checkTarget = service.preview(previewDirection("upload"));
    QVERIFY(checkTarget);
    auto changed = binding;
    changed.channel = QUuid::createUuid();
    QVERIFY(st::InstanceSync::bind(game, account, changed));
    QCOMPARE(runReview(*checkTarget)["status"], "failed");
    QVERIFY(remote.isEmpty());
    QVERIFY(st::InstanceSync::unbind(game));
    QVERIFY(tool(game, "manage_sync").name.isEmpty());
    QCOMPARE(get(game, "saves/Aster/level.dat"), "PRIVATE_EDITED");
  }

  void syncConflict() {
    QVERIFY(connectBoth());
    QVERIFY(push());
    QCOMPARE(sync(peer, usePlan(plan(peer, "download")))["transferStatus"],
             "completed");
    QVERIFY(put(game, "saves/Aster/level.dat", "PRIVATE_SOURCE"));
    QVERIFY(put(peer, "saves/Aster/level.dat", "PRIVATE_PEER"));
    QVERIFY(push());
    const auto preview = plan(peer, "both");
    QCOMPARE(preview["conflicts"].toInt(), 1);
    QCOMPARE(preview["preserveBothGroups"].toInt(), 1);
    QCOMPARE(preview["revisionCount"].toInt(), 2);
    QVERIFY(redacted(preview));
    const auto apply = sync(peer, usePlan(preview));
    QCOMPARE(apply["transferStatus"], "completed");
    QCOMPARE(apply["preservedCopy"], true);
    QCOMPARE(get(peer, "saves/Aster/level.dat"), "PRIVATE_PEER");
    QVERIFY(kept(peer, "cloud/saves/Aster/level.dat", "PRIVATE_SOURCE"));
    const auto latest = plan(peer, "download");
    const auto revisions = latest["revisions"].toArray();
    QCOMPARE(revisions.size(), 2);
    const auto earlier = revisions.last().toObject();
    QVERIFY(!earlier["head"].toBool());
    auto args = previewDirection("download");
    args["revisionRef"] = earlier["revisionRef"];
    QVERIFY(!tool(game, "manage_sync").preview(args));
    const auto older = sync(peer, args);
    QVERIFY(redacted(older));
    QCOMPARE(older["revisionCount"].toInt(), 2);
    QCOMPARE(older["downloadGroups"].toInt(-1), 0);
    QVERIFY(older["preserveBothGroups"].toInt() > 0);
    QCOMPARE(sync(peer, usePlan(older))["transferStatus"], "completed");
    QCOMPARE(get(peer, "saves/Aster/level.dat"), "PRIVATE_PEER");
    QVERIFY(kept(peer, "cloud/saves/Aster/level.dat", "PRIVATE_Solo_A"));
  }

  void syncCancel() {
    QVERIFY(connectBoth());
    const auto service = tool(game, "manage_sync");
    const auto card = service.preview(previewDirection("upload"));
    QVERIFY(card);
    auto &manager = context->storageAccounts();
    std::stop_source stop;
    QJsonObject observed;
    bool replied = false;
    QObject observer;
    const auto observing =
        connect(&manager, &st::StorageManager::stateChanged, &observer, [&] {
          if (manager.state() == st::StorageManager::State::Checking) {
            observed = status();
            stop.request_stop();
          }
        });
    card->apply(&observer, stop.get_token(), [&](auto) { replied = true; });
    QTRY_COMPARE(status()["status"].toString(), "canceled");
    QVERIFY(!replied);
    QCOMPARE(observed["status"], "running");
    QCOMPARE(observed["phase"], "checking");
    QCOMPARE(observed["operationRef"], status()["operationRef"]);
    QVERIFY(observed.contains("bytes"));
    disconnect(observing);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QCOMPARE(manager.state(), st::StorageManager::State::Ready);
    QVERIFY(remote.isEmpty());
    const auto upload = plan(game, "upload");
    const auto pending = service.preview(usePlan(upload));
    QVERIFY(pending);
    pending->apply(&observer, stop.get_token(), [&](auto) { replied = true; });
    QCOMPARE(status()["status"], "canceled");
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QVERIFY(!replied && remote.isEmpty());
    QVERIFY(!service.preview(usePlan(upload)));
    const auto backup = actions().preview({{"action", "configuration"}});
    QVERIFY(backup);
    QCOMPARE(runReview(*backup, stop.get_token())["status"], "failed");
    QCOMPARE(lc::configurationVersions(game)->size(), 0);
    QVERIFY(push());
  }

  void modTrust() {
    binding.worlds = false;
    binding.manifest = false;
    binding.mods = true;
    QVERIFY(dummyMod(game));
    context->initializeInstances(context->minecraftDirs.first());
    QVERIFY(connectBoth());
    QVERIFY(push());
    const auto receive = plan(peer, "download");
    QCOMPARE(receive["needsModTrust"], true);
    QVERIFY(redacted(receive));
    const auto service = tool(peer, "manage_sync");
    const auto denied = service.preview(usePlan(receive));
    QVERIFY(!denied);
    QCOMPARE(denied.error()["reason"], "mod_trust_required");
    auto forced = usePlan(receive);
    forced["trustMods"] = true;
    QVERIFY(!service.preview(forced));
    const auto review = service.preview(usePlan(receive, "trust_mods"));
    QVERIFY(review && review->details.contains("synthetic.jar"));
    const auto stale = plan(peer, "download");
    QCOMPARE(runReview(*review)["status"], "failed");
    QVERIFY(!service.preview(usePlan(stale)));
    const auto trust = sync(peer, usePlan(stale, "trust_mods"));
    QCOMPARE(trust["status"], "applied");
    QCOMPARE(trust["transferStatus"], "not_started");
    QVERIFY(!peer.exists("mods/synthetic.jar"));
    const auto install = service.preview(usePlan(stale));
    QVERIFY(install && install->details.contains("synthetic.jar"));
    const auto done = runReview(*install);
    QCOMPARE(done["transferStatus"], "completed");
    QCOMPARE(get(game, "mods/synthetic.jar"), get(peer, "mods/synthetic.jar"));
    QVERIFY(!service.preview(usePlan(stale, "trust_mods")));
    QVERIFY(redacted(done));
  }
  void syncFailure() {
    QVERIFY(connectBoth());
    QVERIFY(push());
    const auto preview = plan(peer, "download");
    QVERIFY(preview["canApply"].toBool());
    QDirIterator it(remote.absolutePath(), QStringList{"b-*"}, QDir::Files,
                    QDirIterator::Subdirectories);
    QVERIFY(it.hasNext());
    const auto block = it.next();
    const auto bytes = get(remote, block);
    QVERIFY(!bytes.isEmpty());
    QVERIFY(put(remote, block, QByteArray(bytes.size(), 'X')));
    const auto result = sync(peer, usePlan(preview));
    QCOMPARE(result["status"], "failed");
    QCOMPARE(result["requiresVerification"], true);
    QCOMPARE(result["reason"], "transfer_failed");
    QCOMPARE(get(peer, "saves/Aster/level.dat"), "PRIVATE_Other_A");
    QCOMPARE(get(peer, "saves/Pine/level.dat"), "PRIVATE_Other_B");
    QVERIFY(redacted(result));
    QVERIFY(!tool(peer, "manage_sync").preview(usePlan(preview)));
    QVERIFY(put(remote, block, bytes));
    QCOMPARE(sync(peer, usePlan(plan(peer, "download")))["transferStatus"],
             "completed");
  }
  void syncRollback() {
    QVERIFY(connectBoth());
    QVERIFY(put(game, "saves/Z/level.dat", "PRIVATE_ADDITION"));
    QVERIFY(put(peer, "saves/Z/existing.txt", "PRIVATE_OCCUPIED"));
    QVERIFY(push());
    const auto preview = plan(peer, "download");
    QCOMPARE(preview["downloadGroups"].toInt(), 3);
    const auto failed = sync(peer, usePlan(preview));
    QCOMPARE(failed["status"], "failed");
    QCOMPARE(failed["requiresVerification"], true);
    QVERIFY(redacted(failed));
    QCOMPARE(get(peer, "saves/Aster/level.dat"), "PRIVATE_Other_A");
    QCOMPARE(get(peer, "saves/Pine/level.dat"), "PRIVATE_Other_B");
    QCOMPARE(get(peer, "saves/Z/existing.txt"), "PRIVATE_OCCUPIED");
    QVERIFY(!peer.exists("saves/Z/level.dat"));
    QVERIFY(kept(peer, "failed/saves/Aster/level.dat", "PRIVATE_Solo_A"));
    QVERIFY(QDir(peer).rename("saves/Z", "saves/Unrelated"));
    const auto retry = plan(peer, "download");
    QCOMPARE(retry["estimate"].toObject()["downloadBytes"].toInteger(-1), 0);
    QCOMPARE(sync(peer, usePlan(retry))["transferStatus"], "completed");
    QCOMPARE(get(peer, "saves/Z/level.dat"), "PRIVATE_ADDITION");
    QCOMPARE(get(peer, "saves/Unrelated/existing.txt"), "PRIVATE_OCCUPIED");
  }
  void manualReservation() {
    QVERIFY(connectBoth());
    const auto pending =
        tool(game, "manage_sync").preview(previewDirection("both"));
    QVERIFY(pending);
    allowed = false;
    QCOMPARE(runReview(*pending)["status"], "failed");
    allowed = true;
    {
      QObject busy;
      QVERIFY(automation->reserveManualSync(busy));
      QCOMPARE(plan(game, "upload")["status"], "failed");
    }
    {
      const auto key =
          detail::digest(root.relativeFilePath(game.absolutePath()).toUtf8());
      QLockFile lock(root.filePath("zml/.lifecycle-" + key + ".lock"));
      QVERIFY(lock.tryLock(0));
      QCOMPARE(plan(game, "upload")["status"], "failed");
      QCOMPARE(perform(actions(), {{"action", "snapshot"}})["status"],
               "failed");
      QCOMPARE(lc::snapshots(game)->size(), 0);
    }
    {
      const auto busy = InstanceModLock::acquire(game);
      QVERIFY(busy);
      QVERIFY(!actions().preview({{"action", "snapshot"}}));
      QCOMPARE(plan(game, "upload")["status"], "failed");
    }
    QVERIFY(remote.isEmpty());
    QVERIFY(push());
  }

  void baselineOnly() {
    QVERIFY(connectBoth());
    QVERIFY(push());
    QVERIFY(
        put(peer, "saves/Aster/level.dat", get(game, "saves/Aster/level.dat")));
    QVERIFY(
        put(peer, "saves/Pine/level.dat", get(game, "saves/Pine/level.dat")));
    const auto compare = plan(peer, "both");
    QCOMPARE(compare["groups"].toInt(-1), 0);
    QCOMPARE(compare["canApply"], true);
    QCOMPARE(compare["baselineOnly"], true);
    const auto noted = sync(peer, usePlan(compare));
    QCOMPARE(noted["baselineOnly"], true);
    QCOMPARE(noted["status"], "applied");
    QCOMPARE(noted["uploadBytes"].toInteger(-1), 0);
    QCOMPARE(noted["downloadBytes"].toInteger(-1), 0);
    const auto same = plan(peer, "both");
    QCOMPARE(same["canApply"], false);
    QCOMPARE(same["groups"].toInt(-1), 0);
    QVERIFY(!same.contains("planRef"));
  }

  void multipleHeads() {
    namespace wire = zml::storage::sync;
    binding.worlds = false;
    QVERIFY(connectBoth());
    const QDir destination(remote.filePath(
        "zml-sync-v1-" + binding.channel.toString(QUuid::Id128)));
    QStringList raw;
    for (const auto *version : {"1.20.1", "1.20.2"}) {
      wire::Groups groups;
      groups["instance"].version = {{"minecraft", version}};
      const auto bytes = wire::serialize(groups, {}, binding.channel);
      raw.append(wire::sha256(bytes));
      QVERIFY(put(destination, wire::revisionName(raw.last(), {}), bytes));
    }
    const auto choice = plan(game, "both");
    QVERIFY(redacted(choice));
    QCOMPARE(choice["heads"].toInt(), 2);
    QCOMPARE(choice["needsRevisionChoice"], true);
    QCOMPARE(choice["canApply"], false);
    QVERIFY(!choice.contains("planRef"));
    const auto revisions = choice["revisions"].toArray();
    QCOMPARE(revisions.size(), 2);
    const auto firstRef =
        revisions.first().toObject()["revisionRef"].toString();
    for (const auto &id : raw)
      QVERIFY(!QJsonDocument(choice).toJson().contains(id.toUtf8()));
    auto request = previewDirection("download");
    request["revisionRef"] = firstRef;
    const auto selection = sync(game, request);
    QCOMPARE(selection["needsRevisionChoice"], false);
    QCOMPARE(selection["preserveBothGroups"].toInt(), 1);
    QCOMPARE(selection["mergesBranches"], false);
    const auto kept = sync(game, usePlan(selection));
    QCOMPARE(kept["preservedCopy"], true);
    QCOMPARE(kept["receivedManifest"], true);
    QCOMPARE(destination.entryList({"r-*.json"}, QDir::Files).size(), 2);
    QVERIFY(get(game, "zml/config.json").contains("1.20.4"));
    const auto again = plan(game, "both");
    request["direction"] = "upload";
    QVERIFY(!tool(game, "manage_sync").preview(request));
    request["revisionRef"] =
        again["revisions"].toArray().first().toObject()["revisionRef"];
    const auto proposed = sync(game, request);
    QCOMPARE(proposed["mergesBranches"], true);
    QCOMPARE(destination.entryList({"r-*.json"}, QDir::Files).size(), 2);
    QCOMPARE(sync(game, usePlan(proposed))["transferStatus"], "completed");
    const auto merged = plan(game, "both");
    QCOMPARE(merged["heads"].toInt(), 1);
    QCOMPARE(merged["revisionCount"].toInt(), 3);
    QCOMPARE(destination.entryList({"r-*.json"}, QDir::Files).size(), 3);
  }

  void bindingIdentity() {
    QVERIFY(connectBoth());
    const auto toolBefore = tool(game, "manage_sync");
    const auto preview = toolBefore.preview(previewDirection("upload"));
    QVERIFY(preview);
    const auto path = game.filePath("zml/cloud-sync.json");
    std::error_code ec;
    std::filesystem::create_hard_link(
        QFileInfo(path).filesystemFilePath(),
        QFileInfo(home, "binding-link").filesystemFilePath(), ec);
    QVERIFY(!ec);
    QVERIFY(tool(game, "manage_sync").name.isEmpty());
    QVERIFY(tool(game, "sync_status").invoke({}).contains("error"));
    QCOMPARE(runReview(*preview)["status"], "failed");
    QVERIFY(remote.isEmpty());
    QVERIFY(QFile::remove(home.filePath("binding-link")));
    const auto card = toolBefore.preview(previewDirection("upload"));
    QVERIFY(card);
    QVERIFY(QDir(home).rename("PRIVATE_STORAGE_LOCATION", "PRIVATE_OLD"));
    QVERIFY(remote.mkpath("."));
    QCOMPARE(runReview(*card)["status"], "failed");
    QVERIFY(remote.isEmpty());
    QVERIFY(QDir(home.filePath("PRIVATE_OLD")).isEmpty());
    QVERIFY(QDir(game).rename("zml/cloud-sync.json", "zml/original.json"));
    QVERIFY(QFile::link(game.filePath("zml/original.json"), path));
    QVERIFY(tool(game, "manage_sync").name.isEmpty());
    QVERIFY(tool(game, "sync_status").invoke({}).contains("error"));
    QVERIFY(!toolBefore.preview(previewDirection("upload")));
  }

  void detachedOwner() {
    QVERIFY(connectBoth());
    const auto review =
        tool(game, "manage_sync").preview(previewDirection("upload"));
    QVERIFY(review);
    bool received = false;
    std::unique_ptr<QObject> owner = std::make_unique<QObject>();
    review->apply(owner.get(), {}, [&](auto) { received = true; });
    owner.reset();
    QTRY_VERIFY(status()["status"] != "running");
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QCOMPARE(status()["status"], "canceled");
    QVERIFY(!received && remote.isEmpty());
    QVERIFY(push());
  }

  void statusLifetime() {
    QVERIFY(connectBoth());
    const auto preview = plan(game, "upload");
    QVERIFY(preview["canApply"].toBool());
    detail::maintenance::Bound state;
    for (const auto &target : instanceTargets(*context, {}, services))
      if (target.directory == game.absolutePath())
        state = detail::maintenance::bind(target, services.maintenance,
                                          services.instancesChanged)
                    .state;
    QVERIFY(state);
    {
      std::scoped_lock lock(state->mutex);
      QVERIFY(state->ticket);
      QVERIFY(state->ticket->expires.remainingTime() > 0);
      QVERIFY(state->ticket->expires.remainingTime() <= 5 * 60 * 1000);
      // 在隔离用例中推进状态的截止时间，不等待真实的五分钟。
      state->ticket->expires = QDeadlineTimer(0);
    }
    QVERIFY(!tool(game, "manage_sync").preview(usePlan(preview)));
    QVERIFY(remote.isEmpty());
    QCOMPARE(status()["operationRef"], preview["operationRef"]);
    {
      std::scoped_lock lock(state->mutex);
      QVERIFY(state->expiry.remainingTime() > 0);
      QVERIFY(state->expiry.remainingTime() <= 15 * 60 * 1000);
      state->expiry = QDeadlineTimer(0);
    }
    QCOMPARE(status()["status"], "no_recent_operation");
    auto next = plan(game, "upload");
    const auto apply = tool(game, "manage_sync").preview(usePlan(next));
    QVERIFY(apply);
    std::stop_source stop;
    QObject owner;
    bool delivered = false;
    apply->apply(&owner, stop.get_token(), [&](auto) { delivered = true; });
    QCOMPARE(status()["status"], "running");
    stop.request_stop();
    QTRY_VERIFY(status()["status"] != "running");
    const auto result = status();
    QVERIFY(!delivered);
    if (result["status"] == "applied") {
      // 进入发布阶段后，较晚的停止请求不得把实际成功结果改成已取消。
      QCOMPARE(result["transferStatus"], "completed");
    } else {
      QCOMPARE(result["status"], "canceled");
      QCOMPARE(result["requiresVerification"], true);
    }
    QVERIFY(!tool(game, "manage_sync").preview(usePlan(next)));
  }
};
} // namespace

// 在构造 AppContext 前校验临时目录，防止直接运行时触碰真实配置。
static void runHistoryFixture() {
  const auto home = qEnvironmentVariable("ZML_TEST_HOME");
  if (home.isEmpty() || home != QDir::homePath() ||
      qEnvironmentVariable("XDG_CONFIG_HOME") != home + "/config" ||
      !QFileInfo::exists(home + "/.history-fixture"))
    qFatal("Launch this test via CTest with an isolated profile");
  QTimer::singleShot(0, QCoreApplication::instance(), [] {
    QApplication::setQuitOnLastWindowClosed(false);
    HistoryEntryTest test;
    QCoreApplication::exit(QTest::qExec(
        &test, QStringList{"history-entry",
                           qEnvironmentVariable("ZML_HISTORY_SCENARIO")}));
  });
}
Q_COREAPP_STARTUP_FUNCTION(runHistoryFixture)
#include "HistoryEntryTest.moc"
