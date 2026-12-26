#pragma once
#include "../agent/Server.hpp"
#include "Gui/ChatPage.hpp"
#include "Gui/InstalledModsModel.hpp"

// 由 tests/offline 的 LauncherScenarios.hpp 提供临时配置、实例和内存下载器。
// 保留正式的注册、实例选择、快照保护、下载中心和模组表格刷新路径。
namespace launcher_test {
static void assistantMods(Scenario &app) {
  app.context.OnlineProfiles.clear();
  cfTest::Scene api;
  QVERIFY(app.seedMods(api));
  api.addFile(11, 102, "base-new.jar");
  app.downloads.payloads.insert(api.url(102), api.bytes.value(102));
  au::Policy guard;
  guard.beforeUpdate = true;
  QVERIFY(app.manage->automation().savePolicy(app.game, guard));

  auto *tabs = app.manage->findChild<QTabWidget *>("managementTabs");
  auto *table = app.manage->findChild<QTableView *>("installedModsTable");
  QVERIFY(tabs && table);
  const auto files = [&] {
    QStringList result;
    if (table->isVisible() && table->isEnabled() && table->model())
      for (int i = 0; i < table->model()->rowCount(); ++i)
        result << table->model()
                      ->index(i, InstalledModsModel::File)
                      .data()
                      .toString();
    result.sort();
    return result;
  };
  const QStringList original{"base.jar", "owner.jar"};
  const QStringList updated{"base-new.jar", "owner-new.jar"};
  tabs->setCurrentIndex(2);
  QTRY_COMPARE(files(), original);

  Server server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  auto *chat = app.window->findChild<ChatPage *>();
  QVERIFY(chat && app.visit(chat));
  auto &settings = app.context.assistantSettings();
  QTRY_COMPARE(settings.state(), zml::agent::AssistantSettings::State::Ready);
  QVERIFY(settings.apply({server.model(), false, 10}, true));
  auto *picker = chat->findChild<QComboBox *>("chatInstance");
  auto *input = chat->findChild<QPlainTextEdit *>();
  auto *send = chat->findChild<QPushButton *>("send");
  QVERIFY(picker && input && send);
  QCOMPARE(picker->currentData().toString(), app.game.absolutePath());
  QSignalSpy refresh(chat, &ChatPage::instanceModsChanged);
  const auto card = [&]() -> AssistantCard * {
    for (auto *item : chat->findChildren<AssistantCard *>("approvalCard"))
      if (item->isVisible())
        return item;
    return nullptr;
  };
  const auto approve = [&] {
    auto *button = card()
                       ? card()->findChild<QPushButton *>("applyInstanceChange")
                       : nullptr;
    if (!button || !button->isEnabled())
      return false;
    button->click();
    return true;
  };
  const auto ask = [&](const QString &name, const QJsonObject &args) {
    const QJsonObject request{
        {"type", "function_call"},
        {"name", name},
        {"call_id", QString::number(server.requests.size() + 1)},
        {"arguments", QString::fromUtf8(
                          QJsonDocument(args).toJson(QJsonDocument::Compact))}};
    server.replies = {
        QJsonDocument(QJsonObject{{"status", "completed"},
                                  {"output", QJsonArray{request}}})
            .toJson(),
        R"({"status":"completed","output":[{"type":"message","content":[{"type":"output_text","text":"done"}]}]})"};
    input->setPlainText("测试 " + name);
    if (name == "manage_mod")
      QTest::keyClick(input, Qt::Key_Return);
    else
      send->click();
  };
  const auto last = [&]() {
    if (server.requests.isEmpty())
      return QJsonObject{};
    const auto sent = server.requests.last()["input"].toArray();
    if (sent.isEmpty())
      return QJsonObject{};
    return QJsonDocument::fromJson(
               sent.last().toObject()["output"].toString().toUtf8())
        .object();
  };

  const auto queries = api.api.received.size();
  ask("manage_mod", {{"action", "update"},
                     {"source", "curseforge"},
                     {"selection", QJsonArray{"11@102", "22@202"}}});
  QTRY_VERIFY(card());
  QCOMPARE(api.api.received.size(), queries);
  QSet<QString> schemas;
  for (const auto &definition : server.requests.first()["tools"].toArray()) {
    const auto name = definition.toObject()["name"].toString();
    QVERIFY(!name.isEmpty() && !schemas.contains(name));
    schemas.insert(name);
  }
  for (const auto *tool : {"search_mods", "mod_catalog", "mod_impact",
                           "mod_updates", "manage_mod", "undo_mod_update"})
    QVERIFY2(schemas.contains(tool), tool);
  QVERIFY(approve());
  QTRY_VERIFY_WITH_TIMEOUT(card(), 12000);
  auto *preview = card()->findChild<QPlainTextEdit *>("changePreview");
  QVERIFY(preview && preview->toPlainText().contains("owner-new.jar") &&
          preview->toPlainText().contains("base-new.jar"));
  const auto initial = lc::configurationVersions(app.game);
  QVERIFY(initial && initial->isEmpty());
  QVERIFY(app.downloads.attempts.isEmpty());
  QVERIFY(approve());
  QTRY_VERIFY_WITH_TIMEOUT(picker->isEnabled(), 15000);
  QCOMPARE(last()["status"].toString(), "applied");
  QCOMPARE(last()["selected"].toInt(), 2);
  QCOMPARE(refresh.size(), 1);
  QCOMPARE(refresh.at(0).at(0).toString(), app.game.absolutePath());
  const auto history = lc::configurationVersions(app.game);
  QVERIFY(history && history->size() == 1);
  QCOMPARE(app.downloads.attempts.size(), 2);
  QCOMPARE(app.center->list()->taskCount(), 2);
  ask("download_tasks", {{"category", "modUpdate"}});
  QTRY_VERIFY(card());
  QVERIFY(approve());
  QTRY_VERIFY(picker->isEnabled());
  const auto updateTransfers = last();
  QCOMPARE(updateTransfers["matches"].toInt(), 2);
  for (const auto &item : updateTransfers["items"].toArray()) {
    const auto row = item.toObject();
    QCOMPARE(row["category"].toString(), "modUpdate");
    QCOMPARE(row["state"].toString(), "complete");
    QVERIFY(row["allowedActions"].toArray().isEmpty());
  }
  for (const auto &task : app.downloads.tasks()) {
    QCOMPARE(task->category(), DownloadTask::Category::ModUpdate);
    QVERIFY(app.center->list()->widgetForTask(task));
  }
  QVERIFY(app.visit(app.manage));
  tabs->setCurrentIndex(2);
  QTRY_COMPARE(files(), updated);
  QVERIFY(app.visit(chat));
  const auto checked = api.api.received.size();
  ask("mod_impact", {{"action", "undo_preview"}});
  QTRY_VERIFY(card());
  QVERIFY(approve());
  QTRY_VERIFY(picker->isEnabled());
  const auto ref = last()["undoRef"].toString();
  QCOMPARE(ref.size(), 24);
  ask("undo_mod_update", {{"undoRef", ref}});
  QTRY_VERIFY(card());
  QVERIFY(approve());
  QTRY_VERIFY_WITH_TIMEOUT(picker->isEnabled(), 15000);
  QCOMPARE(last()["status"].toString(), "applied");
  QCOMPARE(refresh.size(), 2);
  QCOMPARE(api.api.received.size(), checked);
  QCOMPARE(app.downloads.attempts.size(), 2);
  QVERIFY(app.visit(app.manage));
  tabs->setCurrentIndex(2);
  QTRY_COMPARE(files(), original);
  QCOMPARE(read(app.game.filePath("mods/base.jar")), api.bytes[101]);
  QCOMPARE(read(app.game.filePath("mods/owner.jar")), api.bytes[201]);
  QCOMPARE(read(app.game.filePath("saves/World/level.dat")),
           QByteArray("my-world"));
  for (const auto &request : server.requests) {
    const auto data = QJsonDocument(request).toJson();
    QVERIFY(!data.contains("mock-token") && !data.contains("forgecdn") &&
            !data.contains(app.game.absolutePath().toUtf8()) &&
            !data.contains("owner-new.jar"));
  }
}
} // namespace launcher_test
