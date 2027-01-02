#include "../agent-tasks/TaskScenario.hpp"
#include "../assistant-entry/AssistantUi.hpp"
#include "../resources/MockApi.hpp"
#include "GameInstance/InstanceLifecycle.hpp"
#include "Gui/SettingsPage.hpp"
#include <QCheckBox>
#include <QLineEdit>
#include <QTabBar>
#include <QToolButton>
#include <qt6keychain/keychain.h>

using namespace launcher_test;

class ResourceEntryTest final : public QObject {
  Q_OBJECT
private slots:
  void throughMain() {
    const bool english = qEnvironmentVariable("ZML_TEST_LANG") == "en";
    const QDir game(qEnvironmentVariable("ZML_TEST_HOME") +
                    "/game/instances/Solo");
    QWidget *window = nullptr;
    for (auto *widget : QApplication::topLevelWidgets())
      if (widget->isVisible() && widget->findChild<ChatPage *>())
        window = widget;
    QVERIFY(window);
    window->resize(1280, 820);
    auto *tabs = window->findChild<QTabBar *>("launcherTabs");
    auto *page = window->findChild<ChatPage *>();
    auto *settings = window->findChild<SettingsPage *>("settingsPage");
    QVERIFY(tabs && page && settings);
    int index = -1;
    for (int i = 0; i < tabs->count(); ++i)
      if (tabs->tabText(i) == (english ? "Assistant" : "助手"))
        index = i;
    QVERIFY(index >= 0);
    const auto openChat = [&] {
      QTest::mouseClick(tabs->window()->findChildren<QToolButton *>("dockButton").at(index), Qt::LeftButton);
    };
    openChat();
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
    // 设置页可随时再次请求模型列表。该请求不应消耗聊天回复。
    MockApi model;
    QList<QByteArray> replies;
    QHash<QString, QJsonObject> results;
    int posts = 0;
    model.respond = [&](const MockApi::Request &request) {
      if (request.method == "GET" && request.url.path() == "/v1/models")
        return QJsonDocument::fromJson(
            R"({"data":[{"id":"fixture"},{"id":"palette-model"}]})");
      if (request.method != "POST" || request.url.path() != "/v1/responses" ||
          request.body["model"] != "palette-model" || replies.isEmpty())
        qFatal("Unexpected local model request");
      ++posts;
      for (const auto &item : request.body["input"].toArray()) {
        const auto value = item.toObject();
        if (value["type"] == "function_call_output")
          results.insert(
              value["call_id"].toString(),
              QJsonDocument::fromJson(value["output"].toString().toUtf8())
                  .object());
      }
      return QJsonDocument::fromJson(replies.takeFirst());
    };
    QVERIFY(model.listen(QHostAddress::LocalHost));
    url->setText(QString("http://127.0.0.1:%1/v1").arg(model.serverPort()));
    stream->setChecked(false);
    QTRY_COMPARE(models->count(), 2);
    models->setCurrentIndex(models->findText("palette-model"));
    QVERIFY(save->isEnabled());
    save->click();
    QVERIFY(confirmProfile(settings, true));
    QTRY_COMPARE(ui.choose->text(), "palette-model  ▾");
    openChat();
    QTRY_VERIFY(page->isVisible());
    const auto ask = [&](const QString &tool, const QString &id,
                         const QJsonObject &args) {
      replies = {batch({call(tool, id, args)}), answer};
      ui.ask(id);
    };
    const auto details = [&] {
      auto *edit = ui.card()
                       ? ui.card()->findChild<QPlainTextEdit *>("changePreview")
                       : nullptr;
      return edit ? edit->toPlainText() : QString{};
    };
    const auto capture = [&](const QString &name) {
      const auto path = qEnvironmentVariable("ZML_INTEGRATION_SCREENSHOTS");
      return path.isEmpty() ||
             window->grab().save(QDir(path).filePath(
                 "resource-entry-" + name + (english ? "-en.png" : "-zh.png")));
    };
    ask("archive_preview", "inbox", {{"action", "inbox"}});
    QTRY_VERIFY(ui.card());
    QVERIFY(details().contains("zml/assistant-imports"));
    QVERIFY(ui.respond(true));
    QTRY_VERIFY(ui.sessions->isEnabled());
    const auto items = results.value("inbox")["items"].toArray();
    QCOMPARE(items.size(), 1);
    const auto ref = items.first().toObject()["archiveRef"].toString();
    QCOMPARE(ref.size(), 24);
    ask("manage_resource", "import",
        {{"kind", "resources"}, {"action", "import"}, {"archiveRef", ref}});
    QTRY_VERIFY(ui.card());
    QVERIFY(ui.respond(true));
    QTRY_VERIFY(ui.card() && details().contains("Palette.zip"));
    QVERIFY(details().contains(english ? "File in this instance"
                                       : "本实例待导入文件"));
    QVERIFY(details().contains("SHA-256"));
    QVERIFY(!game.exists("resourcepacks/Palette.zip"));
    QVERIFY(capture("import"));
    QVERIFY(ui.respond(true));
    QTRY_VERIFY(ui.sessions->isEnabled());
    QCOMPARE(results.value("import")["status"].toString(), "applied");
    QVERIFY(game.exists("resourcepacks/Palette.zip"));
    ask("list_resources", "worlds",
        {{"kind", "worlds"}, {"query", "Selected"}});
    QTRY_VERIFY(ui.sessions->isEnabled());
    const auto worlds = results.value("worlds")["items"].toArray();
    QCOMPARE(worlds.size(), 1);
    const auto world = worlds.first().toObject()["worldRef"].toString();
    QCOMPARE(world.size(), 24);
    ask("backup_world", "backup", {{"worldRef", world}});
    QTRY_VERIFY(ui.card());
    QVERIFY(ui.respond(true));
    QTRY_VERIFY(ui.card() && details().contains("Selected"));
    QVERIFY(details().contains(english ? "unencrypted" : "未加密"));
    QVERIFY(!details().contains("Other"));
    QVERIFY(capture("backup"));
    QVERIFY(ui.respond(true));
    QTRY_VERIFY(ui.sessions->isEnabled());
    QCOMPARE(posts, 8);
    QCOMPARE(results.value("backup")["scope"].toString(), "oneWorld");
    const auto snapshots = zml::lifecycle::snapshots(game);
    QVERIFY(snapshots && snapshots->size() == 1 &&
            snapshots->first().world == "Selected");
    for (const auto &request : model.received) {
      const auto bytes = QJsonDocument(request.body).toJson();
      QVERIFY(!bytes.contains(game.absolutePath().toUtf8()) &&
              !bytes.contains("synthetic-local-content") &&
              !bytes.contains("synthetic-world-data"));
    }
    QCOMPARE(QKeychain::fixture.reads, 0);
    QCOMPARE(QKeychain::fixture.writes, 0);
    QVERIFY(window->close());
  }
};

static void runResourceEntry() {
  const auto home = qEnvironmentVariable("ZML_TEST_HOME");
  if (home.isEmpty() || home != QDir::homePath() ||
      home + "/config" != qEnvironmentVariable("XDG_CONFIG_HOME") ||
      !QFileInfo::exists(home + "/.resource-test"))
    qFatal("Use the isolated resource entry fixture");
  QTimer::singleShot(0, QCoreApplication::instance(), [] {
    QApplication::setQuitOnLastWindowClosed(false);
    ResourceEntryTest test;
    QCoreApplication::exit(QTest::qExec(&test, QStringList{"resource-entry"}));
  });
}
Q_COREAPP_STARTUP_FUNCTION(runResourceEntry)
#include "ResourceEntryTest.moc"
