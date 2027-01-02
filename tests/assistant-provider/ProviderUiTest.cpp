#include "ProviderUiTest.hpp"
#include "Agent/AssistantSettings.hpp"
#include "AppContext/AppContext.hpp"
#include "Gui/AssistantSettingsSection.hpp"
#include "Gui/ChatPage.hpp"
#include "Gui/MainWindow.hpp"
#include "Gui/TabManager.hpp"
#include "Gui/TopBar.hpp"
#include "ProviderServer.hpp"
#include "ProviderTestHome.hpp"
#include <QSignalSpy>
#include <QTest>
#include <QTranslator>

using namespace zml::agent;
namespace {
using QKeychain::fixture;
const QByteArray reply =
    R"({"choices":[{"finish_reason":"stop","message":{"role":"assistant","content":"mock-ok"}}]})";

QDir isolated(const QTemporaryDir &temp) {
  if (!temp.isValid())
    qFatal("Temporary directory unavailable");
  return QDir(temp.path());
}

QByteArray bytes(const QString &path) {
  QFile file(path);
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

bool write(const QString &path, const QJsonArray &array) {
  QFile file(path);
  const auto payload = QJsonDocument(array).toJson();
  return file.open(QIODevice::WriteOnly) &&
         file.write(payload) == payload.size();
}

template <class T> T *control(QWidget *parent, const char *id = nullptr) {
  auto *result = parent->findChild<T *>(QString::fromLatin1(id));
  if (!result)
    qFatal("Expected control missing: %s",
           id ? id : T::staticMetaObject.className());
  return result;
}

bool decide(QWidget *page, bool accept = true) {
  for (auto *box : page->findChildren<QMessageBox *>()) {
    if (!box->isVisible())
      continue;
    if (box->defaultButton() != box->button(QMessageBox::Cancel) ||
        box->textFormat() != Qt::PlainText || box->text().contains("mock-key"))
      return false;
    if (!accept) {
      box->button(QMessageBox::Cancel)->click();
      return true;
    }
    for (auto *button : box->buttons()) {
      const auto role = box->buttonRole(button);
      if (role == QMessageBox::AcceptRole ||
          role == QMessageBox::DestructiveRole) {
        button->click();
        return true;
      }
    }
  }
  return false;
}

bool click(QWidget *page, const char *id, bool approve = true) {
  auto *button = control<QPushButton>(page, id);
  if (!button->isEnabled())
    return false;
  button->click();
  return decide(page, approve);
}

void fill(QWidget *page, const Model &model) {
  auto *protocol = control<QComboBox>(page, "assistantProtocol");
  protocol->setCurrentIndex(protocol->findData(int(model.protocol)));
  control<QLineEdit>(page, "assistantBaseUrl")
      ->setText(model.baseUrl.toString());
  control<QLineEdit>(page, "assistantModelId")->setText(model.name);
  control<QLineEdit>(page, "assistantApiKey")
      ->setText(QString::fromUtf8(model.apiKey));
  control<QCheckBox>(page, "assistantStream")->setChecked(false);
}
} // namespace

void ProviderUiTest::init() { fixture = {}; }

void ProviderUiTest::presetAndProbe() {
  QTemporaryDir temp;
  AppContext context(isolated(temp));
  SettingsPage page;
  QVERIFY(page.registerPage(
      makeAssistantSettingsPage(context, [] { return true; })));
  page.resize(720, 480);
  page.show();
  QVERIFY(page.selectPage("assistant"));
  ProviderServer server;
  auto *protocol = control<QComboBox>(&page, "assistantProtocol");
  auto *preset = control<QComboBox>(&page, "assistantChatPreset");
  auto *effort = control<QComboBox>(&page, "assistantReasoningEffort");
  auto *key = control<QLineEdit>(&page, "assistantApiKey");
  auto *url = control<QLineEdit>(&page, "assistantBaseUrl");
  auto *name = control<QLineEdit>(&page, "assistantModelId");
  auto *probe = control<QPushButton>(&page, "testAssistantConnection");
  auto *window = control<QSpinBox>(&page, "assistantContextWindow");
  auto *reserve = control<QSpinBox>(&page, "assistantOutputReserve");
  auto *rounds = control<QSpinBox>(&page, "assistantMaxToolRounds");
  QVERIFY(!preset->isVisible());
  protocol->setCurrentIndex(protocol->findData(int(Protocol::ChatCompletions)));
  QVERIFY(preset->isVisible());
  QCOMPARE(preset->currentText(), "OpenAI");
  // Select a preset without any credential. HTTP tests below target loopback.
  preset->setCurrentIndex(preset->findText("DeepSeek"));
  QCOMPARE(url->text(), "https://api.deepseek.com");
  QCOMPARE(name->text(), Model::chatPresets().last().suggestedModel);
  QVERIFY(effort->findData("max") >= 0 && effort->findData("medium") < 0);
  QVERIFY(key->text().isEmpty() && !probe->isEnabled());
  fill(&page, server.model());
  effort->setCurrentIndex(effort->findData("medium"));
  QCOMPARE(preset->currentIndex(), -1);
  QVERIFY(probe->isEnabled());
  control<QToolButton>(&page, "assistantAdvanced")->click();
  QVERIFY(window->isVisible());
  QCOMPARE(window->value(), 65536);
  QCOMPARE(reserve->value(), 0);
  QCOMPARE(rounds->value(), 8);
  window->setValue(2048);
  reserve->setValue(2048);
  QVERIFY(!probe->isEnabled());
  QVERIFY(!control<QPushButton>(&page, "saveAssistantSettings")->isEnabled());
  reserve->setValue(256);
  QVERIFY(probe->isEnabled());
  QVERIFY(click(&page, "testAssistantConnection", false));
  QVERIFY(server.requests.isEmpty());
  server.replies = {{reply}};
  QVERIFY(click(&page, "testAssistantConnection"));
  auto *status = control<QLabel>(&page, "assistantSettingsStatus");
  QTRY_VERIFY(status->text().contains("成功"));
  QCOMPARE(server.requests.size(), 1);
  const auto request = server.requests.first();
  QCOMPARE(request["reasoning_effort"].toString(), "medium");
  QVERIFY(!request.contains("tools"));
  QCOMPARE(request["messages"].toArray().size(), 1);
  QCOMPARE(
      request["messages"].toArray().first().toObject()["content"].toString(),
      "请只回复 OK");
  QVERIFY(server.headers.first().startsWith("post /v1/chat/completions "));
  QVERIFY(!QFile::exists(temp.filePath("assistant.json")));
  QCOMPARE(fixture.writes, 0);
  preset->setCurrentIndex(preset->findText("DeepSeek"));
  QVERIFY(key->text().isEmpty() && !key->isUndoAvailable());
  QVERIFY(!probe->isEnabled());
  auto *area = control<QScrollArea>(&page, "assistantSettingsScroll");
  QVERIFY(area);
  QTRY_COMPARE(area->horizontalScrollBar()->maximum(), 0);
}

void ProviderUiTest::catalogFeedback() {
  QTemporaryDir temp;
  AppContext context(isolated(temp));
  SettingsPage page;
  QVERIFY(page.registerPage(
      makeAssistantSettingsPage(context, [] { return true; })));
  page.show();
  QVERIFY(page.selectPage("assistant"));
  ProviderServer server;
  server.catalog = {R"({"data":[{"id":"not-api","supported_in_api":false}]})"};
  fill(&page, server.model());
  auto *hint = control<QLabel>(&page, "assistantModelFetchHint");
  auto *key = control<QLineEdit>(&page, "assistantApiKey");
  auto *models = control<QComboBox>(&page, "assistantModelCombo");
  QTRY_VERIFY_WITH_TIMEOUT(hint->text().contains("未列出兼容模型"), 3000);
  QCOMPARE(models->count(), 0);
  QCOMPARE(models->currentText(), "mock-model");
  server.catalog = {R"({"error":{"message":"mock-secret"}})", 404};
  key->setText("mock-key-B");
  QTRY_VERIFY_WITH_TIMEOUT(hint->text().contains("模型列表不可用"), 3000);
  QVERIFY(hint->text().contains("404"));
  QVERIFY(!hint->text().contains("mock-secret"));
  QCOMPARE(models->currentText(), "mock-model");
  QVERIFY(control<QPushButton>(&page, "saveAssistantSettings")->isEnabled());
  server.catalog = {R"({"data":[{"id":"a"},{"id":"b"}]})"};
  key->setText("mock-key-C");
  QTRY_COMPARE_WITH_TIMEOUT(models->count(), 2, 3000);
  QCOMPARE(models->currentText(), "mock-model");
  QCOMPARE(server.catalogHeaders.size(), 3);
  QVERIFY(server.requests.isEmpty());
  QCOMPARE(fixture.writes, 0);
}

void ProviderUiTest::switchThroughSettingsAndChat_data() {
  QTest::addColumn<bool>("translated");
  QTest::newRow("default") << false;
#ifdef ZML_PROVIDER_TEST_QM
  QTest::newRow("english") << true;
#endif
}

void ProviderUiTest::switchThroughSettingsAndChat() {
  QFETCH(bool, translated);
#ifdef ZML_PROVIDER_TEST_QM
  QTranslator english;
  if (translated) {
    QVERIFY(english.load(QStringLiteral(ZML_PROVIDER_TEST_QM)));
    QVERIFY(qApp->installTranslator(&english));
  }
#endif
  QTemporaryDir temp;
  AppContext context(isolated(temp));
  auto &settings = context.assistantSettings();
  TabManager tabs;
  auto *chat = new ChatPage(settings);
  auto *page = new SettingsPage;
  QVERIFY(page->registerPage(
      makeAssistantSettingsPage(context, [] { return true; })));
  tabs.createTab("助手", chat);
  tabs.createTab("设置", page);
  chat->setSettingsHandler([&] {
    if (!page->selectPage("assistant"))
      return false;
    tabs.selectTab(page);
    return true;
  });
  MainWindow window(tabs);
  window.resize(960, 720);
  window.show();
  auto *choose = control<QPushButton>(chat, "chooseModel");
  auto *effort = control<QComboBox>(chat, "chatReasoningEffort");
  auto *input = control<QPlainTextEdit>(chat);
  auto *send = control<QPushButton>(chat, "send");
  QTRY_VERIFY(chat->isVisible());
  QVERIFY(!effort->isEnabled());
  choose->click();
  QTRY_VERIFY(page->isVisible());
  ProviderServer first, second;
  auto a = first.model(), b = second.model();
  a.name = "long-model-identifier-for-narrow-windows";
  b.name = "model-B";
  a.apiKey = "mock-key-a";
  b.apiKey = "mock-key-b";
  fill(page, a);
  auto *defaultEffort = control<QComboBox>(page, "assistantReasoningEffort");
  defaultEffort->setCurrentIndex(defaultEffort->findData("medium"));
  control<QSpinBox>(page, "assistantContextWindow")->setValue(8096);
  control<QSpinBox>(page, "assistantOutputReserve")->setValue(256);
  control<QSpinBox>(page, "assistantMaxToolRounds")->setValue(2);
  control<QPushButton>(page, "saveAssistantSettings")->click();
  QTRY_VERIFY(!settings.busy());
  QCOMPARE(settings.current().model, a);
  QCOMPARE(settings.current().reasoningEffort, "medium");
  const auto firstId = settings.activeProfileId();
  QVERIFY(!firstId.isNull());
  auto *profiles = control<QComboBox>(page, "assistantProfiles");
  QCOMPARE(profiles->count(), 1);
  if (translated)
    QVERIFY(control<QPushButton>(page, "addAssistantProfile")
                ->text()
                .contains("Save as", Qt::CaseInsensitive));
  tabs.selectTab(chat);
  QTRY_VERIFY(effort->isVisible() && effort->isEnabled());
  QCOMPARE(effort->currentData().toString(), "medium");
  if (translated)
    QCOMPARE(effort->accessibleName(), "Reasoning effort");
  window.resize(720, 480);
  QCoreApplication::processEvents();
  for (auto *control : QList<QWidget *>{choose, effort, send})
    QTRY_VERIFY(window.rect().contains(
        QRect(control->mapTo(&window, QPoint{}), control->size())));
  if (qEnvironmentVariableIsSet("ZML_ASSISTANT_PREVIEW"))
    QVERIFY(window.grab().save(translated ? "reasoning-en.png"
                                          : "reasoning-zh.png"));
  window.resize(960, 720);
  first.replies = {{reply}};
  input->setPlainText("first-only");
  QTest::keyClick(input, Qt::Key_Return);
  QTRY_COMPARE(first.requests.size(), 1);
  QTRY_VERIFY(choose->isEnabled());
  QCOMPARE(first.requests.first()["reasoning_effort"].toString(), "medium");
  QVERIFY(first.headers.first().contains("authorization: bearer mock-key-a"));
  input->setPlainText("unfinished");
  effort->setCurrentIndex(effort->findData("high"));
  QCOMPARE(input->toPlainText(), "unfinished");
  QCOMPARE(settings.current().reasoningEffort, "medium");
  send->click();
  QTRY_COMPARE(first.requests.size(), 2);
  QVERIFY(!choose->isEnabled());
  QVERIFY(!effort->isEnabled());
  QCOMPARE(first.requests.last()["reasoning_effort"].toString(), "high");
  QCOMPARE(first.requests.last()["messages"].toArray().size(), 3);
  input->setPlainText("draft-B");
  tabs.selectTab(page);
  fill(page, b);
  QCOMPARE(defaultEffort->currentData().toString(), "medium");
  defaultEffort->setCurrentIndex(0);
  control<QSpinBox>(page, "assistantContextWindow")->setValue(12288);
  control<QSpinBox>(page, "assistantMaxToolRounds")->setValue(7);
  auto *mode = control<QComboBox>(page, "assistantToolMode");
  mode->setCurrentIndex(mode->findData(int(ToolMode::Automatic)));
  b.toolMode = ToolMode::Automatic;
  QVERIFY(click(page, "addAssistantProfile", false));
  QCOMPARE(settings.activeProfileId(), firstId);
  QVERIFY(click(page, "addAssistantProfile"));
  QTRY_VERIFY(!settings.busy());
  QCOMPARE(settings.current().model, b);
  QCOMPARE(settings.profiles().size(), 2);
  QCOMPARE(profiles->count(), 2);
  QCOMPARE(fixture.entries.size(), 2);
  const auto secondId = settings.activeProfileId();
  QVERIFY(!secondId.isNull() && secondId != firstId);
  QVERIFY(second.requests.isEmpty());
  tabs.selectTab(chat);
  QTRY_VERIFY(choose->isEnabled());
  QCOMPARE(input->toPlainText(), "draft-B");
  second.replies = {{reply}};
  send->click();
  QTRY_COMPARE(second.requests.size(), 1);
  QTRY_VERIFY(choose->isEnabled());
  QVERIFY(effort->currentData().toString().isEmpty());
  QVERIFY(!second.requests.first().contains("reasoning_effort"));
  const auto sent = second.requests.first()["messages"].toArray();
  QCOMPARE(sent.size(), 1);
  QCOMPARE(sent.first().toObject()["content"].toString(), "draft-B");
  QVERIFY(second.headers.first().contains("authorization: bearer mock-key-b"));
  QVERIFY(!second.headers.first().contains("mock-key-a"));
  choose->click();
  QTRY_VERIFY(page->isVisible());
  QVERIFY(profiles->isEnabled());
  window.resize(720, 480);
  auto *area = control<QScrollArea>(page, "assistantSettingsScroll");
  QVERIFY(area);
  QTRY_COMPARE(area->horizontalScrollBar()->maximum(), 0);
  profiles->setCurrentIndex(profiles->findData(firstId));
  QCOMPARE(settings.activeProfileId(), secondId);
  QCOMPARE(profiles->currentData().toUuid(), secondId);
  QVERIFY(decide(page, false));
  QCOMPARE(settings.activeProfileId(), secondId);
  profiles->setCurrentIndex(profiles->findData(firstId));
  QVERIFY(decide(page));
  QTRY_VERIFY(!settings.busy());
  QCOMPARE(settings.activeProfileId(), firstId);
  QCOMPARE(settings.current().model, a);
  QCOMPARE(settings.current().options().context.window, 8096u);
  QCOMPARE(settings.current().options().context.reserve, 256u);
  QCOMPARE(settings.current().options().maxToolRounds, 2);
  QCOMPARE(defaultEffort->currentData().toString(), "medium");
  QCOMPARE(effort->currentData().toString(), "medium");
  defaultEffort->setCurrentIndex(defaultEffort->findData("low"));
  QVERIFY(control<QPushButton>(page, "saveAssistantSettings")->isEnabled());
  control<QPushButton>(page, "discardAssistantSettings")->click();
  QCOMPARE(defaultEffort->currentData().toString(), "medium");
  QCOMPARE(fixture.writes, 2);
  QCOMPARE(first.requests.size(), 2);
  QCOMPARE(second.requests.size(), 1);
  QVERIFY(click(page, "removeAssistantProfile", false));
  QCOMPARE(fixture.entries.size(), 2);
  QVERIFY(click(page, "removeAssistantProfile"));
  QTRY_VERIFY(!settings.busy());
  QCOMPARE(settings.activeProfileId(), secondId);
  QCOMPARE(settings.current().model, b);
  QCOMPARE(settings.current().limits.maxToolRounds, 7);
  QCOMPARE(fixture.entries.size(), 1);
  QCOMPARE(fixture.deletions, 1);
  QCOMPARE(settings.profiles().size(), 1);
  QVERIFY(!settings.selectProfile(firstId));

  auto *bar = control<TopBar>(&window, "launcherBar");
  const auto pos = window.pos();
  const auto start = bar->rect().center();
  const auto end = start + QPoint(12, 8);
  QTest::mousePress(bar, Qt::LeftButton, Qt::NoModifier, start);
  QTest::mouseMove(bar, end);
  QTest::mouseRelease(bar, Qt::LeftButton, Qt::NoModifier, end);
  QVERIFY(window.pos() != pos);
  control<QToolButton>(bar, "windowMinimizeButton")->click();
  QVERIFY(window.isMinimized());
  window.showNormal();
  auto *maximize = control<QToolButton>(bar, "windowMaximizeButton");
  maximize->click();
  QVERIFY(window.isMaximized());
  maximize->click();
  QVERIFY(!window.isMaximized());
  control<QToolButton>(bar, "windowCloseButton")->click();
  QVERIFY(!window.isVisible());
}

void ProviderUiTest::instanceBudgetAndTools() {
  QTemporaryDir temp;
  auto dir = isolated(temp);
  QVERIFY(dir.mkdir("demo"));
  ProviderServer server;
  AssistantSettings settings(dir);
  settings.ensureLoaded();
  AssistantConfig config{server.model(), false};
  config.limits = {128, 32, 1};
  QVERIFY(settings.apply(config, true));
  ChatPage chat(settings);
  chat.setInstanceSource([&] {
    return QList<InstanceTarget>{{temp.filePath("demo"),
                                  "demo",
                                  "1.21",
                                  {{"name", "demo"}, {"minecraft", "1.21"}}}};
  });
  chat.show();
  auto *picker = control<QComboBox>(&chat, "chatInstance");
  auto *input = control<QPlainTextEdit>(&chat);
  auto *send = control<QPushButton>(&chat, "send");
  auto *choose = control<QPushButton>(&chat, "chooseModel");
  auto *effort = control<QComboBox>(&chat, "chatReasoningEffort");
  QCOMPARE(picker->currentIndex(), 1);
  input->setPlainText("inspect");
  send->click();
  QTRY_VERIFY(choose->isEnabled());
  QCOMPARE(input->toPlainText(), "inspect");
  QVERIFY(server.requests.isEmpty());
  config.limits.window = 65536;
  QVERIFY(settings.apply(config, true));
  input->setPlainText("Show instance information");
  server.replies = {
      {R"({"choices":[{"finish_reason":"tool_calls","message":{"role":"assistant","tool_calls":[{"type":"function","id":"demo-id","function":{"name":"instance_info","arguments":"{}"}}]}}]})"},
      {reply}};
  send->click();
  QTRY_COMPARE(server.requests.size(), 2);
  QTRY_VERIFY(choose->isEnabled());
  const auto request = server.requests.first();
  QVERIFY(!request.contains("tool_choice"));
  QSet<QString> tools;
  for (const auto &tool : request["tools"].toArray())
    tools.insert(tool.toObject()["function"].toObject()["name"].toString());
  QVERIFY(tools.contains("ask_user"));
  QVERIFY(tools.contains("instance_info"));
  QVERIFY(tools.contains("edit_config"));
  QVERIFY(tools.contains("read_config"));
  QVERIFY(!server.requests.last().contains("tool_choice"));
  const auto paired =
      server.requests.last()["messages"].toArray().last().toObject();
  QCOMPARE(paired["role"].toString(), "tool");
  QCOMPARE(paired["tool_call_id"].toString(), "demo-id");
  QVERIFY(paired["content"].toString().contains("1.21"));
  QVERIFY(!QJsonDocument(server.requests.last())
               .toJson()
               .contains(temp.path().toUtf8()));

  // Changing only the default must not interrupt the conversation.
  QSignalSpy changed(&settings, &AssistantSettings::modelChanged);
  config.reasoningEffort = "medium";
  QVERIFY(settings.apply(config, true));
  QVERIFY(changed.isEmpty());
  QCOMPARE(effort->currentData().toString(), "medium");
  effort->setCurrentIndex(effort->findData("low"));
  auto *fresh = control<QPushButton>(&chat, "newConversation");
  QVERIFY(fresh->isEnabled());
  fresh->click();
  QCOMPARE(effort->currentData().toString(), "medium");

  const auto preset = Model::chatPresets().last();
  config.model.baseUrl = preset.baseUrl;
  config.model.name = preset.suggestedModel;
  config.reasoningEffort = "high";
  QVERIFY(settings.apply(config, true));
  QVERIFY(!effort->isEnabled());
  QCOMPARE(effort->currentData().toString(), "none");
  picker->setCurrentIndex(0);
  QVERIFY(effort->isEnabled());
  QCOMPARE(effort->currentData().toString(), "high");
}

void ProviderUiTest::credentialsAndRollback() {
  QTemporaryDir temp;
  const auto dir = isolated(temp);
  const auto path = temp.filePath("assistant.json");
  ProviderServer first, second;
  AssistantSettings settings(dir);
  settings.ensureLoaded();
  AssistantConfig a{first.model(), true, 31, {8192, 768, 4}};
  AssistantConfig b{second.model(), false, 19, {16384, 2048, 12}};
  b.model.toolMode = ToolMode::Automatic;
  b.reasoningEffort = "high";
  b.model.apiKey = "mock-key-B";
  QSignalSpy saved(&settings, &AssistantSettings::saveFinished);
  QVERIFY(settings.apply(a));
  QTRY_COMPARE(saved.size(), 1);
  const auto firstId = settings.activeProfileId();
  const auto original = bytes(path);
  fixture.failWrite = true;
  QVERIFY(settings.addProfile(b));
  QTRY_COMPARE(saved.size(), 2);
  QVERIFY(!saved.last().first().toString().isEmpty());
  QCOMPARE(settings.activeProfileId(), firstId);
  QCOMPARE(fixture.entries.size(), 1);
  QCOMPARE(bytes(path), original);
  fixture.failWrite = false;
  QVERIFY(settings.addProfile(b));
  QTRY_COMPARE(saved.size(), 3);
  const auto secondId = settings.activeProfileId();
  const auto data = bytes(path);
  QVERIFY(!data.contains("mock-key") && !data.contains("apiKey") &&
          !data.contains("refresh_token"));
  auto metadata = QJsonDocument::fromJson(data).array();
  QCOMPARE(metadata.size(), 2);
  auto secondRecord = metadata.first().toObject();
  QCOMPARE(secondRecord["protocol"].toString(), "chat-completions");
  QCOMPARE(secondRecord["reasoningEffort"].toString(), "high");
  QVERIFY(secondRecord["keyRef"] != metadata.last().toObject()["keyRef"]);
  QVERIFY(secondRecord["uuid"] != metadata.last().toObject()["uuid"]);
  AssistantSettings restored(dir);
  restored.ensureLoaded();
  QTRY_VERIFY(!restored.busy());
  QVERIFY(restored.configured());
  QCOMPARE(restored.current().model, b.model);
  QCOMPARE(restored.current().limits, b.limits);
  QCOMPARE(restored.current().reasoningEffort, "high");
  QCOMPARE(restored.activeProfileId(), secondId);
  QVERIFY(restored.selectProfile(firstId));
  QTRY_VERIFY(!restored.busy());
  QCOMPARE(restored.current().model, a.model);
  QCOMPARE(restored.current().limits, a.limits);
  QVERIFY(restored.current().reasoningEffort.isEmpty());
  const auto ordered = bytes(path);
  const auto writes = fixture.writes;
  QVERIFY(restored.apply(b, true));
  QVERIFY(restored.temporary());
  QCOMPARE(bytes(path), ordered);
  QCOMPARE(fixture.writes, writes);
  QCOMPARE(restored.profiles().size(), 2);
  for (const auto field : {"baseUrl", "protocol"}) {
    auto tampered = secondRecord;
    tampered[field] =
        QString(field) == "baseUrl" ? a.model.baseUrl.toString() : "responses";
    QVERIFY(write(path, QJsonArray{tampered, metadata.last()}));
    restored.reload();
    QTRY_VERIFY(!restored.busy());
    QVERIFY(!restored.configured());
    QVERIFY(restored.missingKey());
    QVERIFY(restored.current().model.apiKey.isEmpty());
    QVERIFY(restored.selectProfile(firstId));
    QTRY_VERIFY(!restored.busy());
    QCOMPARE(restored.current().model.apiKey, a.model.apiKey);
  }
  QVERIFY(write(path, metadata));
  restored.reload();
  QTRY_VERIFY(!restored.busy());
  QCOMPARE(restored.current().model, b.model);
  QVERIFY(restored.clear());
  QTRY_VERIFY(!restored.busy());
  QVERIFY(fixture.entries.isEmpty());
  QVERIFY(!restored.configured());
  QVERIFY(QJsonDocument::fromJson(bytes(path)).array().isEmpty());
}

void ProviderUiTest::profileIdentity() {
  QTemporaryDir temp;
  ProviderServer server;
  AssistantSettings settings(isolated(temp));
  settings.ensureLoaded();
  AssistantConfig config{server.model(), false};
  QVERIFY(settings.apply(config));
  QTRY_VERIFY(!settings.busy());
  const auto first = settings.activeProfileId();
  QSignalSpy changed(&settings, &AssistantSettings::modelChanged);
  config.limits.window = 4096;
  QVERIFY(settings.addProfile(config));
  QTRY_VERIFY(!settings.busy());
  const auto second = settings.activeProfileId();
  QVERIFY(first != second && !first.isNull() && !second.isNull());
  QCOMPARE(changed.size(), 1);
  QCOMPARE(fixture.entries.size(), 2);
  QVERIFY(settings.selectProfile(first));
  QTRY_VERIFY(!settings.busy());
  QCOMPARE(changed.size(), 2);
  QCOMPARE(settings.current().limits.window, 65536);
  // Editing only the budget in the current profile preserves the active chat.
  config.limits.window = 8192;
  QVERIFY(settings.apply(config));
  QTRY_VERIFY(!settings.busy());
  QCOMPARE(changed.size(), 2);
  QCOMPARE(settings.activeProfileId(), first);
  // Returning from a temporary profile is also an explicit profile change.
  QVERIFY(settings.apply(config, true));
  QVERIFY(settings.activeProfileId().isNull());
  const auto previous = changed.size();
  QVERIFY(settings.selectProfile(second));
  QTRY_VERIFY(!settings.busy());
  QCOMPARE(changed.size(), previous + 1);
  QCOMPARE(settings.current().limits.window, 4096);
  QCOMPARE(fixture.writes, 2);
  QVERIFY(settings.removeCurrentProfile());
  QTRY_VERIFY(!settings.busy());
  QCOMPARE(settings.activeProfileId(), first);
  QCOMPARE(fixture.entries.size(), 1);
  settings.reload();
  QTRY_VERIFY(!settings.busy());
  QCOMPARE(settings.current().model, config.model);
  QCOMPARE(settings.current().limits.window, 8192);
  QVERIFY(server.requests.isEmpty());
}

void ProviderUiTest::legacyAndMalformedRecords() {
  QTemporaryDir temp;
  const auto dir = isolated(temp);
  const auto path = temp.filePath("assistant.json");
  ProviderServer server;
  const QJsonObject legacy{
      {"uuid", QUuid::createUuid().toString(QUuid::WithoutBraces)},
      {"protocol", "responses"},
      {"baseUrl", server.model().baseUrl.toString()},
      {"modelId", "legacy"},
      {"stream", false},
      {"timeoutSeconds", 45},
      {"keyRef", "none"}};
  QVERIFY(write(path, {legacy}));
  AssistantSettings settings(dir);
  settings.ensureLoaded();
  QVERIFY(settings.configured());
  QCOMPARE(settings.current().limits, ProviderOptions{});
  QCOMPARE(settings.current().model.toolMode, ToolMode::Named);
  QVERIFY(settings.current().reasoningEffort.isEmpty());
  QCOMPARE(settings.current().timeoutSeconds, 45);
  for (const auto &field : {"protocol", "contextWindow", "outputReserve",
                            "maxToolRounds", "toolMode", "reasoningEffort"}) {
    auto broken = legacy;
    broken["uuid"] = QUuid::createUuid().toString(QUuid::WithoutBraces);
    broken[field] = QString(field) == "reasoningEffort" ? QJsonValue("invalid")
                                                        : QJsonValue(-1);
    QVERIFY(write(path, {legacy, broken}));
    const auto before = bytes(path);
    settings.reload();
    QCOMPARE(settings.state(), AssistantSettings::State::LoadError);
    QVERIFY(!settings.configured());
    QVERIFY(!settings.apply({server.model()}));
    QCOMPARE(bytes(path), before);
  }
  QVERIFY(write(path, {legacy, legacy}));
  settings.reload();
  QCOMPARE(settings.state(), AssistantSettings::State::LoadError);
  QVERIFY(!settings.configured());
  QCOMPARE(fixture.writes, 0);
}

int main(int argc, char **argv) {
  qputenv("QT_QPA_PLATFORM", "offscreen");
  qputenv("QT_QPA_PLATFORMTHEME", "");
  qputenv("QT_STYLE_OVERRIDE", "Fusion");
  qputenv("QT_IM_MODULE", "compose");
  qputenv("QT_IM_MODULES", "compose");
  return runProviderTests<QApplication, ProviderUiTest>(argc, argv);
}
