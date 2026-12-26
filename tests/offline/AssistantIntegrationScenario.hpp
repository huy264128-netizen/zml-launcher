#pragma once

#include "../agent-tasks/TaskScenario.hpp"
#include "../assistant-entry/AssistantUi.hpp"
#include "../assistant-provider/ProviderServer.hpp"
#include "Gui/LauncherTranslations.hpp"
#include <QScopeGuard>
#include <QScrollArea>
#include <QScrollBar>
#include <QToolButton>

// LauncherScenarios.hpp 提供应用上下文、合成实例、真实页面注册与内存下载器。
namespace launcher_test {

static void assistantWorkflow(Scenario &app, bool english) {
  using namespace zml::agent;
  app.context.OnlineProfiles.clear();
  QVERIFY(app.seed());
  // 支持的加载器决定是否提供在线模组目录和更新工具。仅写合成配置。
  QVERIFY(write(app.game.filePath("zml/config.json"),
                R"({"minecraftVersion":"1.21","fabricVersion":"0.16"})"));
  app.context.initializeInstances(app.root);
  app.context.minecraftDirs = {app.root};
  QVERIFY(app.open());
  ProviderServer model;
  model.catalog = {R"({"data":[{"id":"coral"},{"id":"jade"}]})"};
  auto *chat = app.window->findChild<ChatPage *>();
  QVERIFY(chat && app.visit(chat));
  AssistantUi ui{chat};
  auto &service = app.context.assistantSettings();
  QTRY_VERIFY(ui.ready() && ui.choose->isEnabled());
  QCOMPARE(ui.picker->currentData().toString(), app.game.absolutePath());
  QCOMPARE(ui.sessions->text(), english ? "Conversations" : "会话");
  QCOMPARE(ui.send->text(), english ? "Send" : "发送");
  QCOMPARE(ui.choose->text(), english ? "Select model  ▾" : "选择模型  ▾");
  ui.choose->click();
  auto *settings = app.settingsPage;
  QTRY_VERIFY(settings->isVisible() &&
              settings->currentPageKey() == "assistant");
  auto *url = settings->findChild<QLineEdit *>("assistantBaseUrl");
  auto *stream = settings->findChild<QCheckBox *>("assistantStream");
  auto *models = settings->findChild<QComboBox *>("assistantModelCombo");
  auto *profiles = settings->findChild<QComboBox *>("assistantProfiles");
  auto *save = settings->findChild<QPushButton *>("saveAssistantSettings");
  auto *add = settings->findChild<QPushButton *>("addAssistantProfile");
  auto *remove = settings->findChild<QPushButton *>("removeAssistantProfile");
  QVERIFY(url && stream && models && profiles && save && add && remove);
  url->setText(model.model(Protocol::Responses).baseUrl.toString());
  stream->setChecked(false);
  QTRY_COMPARE(models->count(), 2);
  QCOMPARE(model.catalogHeaders.size(), 1);
  QVERIFY(model.catalogHeaders.first().startsWith("get /v1/models "));
  models->setCurrentIndex(models->findText("jade"));
  QVERIFY(save->isEnabled());
  save->click();
  QVERIFY(confirmProfile(settings, true));
  QTRY_VERIFY(!service.busy() && service.configured());
  const auto first = service.activeProfileId();
  QVERIFY(!first.isNull());
  QCOMPARE(service.current().model.name, "jade");
  QTRY_COMPARE(models->count(), 2);
  models->setEditText("coral");
  QVERIFY(add->isEnabled());
  add->click();
  QVERIFY(confirmProfile(settings, true));
  QTRY_COMPARE(profiles->count(), 2);
  const auto second = service.activeProfileId();
  QVERIFY(first != second && !second.isNull());
  const auto path = app.context.launcherProfileDir.filePath("assistant.json");
  const auto both = read(path);
  QVERIFY(!both.contains("apiKey") && !both.contains("mock-key"));

  // 取消切换和取消删除都必须保留两份配置，且不会发出生成请求。
  profiles->setCurrentIndex(profiles->findData(first));
  QVERIFY(confirmProfile(settings, false));
  QCOMPARE(profiles->currentData().toUuid(), second);
  remove->click();
  QVERIFY(confirmProfile(settings, false));
  QCOMPARE(read(path), both);
  QCOMPARE(service.profiles().size(), 2);
  profiles->setCurrentIndex(profiles->findData(first));
  QVERIFY(confirmProfile(settings, true));
  QTRY_COMPARE(service.activeProfileId(), first);
  QVERIFY(model.requests.isEmpty());
  // 已有两份配置时显示全部四个操作，英文按钮不能撑破 720 像素窗口。
  auto *fields = settings->findChild<QScrollArea *>("assistantSettingsScroll");
  auto *footer = settings->findChild<QWidget *>("assistantSettingsActions");
  auto *outer = qobject_cast<QScrollArea *>(app.window->layout()->itemAt(1)->widget());
  QVERIFY(fields && outer && footer && !fields->isAncestorOf(footer));
  app.window->resize(720, 480);
  QCoreApplication::processEvents();
  QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
  QTRY_VERIFY(fields->verticalScrollBar()->maximum() > 0);
  const auto origin = footer->mapTo(app.window.get(), QPoint{});
  const auto lang = english ? QString("en") : QString("zh");
  for (bool bottom : {false, true}) {
    fields->verticalScrollBar()->setValue(bottom ? fields->verticalScrollBar()->maximum() : 0);
    QCoreApplication::processEvents();
    QVERIFY(app.capture(app.window.get(), "profiles-" + lang + (bottom ? "-end" : "-start")));
    QTRY_COMPARE(outer->horizontalScrollBar()->maximum(), 0);
    QTRY_COMPARE(fields->horizontalScrollBar()->maximum(), 0);
    QCOMPARE(footer->mapTo(app.window.get(), QPoint{}), origin);
    for (const auto *name : {"saveAssistantSettings", "addAssistantProfile",
                             "useAssistantOnce", "discardAssistantSettings"}) {
      auto *control = footer->findChild<QPushButton *>(name);
      QVERIFY2(control && control->isVisible(), name);
      const auto bounds = QRect(control->mapTo(app.window.get(), QPoint{}), control->size());
      QVERIFY2(app.window->rect().contains(bounds), name);
    }
  }
  app.window->resize(1280, 820);
  QCoreApplication::processEvents();
  QVERIFY(app.visit(chat));
  QCOMPARE(ui.choose->text(), "jade  ▾");

  auto dialog = ui.conversations();
  QVERIFY(dialog && dialog->isVisible());
  QCOMPARE(dialog->windowTitle(), english ? "Local conversations" : "本地会话");
  auto *days = dialog->findChild<QComboBox *>("chatSessionRetention");
  auto *drafts = dialog->findChild<QCheckBox *>("chatSessionDrafts");
  auto *apply = dialog->findChild<QPushButton *>("chatSessionApply");
  QVERIFY(days && drafts && apply);
  QCOMPARE(days->currentData().toInt(), 0);
  QVERIFY(!drafts->isChecked());
  days->setCurrentIndex(days->findData(7));
  drafts->click();
  answerConversationDialog(true);
  apply->click();
  QVERIFY(!apply->isEnabled());
  dialog->reject();
  QTRY_VERIFY(!dialog);

  model.replies = {{answer}};
  ui.ask("first question");
  QTRY_VERIFY(ui.view->toPlainText().endsWith("done"));
  QCOMPARE(ui.view->findChildren<QTextEdit *>("assistantMessageBody").size(),
           2);
  QCOMPARE(model.requests.size(), 1);
  QCOMPARE(model.requests.first()["model"].toString(), "jade");
  ui.input->setPlainText("held draft");
  ui.fresh->click();
  const auto history =
      app.context.launcherProfileDir.filePath("assistant-sessions.json");
  const auto original = read(history);
  QVERIFY(original.contains("first question") &&
          original.contains("held draft"));
  dialog = ui.conversations();
  QVERIFY(dialog && dialog->isVisible());
  dialog->findChild<QLineEdit *>("chatSessionSearch")
      ->setText("first question");
  auto *preview = dialog->findChild<QTextEdit *>("chatSessionPreview");
  auto *erase = dialog->findChild<QPushButton *>("chatSessionDelete");
  QVERIFY(erase && preview && preview->toPlainText().contains("done"));
  answerConversationDialog(false);
  erase->click();
  QCOMPARE(read(history), original);
  dialog->reject();
  QTRY_VERIFY(!dialog);
  QVERIFY(ui.view->isEmpty());
  QCOMPARE(model.requests.size(), 1);
  dialog = ui.conversations();
  QVERIFY(dialog);
  dialog->findChild<QLineEdit *>("chatSessionSearch")
      ->setText("first question");
  dialog->findChild<QPushButton *>("chatSessionOpen")->click();
  QTRY_VERIFY(!dialog);
  QCOMPARE(ui.input->toPlainText(), "held draft");
  QVERIFY(ui.view->toPlainText().contains("first question"));
  QCOMPARE(model.requests.size(), 1);

  // 关闭窗口并以相同的临时配置重新注册页面。不恢复 Agent、审批或旧上下文。
  app.window.reset();
  AppContext restored(app.context.launcherProfileDir);
  QVERIFY(!restored.minecraftDirs.isEmpty());
  auto &root = restored.minecraftDirs.first();
  restored.initializeInstances(root);
  Scenario next(restored, root, app.metadata, app.java);
  QVERIFY(next.open());
  auto *again = next.window->findChild<ChatPage *>();
  QVERIFY(again && next.visit(again));
  AssistantUi reopened{again};
  QTRY_VERIFY(reopened.ready() && reopened.choose->isEnabled());
  QCOMPARE(restored.assistantSettings().activeProfileId(), first);
  QCOMPARE(restored.assistantSettings().profiles().size(), 2);
  QCOMPARE(reopened.picker->currentData().toString(), app.game.absolutePath());
  QCOMPARE(reopened.input->toPlainText(), "held draft");
  QVERIFY(reopened.view->toPlainText().contains("first question"));
  QVERIFY(!reopened.card() && !reopened.input->isReadOnly());
  QCOMPARE(model.requests.size(), 1);
  model.replies = {{answer}};
  reopened.send->click();
  QTRY_COMPARE(model.requests.size(), 2);
  QTRY_VERIFY(reopened.sessions->isEnabled());
  const auto request = QJsonDocument(model.requests.last()).toJson();
  QVERIFY(request.contains("held draft") &&
          !request.contains("first question"));
  QSet<QString> names;
  for (const auto &entry : model.requests.last()["tools"].toArray())
    names.insert(entry.toObject()["name"].toString());
  for (const auto *name :
       {"instance_info", "diagnose_crash", "jni_metrics_async", "monitor",
        "wait", "yield", "mod_catalog", "mod_updates", "mod_impact",
        "manage_mod", "undo_mod_update", "version_options", "version_catalog",
        "version_catalog_async", "manage_version", "manage_runtime", "version_status",
        "list_resources", "resource_catalog", "archive_preview", "manage_resource",
        "backup_world", "download_tasks", "control_download", "storage_preview",
        "instance_history", "maintenance_status", "config_values", "config_batch"})
    QVERIFY2(names.contains(name), name);
  QCOMPARE(names.size(), model.requests.last()["tools"].toArray().size());

  // 模型失败后保留草稿，未确认不会自动重发。只有点击发送才再次请求。
  model.replies = {{R"({"error":{"message":"fixture-down"}})", 503}, {answer}};
  reopened.ask("try again");
  QTRY_COMPARE(model.requests.size(), 3);
  QTRY_VERIFY(reopened.sessions->isEnabled());
  QCOMPARE(reopened.input->toPlainText(), "try again");
  QVERIFY(reopened.view->toPlainText().contains(english ? "next request"
                                                        : "未加入上下文"));
  QCoreApplication::processEvents();
  QCOMPARE(model.requests.size(), 3);
  reopened.send->click();
  QTRY_COMPARE(model.requests.size(), 4);
  QTRY_VERIFY(reopened.sessions->isEnabled());
  QCOMPARE(QJsonDocument(model.requests.last()["input"].toArray())
               .toJson()
               .count("try again"),
           1);

  QVERIFY(write(next.game.filePath("logs/latest.log"),
                "[main/ERROR] java.lang.OutOfMemoryError: Java heap space\n"
                "ERROR --accessToken UNSENT_SAMPLE\n"));
  model.replies = {{batch({call("diagnose_crash", "deny")})}, {answer}};
  reopened.ask("decline read");
  QTRY_VERIFY(reopened.card());
  QCOMPARE(reopened.badge("deny"), english ? "Awaiting approval" : "等待批准");
  QVERIFY(reopened.respond(false));
  QTRY_VERIFY(reopened.sessions->isEnabled());
  QCOMPARE(reopened.badge("deny"), english ? "Declined" : "已拒绝");
  QVERIFY(
      !QJsonDocument(model.requests.last()).toJson().contains("outOfMemory"));

  model.replies = {{batch({call("diagnose_crash", "yes")})}, {answer}};
  reopened.ask("allow read");
  QTRY_VERIFY(reopened.card());
  QVERIFY(reopened.respond(true));
  QTRY_VERIFY(reopened.sessions->isEnabled());
  QCOMPARE(reopened.badge("yes"), english ? "Succeeded" : "成功");
  const auto diagnosis = QJsonDocument(model.requests.last()).toJson();
  QVERIFY(diagnosis.contains("outOfMemory") &&
          !diagnosis.contains("UNSENT_SAMPLE"));
  QVERIFY(!diagnosis.contains(app.game.absolutePath().toUtf8()));
  auto *toggle =
      reopened.row("yes")->findChild<QToolButton *>("toggleToolResult");
  QVERIFY(toggle && toggle->isEnabled());
  toggle->click();
  auto *tree = reopened.row("yes")->findChild<QTreeWidget *>("toolResult");
  QVERIFY(tree && tree->isVisible() && tree->topLevelItemCount() > 0);
  QVERIFY(Scenario::capture(next.window.get(),
                            english ? "assistant-en" : "assistant-zh"));

  // 没有启动游戏时，即使授权采样也应明确显示失败。
  model.replies = {{batch({call("jni_metrics", "offline", {{"seconds", 1}})})},
                   {answer}};
  reopened.ask("offline sample");
  QTRY_VERIFY(reopened.card());
  auto *details = reopened.card()->findChild<QPlainTextEdit *>("changePreview");
  QVERIFY(details && details->isReadOnly());
  QCOMPARE(details->toPlainText().section('\n', 0, 0),
           english ? "Sample Duration in Seconds　1" : "采样秒数　1");
  QVERIFY(reopened.respond(true));
  QTRY_VERIFY(reopened.sessions->isEnabled());
  QCOMPARE(reopened.badge("offline"), english ? "Failed" : "失败");
  QCOMPARE(model.requests.size(), 10);
  const auto data = read(history);
  QVERIFY(!data.contains("outOfMemory") && !data.contains("UNSENT_SAMPLE") &&
          !data.contains("diagnose_crash") && !data.contains("jni_metrics"));
  dialog = reopened.conversations();
  QVERIFY(dialog);
  answerConversationDialog(true);
  dialog->findChild<QPushButton *>("chatSessionDelete")->click();
  QTRY_VERIFY(!dialog);
  QVERIFY(reopened.view->isEmpty() &&
          !read(history).contains("first question"));
  QCOMPARE(restored.assistantSettings().profiles().size(), 2);
  QCOMPARE(model.requests.size(), 10);
  QVERIFY(next.downloads.attempts.isEmpty() &&
          app.downloads.attempts.isEmpty());
}

// 从启动器顶栏发起 Modrinth 更新。模型与目录只使用回环，下载器只返回合成字节。
static void assistantModrinth(Scenario &app) {
  using namespace zml::agent;
  app.context.OnlineProfiles.clear();
  QVERIFY(app.seed());
  QVERIFY(write(app.game.filePath("zml/config.json"),
                R"({"minecraftVersion":"1.21","fabricVersion":"0.16"})"));

  fixture::Fixture data;
  const auto old = data.add("alpha", 1, "alpha-old.jar");
  const auto next = data.add("alpha", 2, "alpha-new.jar");
  const auto lib = data.add("lib", 1, "lib.jar");
  data.add("skip", 1, "optional.jar");
  auto url = [](const ModRelease &r) {
    return r.files.first().urls.first().toString();
  };
  for (auto i = data.downloads.payloads.constBegin();
       i != data.downloads.payloads.constEnd(); ++i)
    app.downloads.payloads.insert(i.key(), i.value());
  const auto original = app.downloads.payloads.value(url(old));
  auto readGame = [&app](const QString &path) {
    return read(app.game.filePath(path));
  };
  QVERIFY(!original.isEmpty() &&
          write(app.game.filePath("mods/alpha-old.jar"), original));
  app.context.initializeInstances(app.root);
  bool indexed = false;
  for (auto &instance : app.root.instances) {
    if (instance.directory != app.game)
      continue;
    instance.mods.ready().waitForFinished();
    QCOMPARE(instance.mods.records().size(), 1);
    auto record = instance.mods.records().first();
    record.sourceId = "modrinth";
    record.projectId = "alpha";
    record.releaseId = old.releaseId;
    QVERIFY(instance.mods.upsert(record));
    indexed = true;
  }
  QVERIFY(indexed);
  app.context.minecraftDirs = {app.root};
  QVERIFY(app.open());
  auto *chat = app.window->findChild<ChatPage *>();
  QVERIFY(chat && app.visit(chat));
  AssistantUi ui{chat};
  QVERIFY(ui.ready());
  Server server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  auto &settings = app.context.assistantSettings();
  QTRY_COMPARE(settings.state(), AssistantSettings::State::Ready);
  QVERIFY(settings.apply({server.model(), false, 10}, true));
  QCOMPARE(ui.picker->currentData().toString(), app.game.absolutePath());

  fixture::Api api;
  QVERIFY(api.start(data));
  QCOMPARE(ModrinthSource::defaultMirror().apiBase.host(), "127.0.0.1");
  // 同时提供项目目录和精确发布。只有新版本依赖 lib，skip 是可选项。
  for (const auto &id : data.projects.keys()) {
    const auto path = "/project/" + id + "/version";
    auto releases = QJsonDocument::fromJson(api.replies.value(path)).array();
    for (qsizetype i = 0; i < releases.size(); ++i) {
      auto release = releases.at(i).toObject();
      if (release["id"] == next.releaseId)
        release["dependencies"] = QJsonArray{
            QJsonObject{{"dependency_type", "required"}, {"project_id", "lib"}},
            QJsonObject{{"dependency_type", "optional"},
                        {"project_id", "skip"}}};
      releases[i] = release;
      api.replies["/version/" + release["id"].toString()] =
          QJsonDocument(release).toJson();
    }
    api.replies[path] = QJsonDocument(releases).toJson();
  }

  const QJsonArray selection{"alpha@alpha2"};
  const QJsonObject update{
      {"source", "modrinth"}, {"action", "update"}, {"selection", selection}};
  auto ask = [&](const QString &tool, const QString &id,
                 const QJsonObject &args) {
    server.replies = {batch({call(tool, id, args)}), answer};
    ui.ask(id);
  };
  QSignalSpy changed(chat, &ChatPage::instanceModsChanged);
  const auto index = readGame("zml/mods.json");
  QVERIFY(!index.isEmpty());
  auto preview = update;
  preview["action"] = "preview";
  ask("mod_updates", "plan", preview);
  QTRY_VERIFY(ui.card());
  QVERIFY(api.queries.isEmpty() && app.downloads.attempts.isEmpty());
  QVERIFY(ui.respond(true));
  QTRY_VERIFY_WITH_TIMEOUT(ui.sessions->isEnabled(), 12000);
  const auto plan = output(server, "plan");
  QVERIFY2(plan["executable"].toBool(),
           qPrintable(QJsonDocument(plan).toJson()));
  QCOMPARE(plan["addedFiles"].toInt(), 2);
  QCOMPARE(plan["removedFiles"].toInt(), 1);
  QVERIFY(!api.queries.isEmpty() && app.downloads.attempts.isEmpty());

  for (const auto &id : QStringList{"decline", "corrupt", "retry"}) {
    const auto before = app.downloads.attempts.size();
    const auto queries = api.queries.size();
    ask("manage_mod", id, update);
    QTRY_VERIFY(ui.card());
    QCOMPARE(api.queries.size(), queries);
    QVERIFY(ui.respond(true));
    QTRY_VERIFY_WITH_TIMEOUT(ui.card(), 12000);
    auto *review = ui.card()->findChild<QPlainTextEdit *>("changePreview");
    QVERIFY(review && review->toPlainText().contains("alpha-new.jar") &&
            review->toPlainText().contains("lib.jar") &&
            !review->toPlainText().contains("optional.jar"));
    QCOMPARE(app.downloads.attempts.size(), before);
    app.downloads.payloads[url(lib)] =
        id == "corrupt" ? QByteArray("damaged")
                        : data.downloads.payloads.value(url(lib));
    QVERIFY(ui.respond(id != "decline"));
    QTRY_VERIFY_WITH_TIMEOUT(ui.sessions->isEnabled(), 15000);
    const auto receipt = output(server, id);
    if (id == "retry") {
      QCOMPARE(receipt["status"].toString(), "applied");
      QCOMPARE(changed.size(), 1);
      QVERIFY(app.downloads.attempts.size() > before);
      break;
    }
    QCOMPARE(receipt["status"].toString(),
             id == "decline" ? "declined" : "failed");
    QCOMPARE(app.downloads.attempts.size() == before, id == "decline");
    QCOMPARE(readGame("mods/alpha-old.jar"), original);
    QCOMPARE(readGame("zml/mods.json"), index);
    QVERIFY(!app.game.exists("mods/alpha-new.jar") &&
            !app.game.exists("mods/lib.jar") &&
            !app.game.exists("zml/last-mod-update.json"));
    QVERIFY(changed.isEmpty());
  }
  QCOMPARE(readGame("mods/alpha-new.jar"),
           data.downloads.payloads.value(url(next)));
  QCOMPARE(readGame("mods/lib.jar"), data.downloads.payloads.value(url(lib)));
  QVERIFY(!app.game.exists("mods/alpha-old.jar") &&
          !app.game.exists("mods/optional.jar"));
  const auto checked = api.queries.size();
  const auto fetched = app.downloads.attempts.size();
  ask("mod_impact", "receipt", {{"action", "undo_preview"}});
  QTRY_VERIFY(ui.card());
  QVERIFY(ui.respond(true));
  QTRY_VERIFY(ui.sessions->isEnabled());
  const auto ref = output(server, "receipt")["undoRef"].toString();
  QCOMPARE(ref.size(), 24);
  ask("undo_mod_update", "undo", {{"undoRef", ref}});
  QTRY_VERIFY(ui.card());
  QVERIFY(ui.respond(true));
  QTRY_VERIFY_WITH_TIMEOUT(ui.sessions->isEnabled(), 15000);
  QCOMPARE(output(server, "undo")["status"].toString(), "applied");
  QCOMPARE(changed.size(), 2);
  QCOMPARE(api.queries.size(), checked);
  QCOMPARE(app.downloads.attempts.size(), fetched);
  QCOMPARE(readGame("mods/alpha-old.jar"), original);
  QVERIFY(!app.game.exists("mods/alpha-new.jar") &&
          !app.game.exists("mods/lib.jar"));
  QCOMPARE(readGame("saves/World/level.dat"), "my-world");
  QCOMPARE(server.requests.size(), 12);
}

static void assistantNavigation(Scenario &app, bool english) {
  using namespace zml::agent;
  app.context.OnlineProfiles.clear();
  QVERIFY(app.seed() && app.open());
  auto *chat = app.window->findChild<ChatPage *>();
  QVERIFY(chat && app.visit(chat));
  AssistantUi ui{chat};
  QVERIFY(ui.ready());
  Server model;
  QVERIFY(model.listen(QHostAddress::LocalHost));
  auto &settings = app.context.assistantSettings();
  QTRY_COMPARE(settings.state(), AssistantSettings::State::Ready);
  QVERIFY(settings.apply({model.model(), false, 10}, true));
  QVERIFY(!chat->findChild<QToolButton *>("assistantScenarios"));
  QVERIFY(ui.input->toPlainText().isEmpty());
  ui.input->setPlainText("draft");
  QVERIFY(model.requests.isEmpty());
  ui.input->clear();
  const auto light = QApplication::palette();
  const auto restore = qScopeGuard([&] { QApplication::setPalette(light); });
  auto *outer = qobject_cast<QScrollArea *>(app.window->layout()->itemAt(1)->widget());
  QVERIFY(outer);
  app.window->resize(720, 480);
  const auto suffix = english ? QString("en") : QString("zh");
  const auto checkLayout = [&](const QString &theme) {
    QCoreApplication::processEvents();
    auto *categories = chat->findChild<QToolButton *>("approvalCategories");
    QVERIFY(categories && categories->isVisible());
    QTRY_COMPARE(categories->text(), english ? "Approvals" : "审批");
    QCOMPARE(ui.fresh->text(), english ? "New chat" : "新对话");
    QCOMPARE(ui.fresh->accessibleName(), english ? "New conversation" : "新对话");
    QTRY_COMPARE(outer->horizontalScrollBar()->maximum(), 0);
    QTRY_COMPARE(ui.view->horizontalScrollBar()->maximum(), 0);
    QVERIFY(app.capture(app.window.get(), "assistant-" + theme + "-" + suffix));
    for (auto *control : QList<QWidget *>{categories, ui.sessions, ui.fresh,
                                          ui.send, ui.picker, ui.choose}) {
      QVERIFY(control->isVisible());
      const auto bounds = QRect(control->mapTo(app.window.get(), QPoint{}), control->size());
      QVERIFY2(app.window->rect().contains(bounds), qPrintable(control->objectName()));
    }
  };
  checkLayout("light");
  if (QTest::currentTestFailed()) return;
  model.replies = {batch({call("instance_info", "profile"),
                          call("instance_history", "history", {{"action", "snapshots"}}),
                          call("download_tasks", "transfers")}), answer};
  ui.ask("review my instance");
  QTRY_VERIFY(ui.card());
  QCoreApplication::processEvents();
  QVERIFY(app.capture(app.window.get(), "approval-" + suffix));
  QTRY_COMPARE(outer->horizontalScrollBar()->maximum(), 0);
  for (const auto *name : {"declineInstanceChange", "applyInstanceChange"}) {
    auto *control = ui.card()->findChild<QPushButton *>(name);
    QVERIFY(control && control->isVisible() && control->isEnabled());
    const auto bounds = QRect(control->mapTo(app.window.get(), QPoint{}), control->size());
    QVERIFY2(app.window->rect().contains(bounds), name);
  }
  QVERIFY(ui.respond(true));
  QTRY_VERIFY(ui.sessions->isEnabled());
  QCOMPARE(model.requests.size(), 2);
  auto dark = light;
  dark.setColor(QPalette::Window, QColor("#25272b"));
  dark.setColor(QPalette::Base, QColor("#191b1e"));
  dark.setColor(QPalette::Button, QColor("#25272b"));
  for (auto role : {QPalette::Text, QPalette::WindowText, QPalette::ButtonText})
    dark.setColor(role, QColor("#f1f3f7"));
  const auto sheet = app.window->styleSheet();
  QApplication::setPalette(dark);
  QTRY_VERIFY(sheet != app.window->styleSheet());
  checkLayout("dark");
  if (QTest::currentTestFailed()) return;
  const auto jump = [&](const QString &id) -> QToolButton * {
    auto *row = ui.row(id);
    return row ? row->findChild<QToolButton *>("openToolDestination") : nullptr;
  };
  for (const auto *id : {"profile", "history", "transfers"})
    QVERIFY(jump(id) && jump(id)->isVisible());
  QCOMPARE(jump("transfers")->text(), english ? "Downloads" : "下载中心");
  QCOMPARE(jump("history")->text(), english ? "View snapshots" : "查看快照");
  QCOMPARE(jump("profile")->text(), english ? "View instance" : "查看实例");
  app.window->resize(1240, 810);
  QTRY_COMPARE(ui.fresh->text(), english ? "New conversation" : "新对话");
  QCOMPARE(chat->findChild<QToolButton *>("approvalCategories")->text(),
           english ? "Automatic approvals" : "自动批准的操作");
  jump("transfers")->click();
  QTRY_VERIFY(app.center->isVisible());
  QVERIFY(app.visit(chat));
  jump("history")->click();
  auto *dialog = chat->findChild<QDialog *>("instanceLifecycleDialog");
  QVERIFY(dialog && dialog->isVisible());
  auto *tabs = dialog->findChild<QTabWidget *>("lifecycleTabs");
  QVERIFY(tabs && tabs->currentIndex() == 1);
  QTRY_VERIFY(tabs->isEnabled());
  dialog->reject();
  QTRY_VERIFY(!app.manage->hasActiveWork());
  jump("profile")->click();
  QTRY_VERIFY(app.home->isVisible());
  QVERIFY(app.home->findChild<QWidget *>("launchSettingsPage")->isVisible());
  QCOMPARE(app.home->selectedInstanceDirectory(), app.game.absolutePath());
  QVERIFY(app.visit(chat));
  const auto other = app.root.dotMinecraftDirectory.filePath("instances/Other");
  ui.picker->setCurrentIndex(ui.picker->findData(other));
  QTRY_VERIFY(!ui.row("profile"));
  model.replies = {batch({call("instance_info", "different")}), answer};
  ui.ask("open this instance");
  QTRY_VERIFY(ui.sessions->isEnabled() && jump("different"));
  for (bool yes : {false, true}) {
    jump("different")->click();
    QPointer<QMessageBox> box = chat->findChild<QMessageBox *>("assistantSwitchInstance");
    QVERIFY(box && box->isVisible() && box->text().contains(other));
    QCOMPARE(box->defaultButton(), box->button(QMessageBox::Cancel));
    QCOMPARE(app.home->selectedInstanceDirectory(), app.game.absolutePath());
    box->button(yes ? QMessageBox::Yes : QMessageBox::Cancel)->click();
    QTRY_VERIFY(!box);
    QCOMPARE(app.home->selectedInstanceDirectory(), yes ? other : app.game.absolutePath());
  }
  QVERIFY(app.visit(chat));
  ui.picker->setCurrentIndex(0);
  QTRY_VERIFY(!ui.row("different"));
  QCOMPARE(model.requests.size(), 4);
  QVERIFY(app.downloads.attempts.isEmpty() && !app.home->runSessions().activeCount());
}

static void assistantTaskResults(Scenario &app) {
  using namespace zml::agent;
  app.context.OnlineProfiles.clear();
  QVERIFY(app.seed() && app.open());
  auto *chat = app.window->findChild<ChatPage *>();
  QVERIFY(chat && app.visit(chat));
  AssistantUi ui{chat};
  Server server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  auto &settings = app.context.assistantSettings();
  QTRY_COMPARE(settings.state(), AssistantSettings::State::Ready);
  QVERIFY(settings.apply({server.model(), false, 10}, true));
  // 只替换 JVM 样本的完成时序。沿用正式实例身份、审批、工具注册和会话机制。
  auto scheduler = std::make_shared<Scheduler>();
  chat->setInstanceSource([&app, scheduler] {
    auto targets = instanceTargets(app.context, {}, {&app.home->runSessions()});
    for (auto &target : targets)
      target.jniMetrics = scheduler->sample();
    return targets;
  });
  QVERIFY(ui.ready());
  QCOMPARE(ui.picker->currentData().toString(), app.game.absolutePath());
  auto sample = [](const QString &id) {
    return call("jni_metrics_async", id, {{"seconds", 1}});
  };
  server.replies = {batch({sample("a"), sample("b"), sample("c")})};
  ui.ask("parallel samples");
  QTRY_VERIFY(ui.card());
  auto *agent = chat->findChild<Agent *>();
  QVERIFY(agent);
  QObject::connect(
      agent, &Agent::toolCallChanged, agent,
      [&server](QUuid, QString id, QString, QString state, QString task) {
        if (id != "a" || state != "submitted")
          return;
        server.replies.append(batch({call("wait", "specific", {{"id", task}}),
                                     call("yield", "others")}));
        server.replies.append(answer);
      });
  for (int i = 0; i < 3; ++i) {
    QTRY_VERIFY(ui.card());
    QVERIFY(scheduler->pending.isEmpty());
    QVERIFY(ui.respond(true));
  }
  QTRY_COMPARE(scheduler->pending.size(), 3);
  QTRY_COMPARE(ui.badge("specific"), "等待结果");
  QTRY_COMPARE(ui.badge("others"), "等待结果");
  QCOMPARE(server.requests.size(), 2);
  QCOMPARE(output(server, "a")["completed"].toBool(true), false);
  scheduler->pending.at(2).done({{"samples", 3}});
  scheduler->pending.at(1).done({{"samples", 2}});
  QTRY_COMPARE(ui.badge("others"), "成功");
  QCOMPARE(ui.badge("specific"), "等待结果");
  QCOMPARE(server.requests.size(), 2);
  scheduler->pending.first().done({{"samples", 1}});
  QTRY_VERIFY(ui.sessions->isEnabled());
  QCOMPARE(server.requests.size(), 3);
  const auto one = output(server, "specific")["results"].toArray();
  const auto two = output(server, "others")["results"].toArray();
  QCOMPARE(one.size(), 1);
  QCOMPARE(two.size(), 2);
  QCOMPARE(one.first().toObject()["call_id"].toString(), "a");
  QCOMPARE(two.first().toObject()["call_id"].toString(), "c");
  QCOMPARE(two.last().toObject()["call_id"].toString(), "b");
  QCOMPARE(two.first().toObject()["result"].toObject()["samples"].toInt(), 3);
  QCOMPARE(ui.badge("a"), "成功");
  QCOMPARE(ui.badge("specific"), "成功");

  server.replies = {batch({sample("stop"), call("yield", "late")})};
  ui.ask("stop this sample");
  QTRY_VERIFY(ui.card());
  QVERIFY(ui.respond(true));
  QTRY_COMPARE(scheduler->pending.size(), 4);
  QTRY_COMPARE(ui.badge("late"), "等待结果");
  ui.send->click();
  QVERIFY(scheduler->pending.last().token.stop_requested());
  QCOMPARE(ui.badge("stop"), "已取消");
  ui.fresh->click();
  scheduler->pending.last().done({{"samples", "late callback"}});
  server.replies = {answer};
  ui.ask("fresh question");
  QTRY_VERIFY(ui.sessions->isEnabled());
  QCOMPARE(server.requests.size(), 5);
  QVERIFY(!ui.row("stop") && !ui.row("late"));
  const auto sent = QJsonDocument(server.requests.last()).toJson();
  QVERIFY(!sent.contains("late callback") &&
          !sent.contains("parallel samples"));
  QVERIFY(!sent.contains("stop this sample") &&
          sent.contains("fresh question"));
  QVERIFY(app.downloads.attempts.isEmpty());
}
} // namespace launcher_test
