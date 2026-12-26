#pragma once
#include "../agent-tasks/TaskScenario.hpp"
#include "../assistant-entry/AssistantUi.hpp"
#include "VersionFixture.hpp"

namespace version_test {
// Server 在没有预置下一条答复时保留请求，允许模拟模型引用本轮实际发回的
// installRef。
static bool replyToCatalog(Server &server, const QByteArray &payload) {
  for (auto *socket : server.findChildren<QTcpSocket *>()) {
    if (socket->state() != QAbstractSocket::ConnectedState)
      continue;
    const auto response =
        QByteArray("HTTP/1.1 200 OK\r\nConnection: close\r\n"
                   "Content-Type: application/json\r\nContent-Length: ") +
        QByteArray::number(payload.size()) + "\r\n\r\n" + payload;
    if (socket->write(response) != response.size())
      return false;
    socket->disconnectFromHost();
    return true;
  }
  return false;
}

static void chat(Scenario &app, bool english) {
  QVERIFY(seed(app));
  catalog(app);
  QVERIFY(app.open());
  auto *chat = app.window->findChild<ChatPage *>();
  QVERIFY(chat && app.visit(chat));
  launcher_test::AssistantUi ui{chat};
  Server server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  auto &settings = app.context.assistantSettings();
  QTRY_COMPARE(settings.state(), AssistantSettings::State::Ready);
  QVERIFY(settings.apply({server.model(), false, 12}, true));
  QVERIFY(ui.ready());
  QCOMPARE(ui.picker->currentData().toString(), app.game.absolutePath());
  QSignalSpy modNotices(chat, &ChatPage::instanceModsChanged);
  const auto file = app.game.filePath("zml/jvmArgs.json");
  const auto old = read(file);
  const auto other = read(otherPath(app));
  const auto preview = [&] {
    auto *details =
        ui.card() ? ui.card()->findChild<QPlainTextEdit *>("changePreview")
                  : nullptr;
    return details ? details->toPlainText() : QString{};
  };
  const QJsonObject edit{{"action", "jvm"}, {"maximumMiB", 3072}};
  server.replies = {batch({call("manage_runtime", "deny", edit)}), answer};
  ui.ask("do not change memory");
  QTRY_VERIFY(ui.card());
  QVERIFY(redacted(preview().toUtf8()) && preview().contains("3072"));
  QVERIFY(preview().contains(english ? "Maximum heap size" : "最大堆内存"));
  QCOMPARE(read(file), old);
  QVERIFY(ui.respond(false));
  QTRY_VERIFY(ui.sessions->isEnabled());
  QCOMPARE(output(server, "deny")["status"].toString(), "declined");
  QCOMPARE(read(file), old);
  QSet<QString> names;
  for (const auto &item : server.requests.first()["tools"].toArray())
    names.insert(item.toObject()["name"].toString());
  for (const auto *tool :
       {"version_options", "version_catalog", "version_catalog_async",
        "version_status", "manage_version", "manage_runtime", "check_java",
        "check_installation", "control_run", "wait", "yield"})
    QVERIFY2(names.contains(tool), tool);

  server.replies = {
      batch({call("manage_runtime", "set", edit)}),
      batch({call("check_java", "after"), call("version_status", "progress")}),
      answer};
  ui.input->setPlainText("change the memory");
  ui.send->click();
  QTRY_VERIFY(ui.card());
  QCOMPARE(read(file), old);
  QVERIFY(ui.respond(true));
  QTRY_VERIFY(ui.sessions->isEnabled());
  QCOMPARE(output(server, "set")["status"].toString(), "applied");
  QCOMPARE(
      output(server, "after")["jvmOptions"].toObject()["maximumMiB"].toInt(),
      3072);
  QCOMPARE(output(server, "progress")["action"].toString(), "jvm");
  QVERIFY(read(file).contains("PRIVATE_JVM_VALUE"));
  QCOMPARE(modNotices.size(), 0);

  const auto attempts = app.downloads.attempts;
  server.replies = {batch({call("version_catalog", "no-net", findFabric)}),
                    answer};
  ui.ask("do not fetch versions");
  QTRY_VERIFY(ui.card());
  QCOMPARE(app.downloads.attempts, attempts);
  QVERIFY(ui.respond(false));
  QTRY_VERIFY(ui.sessions->isEnabled());
  QCOMPARE(app.downloads.attempts, attempts);
  server.replies = {
      batch({call("version_catalog_async", "search", findFabric)}),
      batch({call("yield", "results")}), answer};
  ui.ask("query versions");
  QTRY_VERIFY(ui.card());
  QCOMPARE(app.downloads.attempts, attempts);
  QVERIFY(ui.respond(true));
  QTRY_VERIFY(ui.sessions->isEnabled());
  QCOMPARE(app.downloads.attempts.size(), attempts.size() + 2);
  const auto results = output(server, "results")["results"].toArray();
  QCOMPARE(results.size(), 1);
  const auto compatible = results.first().toObject()["result"].toObject();
  QCOMPARE(compatible["total"].toInt(), 1);
  QVERIFY(redacted(QJsonDocument(compatible).toJson()));
  const auto local =
      tools(app)["version_options"].invoke({{"action", "installed"}});
  const auto next = row(local, "minecraft", "1.21.1").value("versionRef");
  server.replies = {batch({call("manage_version", "switch",
                                {{"action", "switch"}, {"versionRef", next}})}),
                    batch({call("instance_info", "info")}), answer};
  ui.ask("switch to 1.21.1");
  QTRY_VERIFY(ui.card());
  QVERIFY(preview().contains("1.21.1") && preview().contains("1.20.4"));
  QCOMPARE(config(app.game)["minecraftVersion"].toString(), "1.20.4");
  QVERIFY(ui.respond(true));
  QTRY_VERIFY(ui.sessions->isEnabled());
  QCOMPARE(output(server, "switch")["status"].toString(), "applied");
  QCOMPARE(output(server, "info")["minecraft"].toString(), "1.21.1");
  QCOMPARE(config(app.game)["minecraftVersion"].toString(), "1.21.1");
  for (bool approve : {false, true}) {
    const auto requestCount = server.requests.size();
    const auto attemptCount = app.downloads.attempts.size();
    const auto before = config(app.game);
    const auto catalogId = approve ? "find-yes" : "find-no";
    const auto installationId = approve ? "install-yes" : "install-no";
    server.replies = {batch({call("version_catalog", catalogId, findFabric)})};
    ui.ask("find and install the listed Fabric version");
    QTRY_VERIFY(ui.card());
    QVERIFY(preview().contains(english ? "separate approval" : "单独批准"));
    QCOMPARE(app.downloads.attempts.size(), attemptCount);
    QVERIFY(ui.respond(true));
    QTRY_COMPARE(server.requests.size(), requestCount + 2);
    const auto result = output(server, catalogId);
    QVERIFY(redacted(QJsonDocument(result).toJson()));
    const auto ref = row(result, "minecraft", "1.21.4").value("installRef");
    QVERIFY(!ref.toString().isEmpty());
    if (approve)
      server.replies = {batch({call("instance_info", "installed"),
                               call("version_status", "receipt")}),
                        answer};
    else
      server.replies = {answer};
    QVERIFY(replyToCatalog(
        server, batch({call("manage_version", installationId,
                            {{"action", "install"}, {"installRef", ref}})})));
    QTRY_VERIFY(ui.card());
    QVERIFY(preview().contains("Fabric") && preview().contains("1.21.4") &&
            preview().contains(english ? "shared resources" : "共享资源"));
    QCOMPARE(config(app.game), before);
    QCOMPARE(app.downloads.attempts.size(), attemptCount + 2);
    QVERIFY(ui.respond(approve));
    QTRY_VERIFY(ui.sessions->isEnabled());
    if (!approve) {
      QCOMPARE(output(server, installationId)["status"].toString(), "declined");
      QCOMPARE(config(app.game), before);
      QCOMPARE(app.downloads.attempts.size(), attemptCount + 2);
      QVERIFY(!app.downloads.attempts.contains(metadataUrl));
      continue;
    }
    QCOMPARE(output(server, installationId)["status"].toString(), "applied");
    QCOMPARE(output(server, "installed")["minecraft"].toString(), "1.21.4");
    QCOMPARE(output(server, "receipt")["action"].toString(), "install");
    auto *receipt = chat->findChild<QLabel *>("instanceActionResult");
    QVERIFY(receipt && receipt->text().contains("Java 21"));
    QCOMPARE(config(app.game)["fabricVersion"].toString(), "0.16.0");
    QVERIFY(app.downloads.attempts.contains(fabricJar));
  }
  server.replies = {batch({call("download_tasks", "installedDownloads", {{"category","game"}})}), answer};
  ui.ask("Check the installation transfers for this instance");
  QTRY_VERIFY(ui.card());
  QVERIFY(ui.respond(true));
  QTRY_VERIFY(ui.sessions->isEnabled());
  const auto transfers = output(server, "installedDownloads");
  const auto allTasks = app.downloads.tasks();
  const auto gameCount = std::ranges::count_if(allTasks, [](const auto &t) {
    return t->category() == DownloadTask::Category::Game;
  });
  QVERIFY(gameCount > 0);
  QCOMPARE(transfers["matches"].toInt(), gameCount);
  for (const auto &entry : transfers["items"].toArray()) {
    const auto row = entry.toObject();
    QCOMPARE(row["category"].toString(), "game");
    QCOMPARE(row["state"].toString(), "complete");
    QVERIFY(row["allowedActions"].toArray().isEmpty());
  }
  QVERIFY(redacted(QJsonDocument(transfers).toJson()));
  QCOMPARE(read(otherPath(app)), other);
  QCOMPARE(app.home->selectedInstanceDirectory(), app.game.absolutePath());
  QCOMPARE(modNotices.size(), 0);
  QVERIFY(!app.home->runSessions().activeCount());
  for (const auto &request : std::as_const(server.requests))
    QVERIFY(redacted(QJsonDocument(request["input"].toArray()).toJson()));
  ui.picker->setCurrentIndex(0);
  server.replies = {answer};
  ui.ask("plain conversation");
  QTRY_VERIFY(ui.sessions->isEnabled());
  QVERIFY(server.requests.last()["tools"].toArray().isEmpty());
}
} // namespace version_test
