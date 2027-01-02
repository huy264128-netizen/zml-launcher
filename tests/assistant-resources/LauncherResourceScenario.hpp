#pragma once
#include "../agent-tasks/TaskScenario.hpp"
#include "../assistant-entry/AssistantUi.hpp"
#include "Gui/InstanceResourcesWidget.hpp"
#include <QTableWidget>

// 由 tests/offline 引入。通过正式页面注册、顶栏、助手和下载中心检查合成实例。
namespace launcher_test {
static void assistantResources(Scenario &app, bool english) {
  const auto suffix = english ? QStringLiteral("-en") : QStringLiteral("-zh");
  using namespace zml::agent;
  app.context.OnlineProfiles.clear();
  QVERIFY(app.seed());
  cfTest::Scene source;
  const auto zip =
      archiveFiles({{"pack.mcmeta", R"({"pack":{"pack_format":22}})"},
                    {"assets/demo/palette.txt", "fixture-payload-only"}});
  const auto project = MockApi::project(12);
  auto file = MockApi::file("bright.zip", zip, "1.20.4");
  app.downloads.payloads.insert(file["downloadUrl"].toString(), zip);
  source.api.respond = [&](const MockApi::Request &req) {
    return MockApi::curse(req, project, file);
  };
  QVERIFY(app.open() && app.visit(app.manage) &&
          app.select(app.manage, "Solo"));
  au::Policy policy;
  policy.beforeInstall = policy.beforeDisable = true;
  QVERIFY(app.manage->automation().savePolicy(app.game, policy));
  QVERIFY(app.visit(app.localResources));
  InstanceResourcesWidget *resources = nullptr;
  for (auto *page : app.localResources->findChildren<InstanceResourcesWidget *>())
    if (page->resourceKind() == ResourceKind::ResourcePack)
      resources = page;
  QVERIFY(resources);
  app.localResources->setCurrentWidget(resources);
  auto *table = resources->findChild<QTableWidget *>("instanceResourcesTable");
  QTRY_VERIFY(table && table->isVisible() && !resources->hasActiveWork());
  QCOMPARE(table->rowCount(), 0);

  Server model;
  QVERIFY(model.listen(QHostAddress::LocalHost));
  auto *chat = app.window->findChild<ChatPage *>();
  QVERIFY(chat && app.visit(chat));
  AssistantUi ui{chat};
  QVERIFY(ui.ready());
  auto &settings = app.context.assistantSettings();
  QTRY_COMPARE(settings.state(), AssistantSettings::State::Ready);
  QVERIFY(settings.apply({model.model(), false, 12}, true));
  QCOMPARE(ui.picker->currentData().toString(), app.game.absolutePath());
  QSignalSpy resourcesChanged(chat, &ChatPage::instanceResourcesChanged);
  QSignalSpy modsChanged(chat, &ChatPage::instanceModsChanged);
  auto ask = [&](const QString &tool, const QString &id,
                 const QJsonObject &args) {
    model.replies = {batch({call(tool, id, args)}), answer};
    ui.ask(id);
  };
  const auto preview = [&] {
    auto *text = ui.card()
                     ? ui.card()->findChild<QPlainTextEdit *>("changePreview")
                     : nullptr;
    return text ? text->toPlainText() : QString{};
  };
  const QJsonObject query{
      {"source", "curseforge"}, {"kind", "resources"}, {"query", "Bright"}};
  ask("resource_catalog", "search", query);
  QTRY_VERIFY(ui.card());
  QVERIFY(source.api.received.isEmpty());
  QSet<QString> names;
  for (const auto &def : model.requests.first()["tools"].toArray()) {
    const auto name = def.toObject()["name"].toString();
    QVERIFY(!names.contains(name));
    names.insert(name);
  }
  for (const auto *tool :
       {"list_resources", "manage_resource", "resource_catalog",
        "archive_preview", "backup_world", "manage_instance"})
    QVERIFY2(names.contains(tool), tool);
  QVERIFY(preview().contains("CurseForge") && ui.respond(true));
  QTRY_VERIFY(ui.sessions->isEnabled());
  const auto projectList = output(model, "search")["projects"].toArray();
  QCOMPARE(projectList.size(), 1);
  QCOMPARE(projectList.first().toObject()["projectId"].toString(), "81");
  QCOMPARE(source.api.received.size(), 1);
  QVERIFY(source.api.received.first().keyMatches);
  const QJsonObject install{{"source", "curseforge"},
                            {"kind", "resources"},
                            {"action", "install"},
                            {"projectId", "81"},
                            {"releaseId", "93"}};
  for (const auto &id : QStringList{"denyQuery", "denyChange", "install"}) {
    const auto before = source.api.received.size();
    ask("manage_resource", id, install);
    QTRY_VERIFY(ui.card());
    QCOMPARE(source.api.received.size(), before);
    QVERIFY(ui.respond(id != "denyQuery"));
    if (id == "denyQuery") {
      QTRY_VERIFY(ui.sessions->isEnabled());
      QCOMPARE(source.api.received.size(), before);
      QVERIFY(app.downloads.attempts.isEmpty());
      continue;
    }
    QTRY_VERIFY_WITH_TIMEOUT(ui.card(), 10000);
    QVERIFY(preview().contains("bright.zip") && preview().contains("1.20.4"));
    QVERIFY(
        preview().contains(english ? "Required dependencies" : "直接必需前置"));
    QVERIFY(!preview().contains("https://") &&
            !preview().contains("mock-token"));
    QVERIFY(app.downloads.attempts.isEmpty());
    QCOMPARE(source.api.received.size(), before + 2);
    if (id == "install")
      QVERIFY(
          app.capture(app.window.get(), "assistant-resource-install" + suffix));
    QVERIFY(ui.respond(id == "install"));
    QTRY_VERIFY_WITH_TIMEOUT(ui.sessions->isEnabled(), 15000);
    const auto result = output(model, id);
    if (id == "denyChange") {
      QCOMPARE(result["status"].toString(), "declined");
      QVERIFY(resourcesChanged.isEmpty() && app.downloads.attempts.isEmpty());
      QVERIFY(!app.game.exists("resourcepacks/bright.zip"));
      const auto beforeSnapshots = lc::configurationVersions(app.game);
      QVERIFY(beforeSnapshots && beforeSnapshots->isEmpty());
    } else {
      QVERIFY2(result["status"] == "applied",
               qPrintable(QJsonDocument(result).toJson()));
      QCOMPARE(source.api.received.size(), before + 4);
    }
  }
  QCOMPARE(resourcesChanged.size(), 1);
  QCOMPARE(resourcesChanged.first().first().toString(),
           app.game.absolutePath());
  QCOMPARE(read(app.game.filePath("resourcepacks/bright.zip")), zip);
  QCOMPARE(app.downloads.tasks().size(), 1);
  const auto task = app.downloads.tasks().first();
  QCOMPARE(task->category(), DownloadTask::Category::Resource);
  QVERIFY(app.center->list()->widgetForTask(task));
  ask("download_tasks", "resourceTransfers", {{"category", "resource"}});
  QTRY_VERIFY(ui.card());
  QVERIFY(ui.respond(true));
  QTRY_VERIFY(ui.sessions->isEnabled());
  const auto resourceTransfers = output(model, "resourceTransfers");
  QCOMPARE(resourceTransfers["matches"].toInt(), 1);
  const auto transferRow =
      resourceTransfers["items"].toArray().first().toObject();
  QCOMPARE(transferRow["state"].toString(), "complete");
  QCOMPARE(transferRow["category"].toString(), "resource");
  QVERIFY(transferRow["allowedActions"].toArray().isEmpty());
  QVERIFY(!QJsonDocument(resourceTransfers).toJson().contains("bright.zip"));
  const auto checkpoints = lc::configurationVersions(app.game);
  QVERIFY(checkpoints && checkpoints->size() == 1);
  QVERIFY(app.visit(app.localResources));
  app.localResources->setCurrentWidget(resources);
  QTRY_COMPARE(table->rowCount(), 1);
  QCOMPARE(table->item(0, 0)->text(), "bright.zip");
  QCOMPARE(table->item(0, 1)->checkState(), Qt::Checked);
  QVERIFY(app.visit(chat));

  const auto networkBefore = source.api.received.size();
  ask("list_resources", "installed",
      {{"kind", "resources"}, {"query", "bright"}});
  QTRY_VERIFY(ui.sessions->isEnabled());
  const auto items = output(model, "installed")["items"].toArray();
  QCOMPARE(items.size(), 1);
  const auto ref = items.first().toObject()["resourceRef"].toString();
  QCOMPARE(ref.size(), 24);
  ask("manage_resource", "disable",
      {{"kind", "resources"}, {"action", "disable"}, {"resourceRef", ref}});
  QTRY_VERIFY(ui.card());
  QVERIFY(ui.respond(true));
  QTRY_VERIFY(ui.card() && preview().contains("bright.zip"));
  QVERIFY(ui.respond(true));
  QTRY_VERIFY(ui.sessions->isEnabled());
  QCOMPARE(output(model, "disable")["status"].toString(), "applied");
  QCOMPARE(resourcesChanged.size(), 2);
  QVERIFY(!app.game.exists("resourcepacks/bright.zip"));
  QCOMPARE(read(app.game.filePath(
               "zml/disabled-resources/resourcepacks/bright.zip")),
           zip);
  QVERIFY(app.visit(app.localResources));
  app.localResources->setCurrentWidget(resources);
  QTRY_VERIFY(table->item(0, 1) &&
              table->item(0, 1)->checkState() == Qt::Unchecked);
  QVERIFY(app.visit(chat));

  ask("list_resources", "worlds", {{"kind", "worlds"}});
  QTRY_VERIFY(ui.sessions->isEnabled());
  const auto worlds = output(model, "worlds")["items"].toArray();
  QCOMPARE(worlds.size(), 1);
  const auto world = worlds.first().toObject()["worldRef"].toString();
  QCOMPARE(world.size(), 24);
  ask("archive_preview", "scope",
      {{"action", "export_world"}, {"worldRef", world}});
  QTRY_VERIFY(ui.card());
  QVERIFY(ui.respond(true));
  QTRY_VERIFY(ui.sessions->isEnabled());
  QVERIFY(output(model, "scope")["singleWorld"].toBool());
  ask("backup_world", "backup", {{"worldRef", world}});
  QTRY_VERIFY(ui.card());
  QVERIFY(ui.respond(true));
  QTRY_VERIFY(ui.card() && preview().contains("World"));
  QVERIFY(preview().contains(english ? "unencrypted" : "未加密"));
  QVERIFY(app.capture(app.window.get(), "assistant-world-backup" + suffix));
  QVERIFY(ui.respond(true));
  QTRY_VERIFY(ui.sessions->isEnabled());
  QCOMPARE(output(model, "backup")["status"].toString(), "applied");
  const auto saved = lc::snapshots(app.game);
  QVERIFY(saved && saved->size() == 1 && saved->first().world == "World");
  QCOMPARE(read(app.game.filePath("saves/World/level.dat")), "my-world");
  QCOMPARE(source.api.received.size(), networkBefore);
  QCOMPARE(app.downloads.attempts.size(), 1);
  QVERIFY(modsChanged.isEmpty());
  for (const auto &request : model.requests) {
    const auto body = QJsonDocument(request).toJson();
    QVERIFY(!body.contains(app.game.absolutePath().toUtf8()));
    QVERIFY(!body.contains("mock-token") && !body.contains("forgecdn.net") &&
            !body.contains("fixture-payload-only") &&
            !body.contains("my-world"));
  }
}
} // namespace launcher_test
