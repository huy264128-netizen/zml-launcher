#include "../agent-tasks/TaskScenario.hpp"
#include "../assistant-entry/AssistantUi.hpp"
#include "../assistant-provider/ProviderServer.hpp"
#include "Gui/SettingsPage.hpp"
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

QString reference(const QJsonObject &result, const QString &key,
                  const QJsonValue &value, const QString &field) {
  for (const auto &entry : result["entries"].toArray())
    if (entry.toObject().value(key) == value)
      return entry.toObject().value(field).toString();
  return {};
}
} // namespace

class VersionEntryTest final : public QObject {
  Q_OBJECT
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
        R"({"data":[{"id":"fallback"},{"id":"version-model"}]})")};
    url->setText(QString("http://127.0.0.1:%1/v1").arg(server.serverPort()));
    stream->setChecked(false);
    QTRY_COMPARE(models->count(), 2);
    models->setCurrentIndex(models->findText("version-model"));
    QVERIFY(save->isEnabled());
    save->click();
    QVERIFY(confirmProfile(settings, true));
    QTRY_COMPARE(ui.choose->text(), "version-model  ▾");
    open();
    QTRY_VERIFY(page->isVisible());

    const auto preview = [&] {
      auto *edit = ui.card()
                       ? ui.card()->findChild<QPlainTextEdit *>("changePreview")
                       : nullptr;
      return edit ? edit->toPlainText() : QString{};
    };
    server.replies = {
        {batch({call("version_options", "java"),
                call("version_options", "local", {{"action", "installed"}}),
                call("version_options", "check", {{"action", "repair"}})})},
        {answer}};
    ui.ask("Review local Java and Minecraft versions.");
    QTRY_VERIFY(ui.sessions->isEnabled());
    QCOMPARE(output(server, "check")["missingOrInvalid"].toInt(-1), 0);
    const auto javaRef =
        reference(output(server, "java"), "major", 21, "javaRef");
    const auto versionRef =
        reference(output(server, "local"), "minecraft", "1.21.1", "versionRef");
    QVERIFY(!javaRef.isEmpty() && !versionRef.isEmpty());
    server.replies = {
        {batch({call("version_catalog", "decline", {{"loader", "fabric"}})})},
        {answer}};
    ui.ask("Review online access.");
    QTRY_VERIFY(ui.card());
    QVERIFY(preview().contains(english ? "separate approval" : "单独批准"));
    QVERIFY(ui.respond(false));
    QTRY_VERIFY(ui.sessions->isEnabled());
    QCOMPARE(output(server, "decline")["status"].toString(), "declined");

    const QJsonObject memory{
        {"action", "jvm"}, {"maximumMiB", 4096}, {"collector", "G1"}};
    server.replies = {{batch({call("manage_runtime", "memory", memory)})},
                      {batch({call("check_java", "heap")})},
                      {answer}};
    ui.ask("Set a 4096 MiB heap and use G1.");
    QTRY_VERIFY(ui.card());
    QVERIFY(preview().contains(english ? "Maximum heap size" : "最大堆内存"));
    QVERIFY(preview().contains("4096") && !preview().contains("PRIVATE_"));
    QVERIFY(ui.respond(true));
    QTRY_VERIFY(ui.sessions->isEnabled());
    QCOMPARE(
        output(server, "heap")["jvmOptions"].toObject()["maximumMiB"].toInt(),
        4096);
    QCOMPARE(ui.badge("memory"), english ? "Succeeded" : "成功");

    server.replies = {
        {batch({call("manage_runtime", "select",
                     {{"action", "select_java"}, {"javaRef", javaRef}})})},
        {batch({call("check_java", "selected")})},
        {answer}};
    ui.ask("Select the registered Java 21.");
    QTRY_VERIFY(ui.card());
    QVERIFY(preview().contains("21.0.5") && !preview().contains(home));
    QVERIFY(ui.respond(true));
    QTRY_VERIFY(ui.sessions->isEnabled());
    QCOMPARE(output(server, "select")["status"].toString(), "applied");
    QCOMPARE(output(server, "selected")["matchedMajor"].toInt(), 21);
    server.replies = {
        {batch({call("manage_version", "switch",
                     {{"action", "switch"}, {"versionRef", versionRef}})})},
        {batch({call("instance_info", "linked"),
                call("version_status", "status")})},
        {answer}};
    ui.ask("Switch this instance to Minecraft 1.21.1.");
    QTRY_VERIFY(ui.card());
    QVERIFY(preview().contains("1.20.4") && preview().contains("1.21.1"));
    QVERIFY(preview().contains(english ? "local version" : "本地版本"));
    QVERIFY(ui.respond(true));
    QTRY_VERIFY(ui.sessions->isEnabled());
    QCOMPARE(output(server, "linked")["minecraft"].toString(), "1.21.1");
    QCOMPARE(output(server, "status")["action"].toString(), "switch");
    QCOMPARE(output(server, "status")["status"].toString(), "applied");
    QVERIFY(!server.catalogHeaders.isEmpty());
    QCOMPARE(server.requests.size(), 13);
    QCOMPARE(ui.picker->currentData().toString(),
             home + "/game/instances/Solo");
    for (const auto &request : std::as_const(server.requests)) {
      const auto bytes = QJsonDocument(request).toJson();
      QVERIFY(!bytes.contains(home.toUtf8()) && !bytes.contains("PRIVATE_"));
    }
    QCOMPARE(QKeychain::fixture.reads, 0);
    QCOMPARE(QKeychain::fixture.writes, 0);
    QVERIFY(window->close());
  }
};

// 在构造 AppContext 之前检查测试根目录，避免误用真实启动器配置。
static void runVersionFixture() {
  const auto home = qEnvironmentVariable("ZML_TEST_HOME");
  if (home.isEmpty() || home != QDir::homePath() ||
      qEnvironmentVariable("XDG_CONFIG_HOME") != home + "/config" ||
      !QFileInfo::exists(home + "/.version-fixture"))
    qFatal("Launch this test via CTest with an isolated profile");
  QTimer::singleShot(0, QCoreApplication::instance(), [] {
    QApplication::setQuitOnLastWindowClosed(false);
    VersionEntryTest test;
    QCoreApplication::exit(QTest::qExec(&test, QStringList{"version-entry"}));
  });
}
Q_COREAPP_STARTUP_FUNCTION(runVersionFixture)
#include "VersionEntryTest.moc"
