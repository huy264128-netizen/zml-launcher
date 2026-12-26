#pragma once

#include "../agent-tasks/TaskScenario.hpp"
#include "../assistant-entry/AssistantUi.hpp"
#include "Gui/DownloadTaskWidget.hpp"
#include <QCheckBox>

// 由 tests/offline/LauncherScenarios.hpp 提供真实标签页和内存下载后端。
// 从资源页提交安装，保持传输未完成，最后使用下载中心的原有确认流程取消。
namespace launcher_test {
static void assistantDownloads(Scenario &app, bool english) {
  using namespace zml::agent;
  using State = DownloadTask::State;
  app.context.OnlineProfiles.clear();
  QVERIFY(app.seed());
  QVERIFY(write(app.game.filePath("zml/config.json"),
                R"({"minecraftVersion":"1.20.4","quiltVersion":"0.28.1"})"));
  app.context.initializeInstances(app.root);
  app.context.minecraftDirs = {app.root};
  cfTest::Scene source;
  const auto payload = ResourceScenarios::demoJar();
  const auto project = MockApi::project();
  const auto file = MockApi::file("PRIVATE_resource.jar", payload, "1.20.4");
  source.api.respond = [=](const MockApi::Request &req) {
    return MockApi::curse(req, project, file);
  };
  QVERIFY(app.open());
  QVERIFY(app.visit(app.manage));
  QVERIFY(app.select(app.manage, "Solo"));
  auto *tabs = app.manage->findChild<QTabWidget *>("managementTabs");
  QVERIFY(tabs);
  tabs->setCurrentIndex(2);
  auto *go = app.button(app.manage, "downloadMods");
  QTRY_VERIFY(go->isVisible() && go->isEnabled());
  go->click();
  QTRY_VERIFY(app.resources->isVisible());
  auto *picker = app.resources->findChild<QComboBox *>("resourceSourcePicker");
  auto *list = app.resources->findChild<QListWidget *>("resourceProjects");
  auto *search = app.button(app.resources, "resourceSearch");
  auto *install = app.button(app.resources, "installResource");
  QVERIFY(picker && list && picker->findData("curseforge") >= 0);
  picker->setCurrentIndex(picker->findData("curseforge"));
  search->click();
  QTRY_COMPARE(list->count(), 1);
  list->setCurrentRow(0);
  QTRY_VERIFY(search->isEnabled() && install->isEnabled());
  install->click();
  QTRY_COMPARE(app.downloads.tasks().size(), 1);
  const auto task = app.downloads.tasks().first();
  QCOMPARE(task->category(), DownloadTask::Category::Mod);
  QCOMPARE(task->state(), State::Active);
  QVERIFY(!InstanceModLock::acquire(app.game));
  QVERIFY(!app.downloads.reserveStorageIfIdle());
  auto *widget = app.center->list()->widgetForTask(task);
  QVERIFY(widget);
  auto *sourceInfo = widget->findChild<QLabel *>("downloadTaskSource");
  const auto number =
      (english ? QString("Download #%1") : QString("下载编号 %1"))
          .arg(task->id());
  QTRY_VERIFY(sourceInfo && sourceInfo->text().contains(number));

  Server model;
  QVERIFY(model.listen(QHostAddress::LocalHost));
  auto *chat = app.window->findChild<ChatPage *>();
  QVERIFY(chat && app.visit(chat));
  AssistantUi ui{chat};
  QVERIFY(ui.ready());
  auto &settings = app.context.assistantSettings();
  QTRY_COMPARE(settings.state(), AssistantSettings::State::Ready);
  QVERIFY(settings.apply({model.model(), false, 12}, true));
  QTRY_COMPARE(ui.picker->currentData().toString(), app.game.absolutePath());
  const auto ask = [&](const QString &name, const QString &id,
                       const QJsonObject &args = QJsonObject{}) {
    model.replies = {batch({call(name, id, args)}), answer};
    if (id == "declinePause")
      ui.ask(english ? QString("Pause this mod download.")
                     : QString("先暂停这个模组的下载。"));
    else
      ui.ask(id);
  };
  const auto details = [&] {
    auto *view = ui.card()
                     ? ui.card()->findChild<QPlainTextEdit *>("changePreview")
                     : nullptr;
    return view ? view->toPlainText() : QString{};
  };
  const auto respond = [&](bool accept) {
    return ui.respond(accept) &&
           QTest::qWaitFor([&] { return ui.sessions->isEnabled(); }, 10000);
  };

  ask("download_tasks", "declineRead");
  QTRY_VERIFY(ui.card());
  QVERIFY(details().contains(english ? "raw errors" : "错误原文"));
  QVERIFY(respond(false));
  QCOMPARE(output(model, "declineRead")["status"].toString(), "declined");
  QVERIFY(!output(model, "declineRead").contains("items"));
  QSet<QString> offered;
  for (const auto &value : model.requests.first()["tools"].toArray())
    offered.insert(value.toObject()["name"].toString());
  for (auto name : {"download_tasks", "control_download", "storage_preview",
                    "manage_mod", "instance_info"})
    QVERIFY2(offered.contains(name), name);
  QVERIFY(!offered.contains("storage_reclaim"));

  ask("download_tasks", "firstRead", {{"category", "mod"}});
  QTRY_VERIFY(ui.card());
  auto *remember = ui.card()->findChild<QCheckBox *>("rememberApproval");
  QVERIFY(remember && !remember->isChecked());
  remember->click();
  QVERIFY(respond(true));
  const auto visible = output(model, "firstRead");
  QCOMPARE(visible["total"].toInt(), 1);
  const auto row = visible["items"].toArray().first().toObject();
  const auto ref = row["taskRef"].toString();
  QCOMPARE(ref.size(), 24);
  QCOMPARE(row["state"].toString(), "active");
  QCOMPARE(row["percent"].toInt(), 10);
  QCOMPARE(row["allowedActions"].toArray(), QJsonArray{"pause"});
  const QJsonObject pause{{"taskRef", ref}, {"action", "pause"}};
  const QJsonObject resume{{"taskRef", ref}, {"action", "resume"}};

  ask("control_download", "declinePause", pause);
  QTRY_VERIFY(ui.card());
  const auto pauseText = details();
  QVERIFY2(pauseText.contains(number),
           qPrintable(QString("Missing %1 in %2").arg(number, pauseText)));
  QVERIFY2(pauseText.contains(ref),
           qPrintable(QString("Missing %1 in %2").arg(ref, pauseText)));
  QVERIFY2(pauseText.contains(english ? "Mod installation" : "模组安装") &&
               pauseText.contains(english ? "at the last check" : "上次查询") &&
               pauseText.contains(english ? "locked" : "实例锁") &&
               pauseText.contains(english ? "final status" : "最终状态"),
           qPrintable(pauseText));
  QVERIFY(!pauseText.contains("PRIVATE") && !pauseText.contains("forgecdn"));
  QVERIFY(app.capture(app.window.get(), english ? "assistant-download-en"
                                                : "assistant-download-zh"));
  QVERIFY(respond(false));
  QCOMPARE(output(model, "declinePause")["status"].toString(), "declined");
  QCOMPARE(task->state(), State::Active);

  // 审批未决定时，同一任务从下载中心发生了变化。即使又恢复原状态，旧审批也不能套用。
  ask("control_download", "outdated", pause);
  QTRY_VERIFY(ui.card());
  QVERIFY(app.downloads.pauseTask(task));
  QVERIFY(app.downloads.resumeTask(task));
  QVERIFY(respond(true));
  QCOMPARE(output(model, "outdated")["status"].toString(), "failed");
  QCOMPARE(task->state(), State::Active);
  ask("download_tasks", "refresh", {{"taskRef", ref}});
  QTRY_VERIFY(ui.sessions->isEnabled());
  QCOMPARE(output(model, "refresh")["matches"].toInt(), 1);

  ask("control_download", "pause", pause);
  QTRY_VERIFY(ui.card());
  remember = ui.card()->findChild<QCheckBox *>("rememberApproval");
  QVERIFY(remember && !remember->isChecked());
  remember->click();
  QVERIFY(respond(true));
  const auto submitted = output(model, "pause");
  QCOMPARE(submitted["status"].toString(), "submitted");
  QVERIFY(submitted["requestSubmitted"].toBool());
  QVERIFY(!submitted["completed"].toBool(true));
  QCOMPARE(task->state(), State::Paused);
  QVERIFY(!InstanceModLock::acquire(app.game));
  QVERIFY(!app.downloads.reserveStorageIfIdle());
  auto *receipt = chat->findChild<QLabel *>("instanceActionResult");
  QVERIFY(receipt && receipt->isVisible());
  QVERIFY(
      receipt->text().contains(english ? "Pause requested" : "已提交暂停请求"));

  ask("storage_preview", "busy");
  QTRY_VERIFY(ui.card());
  QVERIFY(details().contains(english ? "file deletion" : "不删除文件"));
  QVERIFY(respond(true));
  const auto busy = output(model, "busy");
  QVERIFY(busy["busy"].toBool());
  QVERIFY(busy["previewOnly"].toBool());
  QVERIFY(!busy["estimateAvailable"].toBool(true));
  QCOMPARE(busy["matches"].toInt(-1), 0);
  QVERIFY(!InstanceModLock::acquire(app.game));
  ask("download_tasks", "paused");
  QTRY_VERIFY(ui.sessions->isEnabled());
  QCOMPARE(output(model, "paused")["items"]
               .toArray()
               .first()
               .toObject()["state"]
               .toString(),
           "paused");
  ask("control_download", "resume", resume);
  QTRY_VERIFY(ui.card());
  QVERIFY(!receipt->isVisible());
  QVERIFY(details().contains(english ? "network" : "联网"));
  QVERIFY(respond(true));
  QCOMPARE(output(model, "resume")["status"].toString(), "submitted");
  QVERIFY(receipt->isVisible());
  QVERIFY(receipt->text().contains(english ? "Resume requested"
                                           : "已提交继续下载请求"));
  QCOMPARE(task->state(), State::Active);
  QVERIFY(!InstanceModLock::acquire(app.game));
  QCOMPARE(app.downloads.attempts.size(), 1);
  for (const auto &request : std::as_const(model.requests)) {
    const auto data = QJsonDocument(request).toJson();
    QVERIFY(!data.contains("PRIVATE") && !data.contains("mock-token") &&
            !data.contains("forgecdn.net") &&
            !data.contains(app.game.absolutePath().toUtf8()));
  }
  QVERIFY(app.visit(app.center));
  app.button(app.center, "downloadCancelAll")->click();
  auto *box =
      app.center->findChild<QMessageBox *>("downloadCancelAllConfirmation");
  QVERIFY(box);
  box->button(QMessageBox::Yes)->click();
  QTRY_COMPARE(task->state(), State::Removed);
  QTRY_VERIFY(!app.resources->hasActiveWork());
  QTRY_VERIFY(InstanceModLock::acquire(app.game));
  QVERIFY(app.downloads.reserveStorageIfIdle());
  QVERIFY(!app.game.exists("mods/PRIVATE_resource.jar"));
}
} // namespace launcher_test
