#include "Download/AriaManager.hpp"
#include "Download/InstanceTaskObserver_p.hpp"
#include "Gui/DownloadCenterWidget.hpp"
#include "Gui/DownloadListWidget.hpp"
#include "Gui/DownloadTaskWidget.hpp"
#include "Gui/SettingsPage.hpp"
#include "agent-tasks/TaskScenario.hpp"
#include "assistant-entry/AssistantUi.hpp"
#include "assistant-provider/ProviderServer.hpp"
#include "download/Fixtures.hpp"
#include <QCheckBox>
#include <QDir>
#include <QLineEdit>
#include <QTabBar>
#include <QToolButton>
#include <qt6keychain/keychain.h>

using namespace launcher_test;

namespace {
QJsonObject output(const ProviderServer &server, const QString &id) {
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

// 专属测试在 main() 创建首个下载观察器时记录它的父对象，无生产测试钩子。
class ManagerProbe final : public QObject {
public:
  using QObject::QObject;
  QPointer<AriaManager> found;
  bool eventFilter(QObject *object, QEvent *event) override {
    if (!found && event->type() == QEvent::ChildAdded) {
      if (auto *manager = qobject_cast<AriaManager *>(object))
        found = manager;
    }
    return false;
  }
};
} // namespace

class DownloadEntryTest final : public QObject {
  Q_OBJECT
public:
  QPointer<AriaManager> manager;
private slots:
  void launcher() {
    const bool english = qEnvironmentVariable("ZML_TEST_LANG") == "en";
    const auto home = qEnvironmentVariable("ZML_TEST_HOME");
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
    const auto instance = ui.picker->findData(home + "/game/instances/Solo");
    QVERIFY(instance > 0);
    ui.picker->setCurrentIndex(instance);
    QCOMPARE(ui.picker->currentData().toString(),
             home + "/game/instances/Solo");
    ui.choose->click();
    QTRY_VERIFY(settings->isVisible() &&
                settings->currentPageKey() == "assistant");
    auto *url = settings->findChild<QLineEdit *>("assistantBaseUrl");
    auto *stream = settings->findChild<QCheckBox *>("assistantStream");
    auto *models = settings->findChild<QComboBox *>("assistantModelCombo");
    auto *save = settings->findChild<QPushButton *>("saveAssistantSettings");
    QVERIFY(url && stream && models && save);
    // 设置页自动刷新模型目录时，GET 请求不得取走 POST 的工具响应。
    ProviderServer server;
    server.catalog = {QByteArrayLiteral(
        R"({"data":[{"id":"fallback"},{"id":"transfer-fixture"}]})")};
    url->setText(QString("http://127.0.0.1:%1/v1").arg(server.serverPort()));
    stream->setChecked(false);
    QTRY_COMPARE(models->count(), 2);
    models->setCurrentIndex(models->findText("transfer-fixture"));
    QVERIFY(save->isEnabled());
    save->click();
    QVERIFY(confirmProfile(settings, true));
    QTRY_COMPARE(ui.choose->text(), "transfer-fixture  ▾");
    open();
    QTRY_VERIFY(page->isVisible());

    const auto preview = [&] {
      auto *edit = ui.card()
                       ? ui.card()->findChild<QPlainTextEdit *>("changePreview")
                       : nullptr;
      return edit ? edit->toPlainText() : QString{};
    };

    using State = DownloadTask::State;
    using Category = DownloadTask::Category;
    QVERIFY(manager && !AriaInstaller::executablePath().isEmpty());
    auto *center = window->findChild<DownloadCenterWidget *>();
    QVERIFY(center && center->list());
    const auto ask = [&](const QString &tool, const QString &id,
                         const QJsonObject &args = QJsonObject{}) {
      server.replies = {{batch({call(tool, id, args)})}, {answer}};
      if (id == "declineStorage")
        ui.ask(
            english
                ? QString("How much shared storage could I reclaim? Keep all "
                          "files.")
                : QString("帮我看看共享存储能清理多少空间，先保留所有文件。"));
      else if (id == "declineRetry")
        ui.ask(english ? QString("Retry the failed resource download.")
                       : QString("帮我重试刚才失败的资源下载。"));
      else
        ui.ask(id);
    };
    const auto wait = [&] {
      return QTest::qWaitFor(
          [&] { return ui.sessions->isEnabled() && server.replies.isEmpty(); },
          10000);
    };
    const auto accept = [&](bool approve) {
      return ui.respond(approve) && wait();
    };
    const auto capture = [&](const QString &stem) {
      const auto path = qEnvironmentVariable("ZML_INTEGRATION_SCREENSHOTS");
      return path.isEmpty() || (QDir().mkpath(path) &&
                                window->grab().save(QDir(path).filePath(
                                    stem + (english ? "-en.png" : "-zh.png"))));
    };
    const auto remember = [&] {
      auto *box = ui.card()
                      ? ui.card()->findChild<QCheckBox *>("rememberApproval")
                      : nullptr;
      if (!box || box->isChecked())
        return false;
      box->click();
      return box->isChecked();
    };

    ask("storage_preview", "declineStorage");
    QTRY_VERIFY(ui.card());
    QVERIFY(preview().contains(english ? "anonymous" : "匿名"));
    QVERIFY(capture("storage-review"));
    QVERIFY(accept(false));
    QCOMPARE(output(server, "declineStorage")["status"].toString(), "declined");
    QVERIFY(!output(server, "declineStorage").contains("usage"));
    ask("storage_preview", "size", {{"kind", "library"}});
    QTRY_VERIFY(ui.card());
    QVERIFY(accept(true));
    const auto space = output(server, "size");
    QVERIFY(space["estimateAvailable"].toBool());
    QVERIFY(space["previewOnly"].toBool());
    QVERIFY(!space["changed"].toBool(true));
    QCOMPARE(space["matches"].toInt(), 1);
    QCOMPARE(
        space["items"].toArray().first().toObject()["logicalBytes"].toInt(),
        17);
    QCOMPARE(
        space["byKind"].toObject()["library"].toObject()["referenced"].toInt(),
        1);

    // 这里仅注入一个本机回环请求。管理器、aria2c、助手、下载中心均为启动器的真实对象。
    HttpFixture http;
    QVERIFY(http.listen(QHostAddress::LocalHost));
    const QDir game(home + "/game/instances/Solo");
    auto notify = zml::downloads::forInstance(*manager, game);
    QVERIFY(notify);
    auto task = manager->downloadFor(
        Category::Resource, {http.url("recover?key=PRIVATE_KEY")},
        home + "/tmp", "PRIVATE_target.zip", "PRIVATE_display");
    QVERIFY(task);
    notify(task);
    QVERIFY(manager->pauseTask(task));
    QCOMPARE(task->state(), State::Paused);
    const auto number =
        (english ? QString("Download #%1") : QString("下载编号 %1"))
            .arg(task->id());
    auto *widget = center->list()->widgetForTask(task);
    QVERIFY(widget);
    auto *label = widget->findChild<QLabel *>("downloadTaskSource");
    QTRY_VERIFY(label && label->text().contains(number));

    ask("download_tasks", "current");
    QTRY_VERIFY(ui.card());
    QVERIFY(preview().contains(english ? "raw errors" : "错误原文"));
    QVERIFY(remember());
    QVERIFY(accept(true));
    const auto data = output(server, "current");
    QCOMPARE(data["total"].toInt(), 1);
    const auto row = data["items"].toArray().first().toObject();
    QCOMPARE(row["state"].toString(), "paused");
    const auto ref = row["taskRef"].toString();
    QCOMPARE(ref.size(), 24);
    const QJsonObject resume{{"taskRef", ref}, {"action", "resume"}};
    const QJsonObject retry{{"taskRef", ref}, {"action", "retry"}};
    ask("control_download", "declineResume", resume);
    QTRY_VERIFY(ui.card());
    QVERIFY(preview().contains(number) && preview().contains(ref));
    QVERIFY(preview().contains(english ? "network" : "联网"));
    QVERIFY(!preview().contains("PRIVATE") && !preview().contains(home));
    QVERIFY(accept(false));
    QCOMPARE(output(server, "declineResume")["status"].toString(), "declined");
    QCOMPARE(task->state(), State::Paused);
    QVERIFY(http.requests.isEmpty());
    ask("control_download", "resume", resume);
    QTRY_VERIFY(ui.card());
    QVERIFY(accept(true));
    QCOMPARE(output(server, "resume")["status"].toString(), "submitted");
    QTRY_COMPARE_WITH_TIMEOUT(task->state(), State::Retryable, 15000);
    ask("download_tasks", "failed", {{"taskRef", ref}});
    QVERIFY(wait());
    const auto failure =
        output(server, "failed")["items"].toArray().first().toObject();
    QCOMPARE(failure["state"].toString(), "retryable");
    QCOMPARE(failure["errorKind"].toString(), "notFound");
    QCOMPARE(failure["allowedActions"].toArray(), QJsonArray{"retry"});
    QVERIFY(failure["retrySecondsLeft"].toInt() > 0);
    ask("control_download", "declineRetry", retry);
    QTRY_VERIFY(ui.card());
    auto *note = page->findChild<QLabel *>("instanceActionResult");
    QVERIFY(note && !note->isVisible());
    QVERIFY(preview().contains(english ? "time limit" : "时限"));
    QVERIFY(preview().contains(english ? "last check" : "上次查询"));
    QVERIFY(!preview().contains("%1"));
    QVERIFY(preview().contains(number));
    QVERIFY(capture("retry-review"));
    QVERIFY(accept(false));
    QCOMPARE(output(server, "declineRetry")["status"].toString(), "declined");
    QCOMPARE(task->attempt(), 1);
    http.recovered = true;
    ask("control_download", "retry", retry);
    QTRY_VERIFY(ui.card());
    QVERIFY(accept(true));
    const auto receipt = output(server, "retry");
    QCOMPARE(receipt["status"].toString(), "submitted");
    QVERIFY(receipt["requestSubmitted"].toBool());
    QVERIFY(!receipt["completed"].toBool(true));
    QVERIFY(note->isVisible());
    QVERIFY(
        note->text().contains(english ? "Retry requested" : "已提交重试请求"));
    QTRY_COMPARE_WITH_TIMEOUT(task->state(), State::Complete, 15000);
    QCOMPARE(task->attempt(), 2);
    QCOMPARE(manager->tasks().size(), 1);
    ask("download_tasks", "complete", {{"taskRef", ref}});
    QVERIFY(wait());
    const auto completed =
        output(server, "complete")["items"].toArray().first().toObject();
    QCOMPARE(completed["taskRef"].toString(), ref);
    QCOMPARE(completed["state"].toString(), "complete");
    QCOMPARE(completed["attempt"].toInt(), 2);
    QCOMPARE(completed["percent"].toInt(), 100);

    const auto slow = manager->downloadFor(Category::Game,
                                           {http.url("slow?key=PRIVATE_SLOW")},
                                           home + "/tmp", "PRIVATE_slow.bin");
    QVERIFY(slow);
    notify(slow);
    QTRY_VERIFY_WITH_TIMEOUT(
        slow->state() == State::Active && slow->completedBytes() > 0, 10000);
    ask("download_tasks", "active", {{"state", "active"}});
    QVERIFY(wait());
    const auto active =
        output(server, "active")["items"].toArray().first().toObject();
    const auto other = active["taskRef"].toString();
    QVERIFY(other.size() == 24 && other != ref);
    QVERIFY(active["receivedBytes"].toInteger() > 0);
    ask("control_download", "pause", {{"taskRef", other}, {"action", "pause"}});
    QTRY_VERIFY(ui.card());
    QVERIFY(preview().contains(english ? "locked" : "实例锁"));
    QVERIFY(accept(true));
    QCOMPARE(output(server, "pause")["status"].toString(), "submitted");
    QTRY_COMPARE_WITH_TIMEOUT(slow->state(), State::Paused, 10000);
    QVERIFY(!manager->reserveStorageIfIdle());
    ask("download_tasks", "paused", {{"taskRef", other}});
    QVERIFY(wait());
    QCOMPARE(output(server, "paused")["items"]
                 .toArray()
                 .first()
                 .toObject()["state"]
                 .toString(),
             "paused");
    ask("control_download", "continue",
        {{"taskRef", other}, {"action", "resume"}});
    QTRY_VERIFY(ui.card());
    QVERIFY(accept(true));
    QTRY_COMPARE_WITH_TIMEOUT(slow->state(), State::Complete, 20000);
    QVERIFY(manager->reserveStorageIfIdle());

    ui.fresh->click();
    ask("download_tasks", "readAgain");
    QTRY_VERIFY(ui.card());
    QVERIFY(accept(false));
    QCOMPARE(output(server, "readAgain")["status"].toString(), "declined");
    const auto sibling = ui.picker->findData(home + "/game/instances/Sibling");
    QVERIFY(sibling > 0 && sibling != instance);
    ui.picker->setCurrentIndex(sibling);
    ask("download_tasks", "other");
    QTRY_VERIFY(ui.card());
    QVERIFY(accept(true));
    QCOMPARE(output(server, "other")["total"].toInt(-1), 0);
    for (const auto &request : std::as_const(server.requests)) {
      const auto bytes = QJsonDocument(request).toJson();
      QVERIFY(!bytes.contains(home.toUtf8()) && !bytes.contains("PRIVATE_"));
      QVERIFY(!bytes.contains(http.url("").toUtf8()));
    }
    QCOMPARE(QKeychain::fixture.reads, 0);
    QCOMPARE(QKeychain::fixture.writes, 0);
    QVERIFY(window->close());
  }
};

// 在构造 AppContext 之前检查测试根目录，避免误用真实启动器配置。
static void runDownloadFixture() {
  const auto home = qEnvironmentVariable("ZML_TEST_HOME");
  if (home.isEmpty() || home != QDir::homePath() ||
      qEnvironmentVariable("XDG_CONFIG_HOME") != home + "/config" ||
      !QFileInfo::exists(home + "/.download-fixture"))
    qFatal("Launch this test via CTest with an isolated profile");
  auto *probe = new ManagerProbe(QCoreApplication::instance());
  QCoreApplication::instance()->installEventFilter(probe);
  QTimer::singleShot(0, QCoreApplication::instance(), [probe] {
    QCoreApplication::instance()->removeEventFilter(probe);
    QApplication::setQuitOnLastWindowClosed(false);
    DownloadEntryTest test;
    test.manager = probe->found;
    QCoreApplication::exit(QTest::qExec(&test, QStringList{"download-entry"}));
  });
}
Q_COREAPP_STARTUP_FUNCTION(runDownloadFixture)
#include "DownloadEntryTest.moc"
