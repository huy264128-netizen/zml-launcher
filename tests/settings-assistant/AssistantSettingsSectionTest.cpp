#include "../FieldFill.hpp"
#include "Gui/AssistantSettingsSection.hpp"
#include "../agent/Server.hpp"
#include "Agent/ChatGptAuth.hpp"
#include "Agent/ModelFetcher.hpp"
#include "AppContext/AppContext.hpp"
#include "Gui/ChatPage.hpp"
#include "Gui/AssistantTranscript.hpp"
#include "Gui/MainWindow.hpp"
#include "Gui/TabManager.hpp"
#include <QNetworkProxy>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTest>
#include <QUrlQuery>

using namespace zml::agent;
namespace {
using Mode = SettingsSection::SaveMode;
using Error = SettingsSection::Error;
using Phase = AssistantSettings::State;
using QKeychain::fixture;
const QByteArray reply =
    R"({"status":"completed","output":[{"type":"message","content":[{"type":"output_text","text":"done"}]}]})";

QDir isolated(const QTemporaryDir &dir) {
  if (!dir.isValid())
    qFatal("Cannot create isolated temporary directory");
  return QDir(dir.path());
}

QByteArray readFile(const QString &path) {
  QFile file(path);
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

bool writeFile(const QString &path, const QByteArray &data) {
  QFile file(path);
  return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
}

template <class T> T *control(QObject *parent, const char *id = nullptr) {
  auto *widget = parent->findChild<T *>(QString::fromLatin1(id));
  if (!widget)
    qFatal("Missing widget %s", id ? id : T::staticMetaObject.className());
  return widget;
}

struct Form {
  AssistantSettingsSection *section;
  QComboBox *protocol = control<QComboBox>(section, "assistantProtocol");
  QLineEdit *name = control<QLineEdit>(section, "assistantModelId");
  QLineEdit *url = control<QLineEdit>(section, "assistantBaseUrl");
  QLineEdit *key = control<QLineEdit>(section, "assistantApiKey");
  QCheckBox *noKey = control<QCheckBox>(section, "assistantNoKey");
  QCheckBox *stream = control<QCheckBox>(section, "assistantStream");
  QSpinBox *timeout = control<QSpinBox>(section, "assistantTimeout");
  QPushButton *defaults = control<QPushButton>(section, "resetAssistantUrl");
  QPushButton *save = control<QPushButton>(section, "saveAssistantSettings");
  QPushButton *once = control<QPushButton>(section, "useAssistantOnce");
  QPushButton *clear = control<QPushButton>(section, "clearAssistantSettings");
  QPushButton *discard =
      control<QPushButton>(section, "discardAssistantSettings");
  QPushButton *retry = control<QPushButton>(section, "retryAssistantSettings");
  QPushButton *fallback =
      control<QPushButton>(section, "assistantSessionFallback");
  QPushButton *test = control<QPushButton>(section, "testAssistantConnection");
  QLabel *notice = control<QLabel>(section, "assistantLoadError");
  QLabel *status = control<QLabel>(section, "assistantSettingsStatus");

  void fill(const Model &model) const {
    protocol->setCurrentIndex(protocol->findData(int(model.protocol)));
    url->setText(model.baseUrl.toString());
    name->setText(model.name);
    key->setText(QString::fromUtf8(model.apiKey));
  }
};

struct Fixture {
  QTemporaryDir dir;
  AppContext context{isolated(dir)};
  AssistantSettings &service = context.assistantSettings();
  const QString path = dir.filePath("assistant.json");
  SettingsPage page;
  bool authorized = true;

  Form open() {
    if (!page.registerPage(
            makeAssistantSettingsPage(context, [this] { return authorized; })))
      qFatal("Could not register assistant settings");
    page.resize(960, 680);
    page.show();
    return {control<AssistantSettingsSection>(&page)};
  }
};

QMessageBox *question(QPushButton *action) {
  if (!action->isEnabled())
    return nullptr;
  action->click();
  for (auto *box : action->window()->findChildren<QMessageBox *>())
    if (box->isVisible())
      return box;
  return nullptr;
}

bool decide(QPushButton *action, bool approve = true) {
  auto *box = question(action);
  if (!box || box->textFormat() != Qt::PlainText ||
      box->defaultButton() != box->button(QMessageBox::Cancel))
    return false;
  if (!approve) {
    box->button(QMessageBox::Cancel)->click();
    return true;
  }
  const auto role = action->objectName() == "clearAssistantSettings"
                        ? QMessageBox::DestructiveRole
                        : QMessageBox::AcceptRole;
  for (auto *option : box->buttons())
    if (box->buttonRole(option) == role) {
      option->click();
      return true;
    }
  return false;
}

void verifyPrivate(QWidget &page, const QString &secret) {
  for (auto *widget : page.findChildren<QWidget *>()) {
    QVERIFY(!widget->toolTip().contains(secret));
    QVERIFY(!widget->accessibleName().contains(secret));
    QVERIFY(!widget->accessibleDescription().contains(secret));
    for (const auto &property : widget->dynamicPropertyNames())
      QVERIFY(
          !widget->property(property.constData()).toString().contains(secret));
    if (auto *label = qobject_cast<QLabel *>(widget))
      QVERIFY(!label->text().contains(secret));
    if (auto *edit = qobject_cast<QLineEdit *>(widget))
      QVERIFY(!edit->placeholderText().contains(secret));
  }
  auto *nav = control<QListWidget>(&page, "settingsNavigation");
  QVERIFY(!nav->currentItem()->toolTip().contains(secret));
  QVERIFY(!nav->currentItem()->text().contains(secret));
}
} // namespace

class AssistantSettingsSectionTest final : public QObject {
  Q_OBJECT
private slots:
  void init() { fixture = {}; }

  void lazyFactoryAndDraft() {
    Fixture f;
    int bindings = 0;
    auto page = makeAssistantSettingsPage(
        f.context, [] { return true; },
        [&](AssistantSettingsSection &) { ++bindings; });
    QCOMPARE(page.key, "assistant");
    QCOMPARE(page.order, 50);
    QCOMPARE(page.title, "AI 助手");
    QVERIFY(!page.icon.isNull());
    QVERIFY(f.page.registerPage(page));
    QVERIFY(!f.page.registerPage(page));
    QVERIFY(f.page.registerPage(
        {"downloads", "下载", {}, 40, [](QWidget *parent) {
           return new SettingsSection(Mode::Managed, parent);
         }}));
    QCOMPARE(f.page.pageKeys(), QStringList({"downloads", "assistant"}));
    QVERIFY(!f.page.findChild<AssistantSettingsSection *>());
    QCOMPARE(bindings, 0);
    f.page.show();
    QCOMPARE(f.service.state(), Phase::Unloaded);
    QVERIFY(f.page.selectPage("assistant"));
    Form ui{control<AssistantSettingsSection>(&f.page)};
    QCOMPARE(bindings, 1);
    QCOMPARE(ui.section->saveMode(), Mode::Managed);
    QCOMPARE(f.service.state(), Phase::Ready);
    QVERIFY(ui.section->canWrite() && !ui.section->state().dirty);
    QCOMPARE(ui.section->state().error, Error::None);
    QCOMPARE(ui.section->findChildren<QScrollArea *>().size(), 1);
    QVERIFY(!qobject_cast<QScrollArea *>(
        control<QStackedWidget>(&f.page, "settingsContent")->currentWidget()));
    QVERIFY(ui.section->findChildren<QDialog *>().isEmpty());
    QVERIFY(ui.section->findChildren<QTabBar *>().isEmpty());
    QVERIFY(control<QPushButton>(&f.page, "settingsApply")->isHidden());
    QVERIFY(control<QPushButton>(&f.page, "settingsDiscard")->isHidden());
    QCOMPARE(ui.key->echoMode(), QLineEdit::Password);
    QCOMPARE(ui.protocol->count(), 4);
    QVERIFY(ui.protocol->findData(int(Protocol::ChatCompletions)) >= 0);
    QCOMPARE(ui.timeout->minimum(), 1);
    QCOMPARE(ui.timeout->maximum(), AssistantConfig::maxTimeoutSeconds);
    QCOMPARE(ui.timeout->value(), 60);
    QVERIFY(ui.stream->isChecked());
    QVERIFY(!ui.save->isEnabled() && !ui.test->isEnabled());

    QSignalSpy writes(&f.service, &AssistantSettings::saveFinished);
    QTest::keyClicks(ui.name, "draft");
    QCOMPARE(ui.section->state().error, Error::Validation);
    QVERIFY(ui.section->state().dirty);
    QCOMPARE(f.page.pendingPageKeys(), QStringList{"assistant"});
    ui.key->setText("secret-in-draft");
    QVERIFY(ui.save->isEnabled());
    verifyPrivate(f.page, "secret-in-draft");
    f.page.refreshCurrentPage();
    QVERIFY(f.page.selectPage("downloads"));
    QVERIFY(!f.page.close());
    QCOMPARE(f.page.currentPageKey(), "assistant");
    QVERIFY(ui.key->text() == "secret-in-draft");
    QCOMPARE(ui.name->text(), "draft");
    QVERIFY(decide(ui.once, false));
    QCOMPARE(writes.count(), 0);
    ui.protocol->setCurrentIndex(1);
    QCOMPARE(ui.url->text(),
             Model::defaultBaseUrl(Protocol::Gemini).toString());
    QVERIFY(ui.name->text().isEmpty() && ui.key->text().isEmpty());
    ui.name->setText("wrong/id");
    ui.key->setText("new-key");
    QVERIFY(!ui.save->isEnabled());
    ui.name->setText("models/valid");
    QVERIFY(ui.save->isEnabled());
    ui.url->setText("http://example.invalid/v1");
    QVERIFY(ui.key->text().isEmpty() && !ui.key->isUndoAvailable());
    QVERIFY(!ui.test->isEnabled() && !ui.once->isEnabled());
    ui.defaults->click();
    QCOMPARE(ui.url->text(),
             Model::defaultBaseUrl(Protocol::Gemini).toString());
    QSignalSpy changed(ui.protocol, &QComboBox::currentIndexChanged);
    ui.discard->click();
    QCOMPARE(changed.count(), 0);
    QCOMPARE(ui.protocol->currentIndex(), 0);
    QVERIFY(f.page.pendingPageKeys().isEmpty() && f.page.close());
    QVERIFY(!QFile::exists(f.path) && !QFile::exists(f.context.launcherConfig));
    QVERIFY(f.context.requireInit && !f.context.settings.initialized);
  }

  void saveOnceRestoreAndClear() {
    Fixture f;
    auto ui = f.open();
    ChatPage chat(f.service);
    chat.show();
    auto *choose = control<QPushButton>(&chat, "chooseModel");
    auto *input = control<QPlainTextEdit>(&chat);
    auto *output = control<AssistantTranscript>(&chat);
    Server server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    auto model = server.model();
    model.apiKey = "first-private";
    ui.fill(model);
    ui.stream->setChecked(false);
    ui.timeout->setValue(23);
    QSignalSpy changes(&f.service, &AssistantSettings::modelChanged);
    QSignalSpy commits(&f.service, &AssistantSettings::saveFinished);
    QVERIFY(ui.save->isEnabled());
    ui.save->click();
    QVERIFY(!ui.section->findChild<QMessageBox *>());
    QVERIFY(ui.section->state().busy && ui.section->state().dirty);
    QVERIFY(!ui.key->isEnabled() && !ui.discard->isEnabled());
    QVERIFY(!f.page.close());
    QTRY_COMPARE(commits.count(), 1);
    QCOMPARE(changes.count(), 1);
    QVERIFY(!ui.section->state().busy && !ui.section->state().dirty);
    QVERIFY(ui.key->text().isEmpty() && !ui.key->isUndoAvailable());
    QVERIFY(ui.key->placeholderText().contains("沿用"));
    verifyPrivate(f.page, "first-private");
    QCOMPARE(fixture.writes, 1);
    QCOMPARE(fixture.entries.size(), 1);
    QVERIFY(choose->text().contains(model.name));
    QVERIFY(!f.service.temporary() && f.service.hasSavedConfig());
    const auto json = readFile(f.path);
    QVERIFY(!json.contains("first-private") && !json.contains("apiKey"));
    const auto record =
        QJsonDocument::fromJson(json).array().first().toObject();
    QCOMPARE(record["modelId"].toString(), model.name);
    QCOMPARE(record["timeoutSeconds"].toInt(), 23);
    QVERIFY(!record["stream"].toBool());
    QVERIFY(server.requests.isEmpty());

    server.replies = {reply};
    input->setPlainText("chat-fixture");
    control<QPushButton>(&chat, "send")->click();
    QTRY_VERIFY(output->toPlainText().contains("done"));
    QCOMPARE(server.requests.size(), 1);
    QVERIFY(
        server.headers.first().contains("authorization: bearer first-private"));
    input->setPlainText("unsent");
    ui.timeout->setValue(48);
    ui.url->setText(ui.url->text() + "/");
    QVERIFY(ui.key->placeholderText().contains("沿用"));
    QVERIFY(ui.save->isEnabled());
    ui.save->click();
    QCOMPARE(commits.count(), 2); // 同步保存，未触碰钥匙串。
    QCOMPARE(fixture.writes, 1);
    QCOMPARE(changes.count(), 1);
    QVERIFY(output->toPlainText().contains("chat-fixture"));
    const auto persisted = readFile(f.path);

    ui.name->setText("another-model");
    ui.key->setText("session-private");
    QVERIFY(decide(ui.once));
    QVERIFY(f.service.temporary());
    QVERIFY(f.service.current().model.apiKey == "session-private");
    QCOMPARE(commits.count(), 3);
    QCOMPARE(changes.count(), 2);
    QCOMPARE(readFile(f.path), persisted);
    QCOMPARE(fixture.writes, 1);
    QVERIFY(ui.key->text().isEmpty());
    QVERIFY(output->toPlainText().isEmpty());
    QCOMPARE(input->toPlainText(), "unsent");
    QVERIFY(choose->text().contains("another-model"));
    QVERIFY(server.requests.size() == 1);
    ui.name->setText("unconfirmed");
    QVERIFY(!ui.clear->isEnabled() && !ui.retry->isEnabled());
    ui.discard->click();
    QCOMPARE(ui.name->text(), "another-model");
    QVERIFY(f.service.temporary());
    QVERIFY(decide(ui.retry, false));
    QVERIFY(f.service.temporary());
    QVERIFY(decide(ui.retry));
    QVERIFY(!ui.section->canWrite() && !ui.key->isEnabled());
    QTRY_VERIFY(!f.service.busy());
    QCOMPARE(fixture.reads, 1);
    QVERIFY(!f.service.temporary());
    QVERIFY(f.service.current().model.apiKey == "first-private");
    QCOMPARE(ui.timeout->value(), 48);
    QCOMPARE(ui.name->text(), model.name);
    QVERIFY(ui.key->text().isEmpty());

    QVERIFY(decide(ui.clear, false));
    QVERIFY(f.service.hasSavedConfig() && fixture.deletions == 0);
    QVERIFY(decide(ui.clear));
    QVERIFY(ui.section->state().busy && !ui.section->state().dirty);
    QVERIFY(!f.page.close());
    QTRY_COMPARE(commits.count(), 4);
    QVERIFY(!f.service.configured() && !f.service.hasSavedConfig());
    QVERIFY(QJsonDocument::fromJson(readFile(f.path)).array().isEmpty());
    QCOMPARE(fixture.deletions, 1);
    QVERIFY(fixture.entries.isEmpty());
    QVERIFY(ui.key->text().isEmpty() && ui.name->text().isEmpty());
    QVERIFY(!ui.section->state().busy && f.page.pendingPageKeys().isEmpty());
    QVERIFY(!QFile::exists(f.context.launcherConfig));
    QVERIFY(f.context.requireInit && !f.context.settings.initialized);
  }

  void chatPageOpensAssistantSettings() {
    QTemporaryDir dir;
    AppContext context(isolated(dir));
    auto *settings = new SettingsPage;
    QVERIFY(settings->registerPage(
        makeAssistantSettingsPage(context, [] { return true; })));
    TabManager tabs;
    tabs.createTab("首页", new QWidget);
    auto *chat = new ChatPage(context.assistantSettings());
    tabs.createTab("助手", chat);
    tabs.createTab("设置", settings);
    chat->setSettingsHandler([&tabs, settings] {
      if (!settings->selectPage("assistant"))
        return false;
      tabs.selectTab(settings);
      return true;
    });
    MainWindow window(tabs);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QCOMPARE(context.assistantSettings().state(), Phase::Unloaded);
    auto *bar = control<QTabBar>(&window, "launcherTabs");
    bar->setCurrentIndex(1);
    QTRY_VERIFY(chat->isVisible());
    control<QPushButton>(chat, "chooseModel")->click();
    QTRY_VERIFY(settings->isVisible());
    QCOMPARE(settings->currentPageKey(), "assistant");
    QTRY_VERIFY(settings->findChild<AssistantSettingsSection *>());
    QTRY_COMPARE(context.assistantSettings().state(), Phase::Ready);
  }

  void serviceFailuresAndRetry() {
    Fixture f;
    auto ui = f.open();
    ui.fill(
        {Protocol::Responses, QUrl("http://127.0.0.1:8501/v1"), "local", {}});
    QVERIFY(ui.save->isEnabled());
    ui.save->click();
    QVERIFY(!ui.section->state().busy && !ui.section->state().dirty);
    const auto initial = readFile(f.path);
    QVERIFY(!initial.isEmpty());

    fixture.failWrite = true;
    ui.key->setText("replacement-private");
    QVERIFY(ui.save->isEnabled());
    ui.save->click();
    QTRY_COMPARE(ui.section->state().error, Error::Save);
    QVERIFY(ui.section->state().dirty && ui.section->canWrite());
    QVERIFY(ui.key->text() == "replacement-private");
    QCOMPARE(readFile(f.path), initial);
    QVERIFY(f.service.current().model.apiKey.isEmpty());
    verifyPrivate(f.page, "replacement-private");
    verifyPrivate(f.page, "fixture-denied-sensitive");
    fixture.failWrite = false;
    QVERIFY(ui.save->isEnabled());
    ui.save->click();
    QTRY_VERIFY(!ui.section->state().busy);
    QVERIFY(f.service.current().model.apiKey == "replacement-private");
    QVERIFY(fixture.entries.size() == 1 && ui.key->text().isEmpty());

    // 旧凭据清理出错时，新的配置已发布，不应提示重复提交。
    fixture.failDelete = true;
    ui.key->setText("another-private");
    QVERIFY(ui.save->isEnabled());
    ui.save->click();
    QTRY_COMPARE(ui.section->state().error, Error::Operation);
    QVERIFY(!ui.section->state().dirty && !ui.section->state().busy);
    QVERIFY(!ui.save->isEnabled() && !ui.discard->isEnabled());
    QVERIFY(ui.status->text().contains("旧密钥"));
    QVERIFY(ui.key->text().isEmpty());
    QVERIFY(f.service.current().model.apiKey == "another-private");
    QVERIFY(!readFile(f.path).contains("another-private"));
    QCOMPARE(fixture.entries.size(), 2);
    QVERIFY(decide(ui.clear));
    QTRY_VERIFY(!ui.section->state().busy);
    QCOMPARE(ui.section->state().error, Error::Operation);
    QVERIFY(!f.service.hasSavedConfig() && !f.service.configured());
    QVERIFY(!ui.clear->isVisible() && ui.name->text().isEmpty());
    QVERIFY(f.page.pendingPageKeys().isEmpty());
  }

  void loadFailureAndMissingKey() {
    Fixture f;
    QVERIFY(writeFile(f.path, "[broken"));
    auto ui = f.open();
    QCOMPARE(ui.section->state().error, Error::Load);
    QVERIFY(!ui.section->canWrite() && !ui.name->isEnabled());
    QVERIFY(!ui.save->isEnabled() && ui.retry->isVisible());
    QVERIFY(ui.fallback->isVisible());
    ui.fallback->click();
    ui.fill({Protocol::Gemini, Model::defaultBaseUrl(Protocol::Gemini), "demo",
             "only-once"});
    QVERIFY(!ui.save->isEnabled() && ui.once->isEnabled());
    QVERIFY(decide(ui.once));
    QVERIFY(f.service.temporary() && f.service.configured());
    QCOMPARE(readFile(f.path), "[broken");
    QVERIFY(decide(ui.clear));
    QVERIFY(!f.service.configured());
    QCOMPARE(readFile(f.path), "[broken");
    QVERIFY(writeFile(f.path, "[]"));
    ui.retry->click();
    QCOMPARE(f.service.state(), Phase::Ready);
    QVERIFY(ui.section->canWrite());
    ui.fill({Protocol::Responses, QUrl("http://[::1]:8751/v1"), "private-model",
             "fixture-key"});
    QVERIFY(ui.save->isEnabled());
    ui.save->click();
    QTRY_VERIFY(!f.service.busy());
    const auto original = readFile(f.path);
    fixture.failRead = true;
    f.service.reload();
    QVERIFY(!ui.name->isEnabled());
    QTRY_COMPARE(ui.section->state().error, Error::Load);
    QVERIFY(ui.notice->isVisible() && ui.retry->isEnabled());
    verifyPrivate(f.page, "fixture-denied-sensitive");
    fixture.failRead = false;
    fixture.entries.clear();
    ui.retry->click();
    QTRY_VERIFY(f.service.missingKey());
    QVERIFY(ui.noKey->isVisible() && ui.key->text().isEmpty());
    QVERIFY(!ui.save->isEnabled() && !ui.test->isEnabled());
    QCOMPARE(ui.section->state().error, Error::Validation);
    QCOMPARE(readFile(f.path), original);
    ui.noKey->click();
    QVERIFY(!ui.key->isEnabled() && ui.save->isEnabled());
    QVERIFY(ui.save->isEnabled());
    ui.save->click();
    QTRY_VERIFY(!f.service.busy());
    QVERIFY(!f.service.missingKey() && f.service.configured());
    QVERIFY(ui.noKey->isHidden() && ui.key->isEnabled());
    QVERIFY(readFile(f.path).contains("\"none\""));
  }

  void externalReloadAndExistingLauncher() {
    Fixture f;
    const QByteArray preferences =
        R"({"initialized":true,"scanJavaOnStartup":false,"unrelated":"preserve"})";
    QVERIFY(writeFile(f.context.launcherConfig, preferences));
    f.context.readConfig();
    QVERIFY(!f.context.requireInit && f.context.settings.initialized);
    auto ui = f.open();
    ui.fill({Protocol::Responses, QUrl("http://127.0.0.1:8190/v1"), "first",
             "fixture-private"});
    QVERIFY(ui.save->isEnabled());
    ui.save->click();
    QTRY_VERIFY(!f.service.busy());
    auto metadata =
        QJsonDocument::fromJson(readFile(f.path)).array().first().toObject();
    metadata["modelId"] = "external-model";
    const auto external = QJsonDocument(QJsonArray{metadata}).toJson();
    ui.name->setText("still-editing");
    QVERIFY(writeFile(f.path, external));
    f.context.readConfig();
    QCOMPARE(f.service.state(), Phase::Loading);
    QVERIFY(ui.section->state().dirty && !ui.section->canWrite());
    QTRY_COMPARE(ui.section->state().error, Error::Save);
    QCOMPARE(ui.name->text(), "still-editing");
    QVERIFY(!ui.save->isEnabled());
    ui.discard->click();
    QCOMPARE(ui.name->text(), "external-model");
    QVERIFY(ui.key->text().isEmpty());
    QCOMPARE(readFile(f.path), external);
    f.service.reload();
    QCOMPARE(f.service.state(), Phase::Loading);
    QVERIFY(!ui.section->canWrite() && f.page.pendingPageKeys().isEmpty());
    QVERIFY(f.page.close());
    QTRY_VERIFY(!f.service.busy());
    f.page.show();
    QVERIFY(ui.section->canWrite());
    QVERIFY(decide(ui.clear));
    QTRY_VERIFY(!f.service.busy());
    QCOMPARE(readFile(f.context.launcherConfig), preferences);
    QVERIFY(!f.context.requireInit && f.context.settings.initialized);
    QVERIFY(!f.context.settings.scanJavaOnStartup);
  }

  void missingAccess() {
    Fixture f;
    QVERIFY(f.page.registerPage(makeAssistantSettingsPage(f.context, {})));
    f.page.show();
    Form ui{control<AssistantSettingsSection>(&f.page)};
    QCOMPARE(f.service.state(), Phase::Unloaded);
    QVERIFY(!ui.section->canWrite() && !ui.test->isEnabled());
    QVERIFY(!ui.save->isEnabled() && !ui.once->isEnabled());
    QVERIFY(ui.notice->text().contains("无法确认访问权限"));
    QVERIFY(!ui.retry->isVisible());
    QVERIFY(f.page.pendingPageKeys().isEmpty());
  }

  void accessAndConflictingDrafts() {
    Fixture f;
    f.authorized = false;
    auto ui = f.open();
    QCOMPARE(f.service.state(), Phase::Unloaded);
    QVERIFY(!ui.section->canWrite() && !ui.name->isEnabled());
    QVERIFY(ui.notice->text().contains("权限"));
    f.authorized = true;
    ui.retry->click();
    QCOMPARE(f.service.state(), Phase::Ready);
    QVERIFY(ui.section->canWrite());

    const AssistantConfig initial{{Protocol::Responses,
                                   QUrl("http://127.0.0.1:8721/v1"), "original",
                                   "first-private"}};
    QSignalSpy fieldChanges(ui.name, &QLineEdit::textChanged);
    QVERIFY(f.service.apply(initial, true));
    QCOMPARE(fieldChanges.size(), 0);
    QCOMPARE(ui.name->text(), "original");
    QVERIFY(ui.key->text().isEmpty());
    ui.name->setText("draft");
    QVERIFY(ui.save->isEnabled());
    f.authorized = false;
    ui.save->click();
    QVERIFY(!QFile::exists(f.path));
    QVERIFY(!ui.section->canWrite() && ui.section->state().dirty);
    QVERIFY(ui.discard->isEnabled());
    ui.discard->click();
    QCOMPARE(ui.name->text(), "original");
    QVERIFY(!ui.section->state().dirty && !ui.section->canWrite());
    f.authorized = true;
    ui.section->refreshAccess();
    QVERIFY(ui.section->canWrite());
    QVERIFY(!QFile::exists(f.path));

    ui.name->setText("draft");
    ui.key->setText("draft-private");
    auto *box = question(ui.once);
    QVERIFY(box);
    auto other = initial;
    other.timeoutSeconds = 31;
    QVERIFY(f.service.apply(other, true));
    QVERIFY(!box->isVisible());
    QVERIFY(ui.section->state().dirty && !ui.section->canWrite());
    QVERIFY(!ui.save->isEnabled() && !ui.test->isEnabled());
    QCOMPARE(ui.section->state().error, Error::Save);
    QVERIFY(ui.notice->text().contains("其他位置"));
    QCOMPARE(ui.name->text(), "draft");
    QVERIFY(ui.key->text() == "draft-private");
    f.page.refreshCurrentPage();
    QCOMPARE(ui.timeout->value(), 60);
    ui.discard->click();
    QCOMPARE(ui.timeout->value(), 31);
    QVERIFY(ui.key->text().isEmpty() && !ui.key->isUndoAvailable());

    ui.timeout->setValue(35);
    other.model.apiKey = "rotated-private";
    QVERIFY(f.service.apply(other, true));
    QCOMPARE(ui.section->state().error, Error::Save);
    QCOMPARE(ui.timeout->value(), 35);
    QVERIFY(!ui.once->isEnabled() && ui.discard->isEnabled());
    ui.discard->click();
    QCOMPARE(ui.timeout->value(), 31);
    QVERIFY(ui.section->canWrite());
    verifyPrivate(f.page, "rotated-private");
    ui.url->setText("http://127.0.0.1:8722/v1");
    QVERIFY(!ui.key->placeholderText().contains("沿用"));
    QVERIFY(decide(ui.once));
    QVERIFY(f.service.current().model.apiKey.isEmpty());
    QVERIFY(!QFile::exists(f.path));
  }

  void reentrantExternalCommitAndJsonFailure() {
    Fixture f;
    auto ui = f.open();
    ui.fill(
        {Protocol::Responses, QUrl("http://127.0.0.1:8711/v1"), "draft", {}});
    bool forwarded = false;
    connect(ui.section, &SettingsSection::stateChanged, ui.section, [&] {
      if (ui.section->state().busy && !forwarded) {
        forwarded = true;
        QVERIFY(f.service.apply({{Protocol::Responses,
                                  QUrl("http://127.0.0.1:8712/v1"),
                                  "external",
                                  {}}},
                                true));
      }
    });
    QVERIFY(ui.save->isEnabled());
    ui.save->click();
    QVERIFY(forwarded && ui.section->state().dirty);
    QCOMPARE(ui.name->text(), "draft");
    QCOMPARE(f.service.current().model.name, "external");
    QVERIFY(!QFile::exists(f.path));
    QVERIFY(!ui.section->state().busy && ui.discard->isEnabled());
    ui.discard->click();
    QCOMPARE(ui.name->text(), "external");

    ui.name->setText("updated");
    QVERIFY(QDir().mkdir(f.path));
    QVERIFY(ui.save->isEnabled());
    ui.save->click();
    QCOMPARE(ui.section->state().error, Error::Save);
    QVERIFY(ui.section->state().dirty && ui.save->isEnabled());
    QCOMPARE(ui.name->text(), "updated");
    QCOMPARE(f.service.current().model.name, "external");
    QVERIFY(QDir().rmdir(f.path));
    QVERIFY(ui.save->isEnabled());
    ui.save->click();
    QVERIFY(!ui.section->state().dirty && !f.service.temporary());
    QCOMPARE(f.service.current().model.name, "updated");
    const auto original = readFile(f.path);

    // 钥匙串写入受理后阻止 JSON 发布，校验回滚及表单重试。
    ui.key->setText("rollback-private");
    QVERIFY(ui.save->isEnabled());
    ui.save->click();
    QVERIFY(ui.section->state().busy);
    QVERIFY(QFile::rename(f.path, f.path + ".before"));
    QVERIFY(QDir().mkdir(f.path));
    QTRY_VERIFY(!ui.section->state().busy);
    QCOMPARE(ui.section->state().error, Error::Save);
    QVERIFY(ui.key->text() == "rollback-private");
    QVERIFY(ui.section->state().dirty && fixture.entries.isEmpty());
    QVERIFY(QDir().rmdir(f.path));
    QVERIFY(QFile::rename(f.path + ".before", f.path));
    QCOMPARE(readFile(f.path), original);
    QVERIFY(ui.save->isEnabled());
    ui.save->click();
    QTRY_VERIFY(!ui.section->state().busy);
    QVERIFY(!ui.section->state().dirty && ui.key->text().isEmpty());
    QCOMPARE(fixture.entries.size(), 1);
  }

  void connectionIsExplicitAndIsolated() {
    Fixture f;
    auto ui = f.open();
    Server server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    auto model = server.model();
    model.apiKey = "probe-private";
    ui.fill(model);
    QVERIFY(decide(ui.test, false));
    QVERIFY(server.requests.isEmpty());
    QVERIFY(ui.section->state().dirty && !ui.section->state().busy);
    server.replies = {"data: {\"type\":\"response.completed\",\"response\":" +
                      reply + "}\n\n"};
    auto *box = question(ui.test);
    QVERIFY(box && box->text().contains("127.0.0.1"));
    QVERIFY(box->text().contains("计费") && box->text().contains("OK") &&
            !box->text().contains("probe-private"));
    QVERIFY(server.requests.isEmpty());
    for (auto *option : box->buttons())
      if (box->buttonRole(option) == QMessageBox::AcceptRole)
        option->click();
    QVERIFY(ui.section->state().busy && !ui.url->isEnabled());
    QVERIFY(!ui.discard->isEnabled() && !ui.save->isEnabled());
    QTRY_VERIFY(ui.status->text().contains("成功"));
    QCOMPARE(server.requests.size(), 1);
    const auto request = server.requests.first();
    QVERIFY(request["stream"].toBool() && !request.contains("tools"));
    const auto input = request["input"].toArray();
    QCOMPARE(input.size(), 1);
    QCOMPARE(input.first().toObject()["content"].toString(), "请只回复 OK");
    QVERIFY(
        server.headers.first().contains("authorization: bearer probe-private"));
    QVERIFY(!QJsonDocument(request).toJson().contains("probe-private"));
    QVERIFY(!f.service.configured() && !QFile::exists(f.path));
    QCOMPARE(fixture.writes, 0);
    QVERIFY(ui.section->state().dirty && !ui.section->state().busy);

    ui.protocol->setCurrentIndex(1);
    ui.name->setText("models/demo");
    ui.url->setText(model.baseUrl.toString());
    ui.stream->setChecked(false);
    server.replies = {
        R"({"candidates":[{"finishReason":"STOP","content":{"parts":[{"text":"ok"}]}}]})"};
    QVERIFY(decide(ui.test));
    QTRY_VERIFY(ui.status->text().contains("成功"));
    QCOMPARE(server.requests.size(), 2);
    QVERIFY(server.headers.last().contains("/v1/models/demo:generatecontent "));
    QVERIFY(!server.headers.last().contains("probe-private"));
    QVERIFY(!server.headers.last().contains("authorization:"));
    QVERIFY(!server.headers.last().contains("x-goog-api-key:"));
    QVERIFY(!server.requests.last().contains("tools"));
    QCOMPARE(server.requests.last()["contents"].toArray().size(), 1);

    ui.key->setText("gemini-private");
    server.replies = {R"({"error":"<b>gemini-private</b>"})"};
    QVERIFY(decide(ui.test));
    QTRY_COMPARE(ui.section->state().error, Error::Operation);
    QVERIFY(server.headers.last().contains("x-goog-api-key: gemini-private"));
    QVERIFY(ui.status->text().contains("失败"));
    verifyPrivate(f.page, "gemini-private");
    QVERIFY(ui.key->text() == "gemini-private");
    QCOMPARE(ui.status->textFormat(), Qt::PlainText);
    QVERIFY(decide(ui.test));
    QTRY_COMPARE(server.requests.size(), 4);
    ui.test->click();
    QVERIFY(!ui.section->state().busy && ui.status->text().contains("停止"));
    ui.timeout->setValue(1);
    QVERIFY(decide(ui.test));
    QTRY_VERIFY(ui.status->text().contains("超时"));
    QVERIFY(ui.section->canWrite() && ui.section->state().dirty);
    QCOMPARE(server.requests.size(), 5);
    QVERIFY(decide(ui.test));
    QTRY_COMPARE(server.requests.size(), 6);
    f.authorized = false;
    ui.section->refreshAccess();
    QVERIFY(!ui.section->state().busy && !ui.section->canWrite());
    QVERIFY(ui.discard->isEnabled());
    ui.discard->click();
    QVERIFY(ui.key->text().isEmpty());
    QVERIFY(!f.service.configured() && !QFile::exists(f.path));
    QVERIFY(f.page.pendingPageKeys().isEmpty());
  }

  void navigationAndLayout() {
    const auto light = QApplication::palette();
    auto restore = qScopeGuard([&] { QApplication::setPalette(light); });
    QTemporaryDir dir;
    AppContext context(isolated(dir));
    TabManager tabs;
    auto *home = new QWidget;
    auto *page = new SettingsPage;
    QVERIFY(page->registerPage(
        makeAssistantSettingsPage(context, [] { return true; })));
    tabs.createTab("首页", home);
    tabs.createTab("助手", new ChatPage(context.assistantSettings()));
    tabs.createTab("设置", page);
    connect(page, &SettingsPage::closeBlocked, page,
            [&tabs, page] { tabs.selectTab(page); });
    MainWindow window(tabs);
    window.resize(1200, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QCOMPARE(context.assistantSettings().state(), Phase::Unloaded);
    auto *bar = control<QTabBar>(&window, "launcherTabs");
    QCOMPARE(bar->count(), 3);
    QTest::mouseClick(bar, Qt::LeftButton, Qt::NoModifier,
                      bar->tabRect(2).center());
    QTRY_VERIFY(page->isVisible());
    Form ui{control<AssistantSettingsSection>(page)};
    auto *area = control<QScrollArea>(ui.section, "assistantSettingsScroll");
    QVERIFY(area->widget()->isAncestorOf(ui.name));
    QVERIFY(!area->isAncestorOf(ui.save));
    QVERIFY(window.styleSheet().contains("QListView"));
    QTRY_COMPARE(area->horizontalScrollBar()->maximum(), 0);
    ui.name->setText("demo");
    ui.url->setText("http://127.0.0.1:8080/v1");
    QCoreApplication::processEvents();
    if (qEnvironmentVariableIsSet("ZML_ASSISTANT_PREVIEW"))
      QVERIFY(window.grab().save("assistant-wide.png"));

    window.resize(720, 480);
    QCoreApplication::processEvents();
    QTRY_VERIFY(area->verticalScrollBar()->maximum() > 0);
    QTRY_COMPARE(area->horizontalScrollBar()->maximum(), 0);
    QVERIFY(ui.save->isEnabled());
    // Let the compact navigation layout settle before measuring scroll movement.
    QTest::qWait(1);
    const auto positionBefore = ui.save->mapTo(&window, QPoint{});
    for (const auto value : {0, area->verticalScrollBar()->maximum()}) {
      area->verticalScrollBar()->setValue(value);
      QCoreApplication::processEvents();
      QCOMPARE(ui.save->mapTo(&window, QPoint{}), positionBefore);
      for (auto *action : {ui.save, ui.once, ui.discard,
                           control<QPushButton>(ui.section, "addAssistantProfile")}) {
        if (action->isVisible())
          QVERIFY(window.rect().contains(QRect(action->mapTo(&window, QPoint{}),
                                              action->size())));
      }
    }
    auto *outer =
        window.findChild<QScrollArea *>("workspace");
    QVERIFY(outer);
    QTRY_COMPARE(outer->horizontalScrollBar()->maximum(), 0);
    QCoreApplication::processEvents();
    if (qEnvironmentVariableIsSet("ZML_ASSISTANT_PREVIEW"))
      QVERIFY(window.grab().save("assistant-narrow.png"));

    QPalette dark = light;
    dark.setColor(QPalette::Window, QColor("#25272b"));
    dark.setColor(QPalette::Base, QColor("#191b1e"));
    dark.setColor(QPalette::Button, QColor("#25272b"));
    for (auto role :
         {QPalette::Text, QPalette::WindowText, QPalette::ButtonText})
      dark.setColor(role, QColor("#f1f3f7"));
    const auto sheet = window.styleSheet();
    QApplication::setPalette(dark);
    QTRY_VERIFY(window.styleSheet() != sheet);
    QTRY_COMPARE(ui.key->palette().base().color(), zml::test::fieldFill(dark));
    QTRY_VERIFY(ui.key->palette().placeholderText().color().lightness() > 160);
    QVERIFY(ui.name->palette().placeholderText().color().lightness() > 160);
    QTRY_COMPARE(area->horizontalScrollBar()->maximum(), 0);
    QCOMPARE(ui.name->text(), "demo");
    area->verticalScrollBar()->setValue(0);
    QCoreApplication::processEvents();
    if (qEnvironmentVariableIsSet("ZML_ASSISTANT_PREVIEW"))
      QVERIFY(window.grab().save("assistant-dark.png"));
    auto *top = control<TopBar>(&window, "launcherBar");
    QToolButton *minimize = nullptr, *close = nullptr;
    for (auto *button : top->findChildren<QToolButton *>()) {
      if (button->accessibleName() == "最小化")
        minimize = button;
      if (button->accessibleName() == "关闭")
        close = button;
    }
    QVERIFY(minimize && close);
    // 离屏平台没有窗口管理器，在真实 TopBar 上验证手动拖动回退。
    const auto position = window.pos(), start = top->rect().center();
    QTest::mousePress(top, Qt::LeftButton, Qt::NoModifier, start);
    QTest::mouseMove(top, start + QPoint(18, 9));
    QTest::mouseRelease(top, Qt::LeftButton, Qt::NoModifier, start);
    QVERIFY(window.pos() != position);
    QTest::mouseClick(minimize, Qt::LeftButton);
    QTRY_VERIFY(window.isMinimized());
    window.showNormal();
    QTRY_VERIFY(!window.isMinimized());
    QCOMPARE(ui.name->text(), "demo");
    tabs.selectTab(home);
    QTRY_VERIFY(!page->isVisible());
    QSignalSpy blocked(page, &SettingsPage::closeBlocked);
    QTest::mouseClick(close, Qt::LeftButton);
    QVERIFY(window.isVisible());
    QCOMPARE(blocked.count(), 1);
    QCOMPARE(blocked.first().first().toString(), "assistant");
    QTRY_VERIFY(page->isVisible());
    QCOMPARE(ui.name->text(), "demo");
    ui.discard->click();
    QVERIFY(page->pendingPageKeys().isEmpty());
    QTest::mouseClick(close, Qt::LeftButton);
    QVERIFY(!window.isVisible());
  }

  void autoFetchModelsForAllProviders() {
    QTcpServer server;
    QStringList paths;
    QList<QByteArray> rawHeaders;
    connect(&server, &QTcpServer::newConnection, &server, [&] {
      auto *socket = server.nextPendingConnection();
      connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
      connect(socket, &QTcpSocket::readyRead, socket,
              [&, socket, buf = QByteArray{}]() mutable {
                buf += socket->readAll();
                const auto pos = buf.indexOf("\r\n\r\n");
                if (pos < 0)
                  return;
                const auto header = buf.left(pos);
                const auto firstLine = header.left(header.indexOf("\r\n"));
                const auto parts = firstLine.split(' ');
                const auto path =
                    parts.size() >= 2 ? QString::fromLatin1(parts[1]) : QString{};
                paths.append(path);
                rawHeaders.append(header.toLower());
                QByteArray body;
                if (path == "/v1/models") {
                  body = R"({"data":[{"id":"gpt-4.1"},{"id":"o4-mini"}]})";
                } else if (path.startsWith("/v1beta/models")) {
                  body = R"({"models":[
                    {"name":"models/gemini-2.5-pro","supportedGenerationMethods":["generateContent"]},
                    {"name":"models/text-embedding-004","supportedGenerationMethods":["embedContent"]},
                    {"name":"models/gemini-2.5-flash","supportedGenerationMethods":["generateContent"]}
                  ]})";
                } else {
                  body = R"({"models":[]})";
                }
                socket->write("HTTP/1.1 200 OK\r\nConnection: close\r\n"
                              "Content-Type: application/json\r\nContent-Length: " +
                              QByteArray::number(body.size()) + "\r\n\r\n" +
                              body);
                socket->disconnectFromHost();
              });
    });
    QVERIFY(server.listen(QHostAddress::LocalHost));

    Fixture f;
    const auto ui = f.open();
    auto *modelCombo =
        control<QComboBox>(ui.section, "assistantModelCombo");
    // 确认没有手动获取模型按钮。
    for (auto *btn : ui.section->findChildren<QPushButton *>()) {
      QVERIFY(!btn->text().contains("获取模型"));
      QVERIFY(!btn->text().contains("刷新模型"));
    }

    // 1. OpenAI Responses 自动获取模型
    ui.protocol->setCurrentIndex(ui.protocol->findData(int(Protocol::Responses)));
    ui.url->setText(
        QString("http://127.0.0.1:%1/v1").arg(server.serverPort()));
    ui.key->setText("sk-openai-test");
    QTRY_COMPARE_WITH_TIMEOUT(modelCombo->count(), 2, 3000);
    QCOMPARE(modelCombo->itemText(0), "gpt-4.1");
    QCOMPARE(modelCombo->itemText(1), "o4-mini");
    QVERIFY(paths.contains("/v1/models"));
    QVERIFY(rawHeaders.last().contains("authorization: bearer sk-openai-test"));
    verifyPrivate(f.page, "sk-openai-test");

    // 2. Gemini 自动获取模型（过滤非 generateContent）
    ui.protocol->setCurrentIndex(ui.protocol->findData(int(Protocol::Gemini)));
    ui.url->setText(
        QString("http://127.0.0.1:%1/v1beta").arg(server.serverPort()));
    ui.key->setText("gm-secret-key");
    QTRY_COMPARE_WITH_TIMEOUT(modelCombo->count(), 2, 3000);
    QCOMPARE(modelCombo->itemText(0), "gemini-2.5-flash");
    QCOMPARE(modelCombo->itemText(1), "gemini-2.5-pro");
    QVERIFY(rawHeaders.last().contains("x-goog-api-key: gm-secret-key"));
    verifyPrivate(f.page, "gm-secret-key");
  }

  void chatGptRotatesOnceAcrossChatCatalogAndRestart() {
    Server auth, catalog, backend;
    QVERIFY(auth.listen(QHostAddress::LocalHost));
    QVERIFY(catalog.listen(QHostAddress::LocalHost));
    QVERIFY(backend.listen(QHostAddress::LocalHost));
    auth.replies = {
        R"({"access_token":"new-access","refresh_token":"new-refresh","expires_in":3600})"};
    catalog.replies = {R"({"models":[{"slug":"test"}]})"};
    const auto sse =
        "data: {\"type\":\"response.completed\",\"response\":" + reply +
        "}\n\n";
    backend.replies = {sse, sse, sse};
    Fixture f;
    f.service.ensureLoaded();
    f.service.refreshPool().setEndpoints({.tokenUrl = auth.model().baseUrl});
    auto model = backend.model(Protocol::ChatGpt);
    model.refreshToken = "old-refresh";
    model.accountId = "original-account";
    model.tokenExpiresAt = 1;
    QVERIFY(f.service.apply({model}));
    QTRY_VERIFY(!f.service.busy());
    const auto id = f.service.activeProfileId();
    QSignalSpy changes(&f.service, &AssistantSettings::modelChanged);
    QSignalSpy saves(&f.service, &AssistantSettings::saveFinished);
    ChatPage chat(f.service);
    chat.show();
    auto *input = control<QPlainTextEdit>(&chat);
    auto *output = control<AssistantTranscript>(&chat);
    auto *send = control<QPushButton>(&chat, "send");
    input->setPlainText("first-turn");
    send->click();
    ModelFetcher fetcher;
    fetcher.setRefreshPool(f.service.refreshPool());
    QSignalSpy fetched(&fetcher, &ModelFetcher::fetched);
    model.baseUrl = catalog.model().baseUrl;
    QVERIFY(fetcher.fetch(model));
    QTRY_COMPARE(fetched.size(), 1);
    QTRY_VERIFY(output->toPlainText().contains("done"));
    QCOMPARE(auth.headers.size(), 1);
    QVERIFY(auth.bodies.first().contains("refresh_token=old-refresh"));
    QVERIFY(
        catalog.headers.first().contains("authorization: bearer new-access"));
    QCOMPARE(f.service.current().model.refreshToken, "new-refresh");
    QCOMPARE(f.service.current().model.accountId, "original-account");
    QCOMPARE(f.service.activeProfileId(), id);
    QCOMPARE(changes.size(), 0);
    QCOMPARE(saves.size(), 0);
    QCOMPARE(fixture.entries.size(), 1);
    QCOMPARE(fixture.writes, 2);
    QVERIFY(!readFile(f.path).contains("new-access"));
    QVERIFY(!readFile(f.path).contains("new-refresh"));

    input->setPlainText("second-turn");
    send->click();
    QTRY_COMPARE(output->toPlainText().count("done"), 2);
    QCOMPARE(backend.requests.size(), 2);
    QVERIFY(backend.bodies.last().contains("first-turn"));

    AssistantSettings reload(isolated(f.dir));
    reload.refreshPool().setEndpoints({.tokenUrl = auth.model().baseUrl});
    reload.ensureLoaded();
    QTRY_COMPARE(reload.state(), Phase::Ready);
    QCOMPARE(reload.current().model, f.service.current().model);
    ChatPage reopened(reload);
    reopened.show();
    control<QPlainTextEdit>(&reopened)->setPlainText("after-restart");
    control<QPushButton>(&reopened, "send")->click();
    QTRY_COMPARE(backend.headers.size(), 3);
    for (const auto &header : backend.headers)
      QVERIFY(header.contains("authorization: bearer new-access"));
    QCOMPARE(auth.headers.size(), 1);
  }

  void chatGptCancelStillSavesSharedProfiles() {
    Server auth;
    QVERIFY(auth.listen(QHostAddress::LocalHost));
    auth.replies = {
        R"({"access_token":"renewed","refresh_token":"rotated","expires_in":3600})"};
    Fixture f;
    f.service.ensureLoaded();
    f.service.refreshPool().setEndpoints({.tokenUrl = auth.model().baseUrl});
    auto model = auth.model(Protocol::ChatGpt);
    model.refreshToken = "original";
    QVERIFY(f.service.apply({model}));
    QTRY_VERIFY(!f.service.busy());
    const auto first = f.service.activeProfileId();
    model.name = "second";
    QVERIFY(f.service.addProfile({model}));
    QTRY_VERIFY(!f.service.busy());
    ChatGptAuth client;
    QSignalSpy success(&client, &ChatGptAuth::authenticated);
    client.refresh(model.refreshToken, &f.service.refreshPool());
    client.cancel();
    QTRY_COMPARE(f.service.current().model.refreshToken, "rotated");
    QCOMPARE(success.size(), 0);
    QVERIFY(f.service.selectProfile(first));
    QTRY_VERIFY(!f.service.busy());
    QCOMPARE(f.service.current().model.refreshToken, "rotated");
    QCOMPARE(f.service.current().model.name, "test");
  }

  void chatGptLateRefreshDoesNotOverwriteNewLogin() {
    Server auth;
    QVERIFY(auth.listen(QHostAddress::LocalHost));
    auth.replies = {
        R"({"access_token":"late","refresh_token":"late-refresh","expires_in":3600})"};
    Fixture f;
    f.service.ensureLoaded();
    f.service.refreshPool().setEndpoints({.tokenUrl = auth.model().baseUrl});
    auto model = auth.model(Protocol::ChatGpt);
    model.refreshToken = "old-login";
    QVERIFY(f.service.apply({model}));
    QTRY_VERIFY(!f.service.busy());
    ChatGptAuth client;
    QSignalSpy success(&client, &ChatGptAuth::authenticated);
    client.refresh(model.refreshToken, &f.service.refreshPool());
    model.refreshToken = "new-login";
    model.apiKey = "different-user";
    QVERIFY(f.service.apply({model}));
    QTRY_COMPARE(success.size(), 1);
    QCOMPARE(f.service.current().model, model);
    QCOMPARE(fixture.writes, 2);
    f.service.reload();
    QTRY_VERIFY(!f.service.busy());
    QCOMPARE(f.service.current().model, model);
  }

  void chatGptCatalogRefreshPreservesEdits() {
    Server auth, catalog;
    QVERIFY(auth.listen(QHostAddress::LocalHost));
    QVERIFY(catalog.listen(QHostAddress::LocalHost));
    auth.replies = {
        R"({"access_token":"new-access","refresh_token":"new-refresh","expires_in":3600})"};
    catalog.replies = {R"({"models":[{"slug":"test"}]})"};
    Fixture f;
    f.service.ensureLoaded();
    auto model = catalog.model(Protocol::ChatGpt);
    model.tokenExpiresAt = 1;
    model.refreshToken = "old-refresh";
    QVERIFY(f.service.apply({model}));
    QTRY_VERIFY(!f.service.busy());
    const auto ui = f.open();
    ui.section->setChatGptAuthEndpoints({.tokenUrl = auth.model().baseUrl});
    const auto original = ui.timeout->value();
    ui.timeout->setValue(original + 1);
    QTRY_COMPARE(catalog.headers.size(), 1);
    QVERIFY(
        catalog.headers.first().contains("authorization: bearer new-access"));
    QCOMPARE(f.service.current().timeoutSeconds, original);
    QCOMPARE(f.service.current().model.refreshToken, "new-refresh");
    QCOMPARE(ui.timeout->value(), original + 1);
    QVERIFY(ui.save->isEnabled());
    ui.save->click();
    QTRY_VERIFY(!f.service.busy());
    QCOMPARE(f.service.current().timeoutSeconds, original + 1);
    QCOMPARE(f.service.current().model.refreshToken, "new-refresh");
    QCOMPARE(fixture.writes, 2);
  }

  void chatGptTemporaryAndFailedWrite() {
    Server auth;
    QVERIFY(auth.listen(QHostAddress::LocalHost));
    auth.replies = {
        R"({"access_token":"temp","expires_in":3600})",
        R"({"access_token":"persist","refresh_token":"rotated","expires_in":3600})"};
    Fixture f;
    f.service.ensureLoaded();
    f.service.refreshPool().setEndpoints({.tokenUrl = auth.model().baseUrl});
    auto model = auth.model(Protocol::ChatGpt);
    model.refreshToken = "original";
    QVERIFY(f.service.apply({model}, true));
    ChatGptAuth client;
    client.refresh(model.refreshToken, &f.service.refreshPool());
    QTRY_COMPARE(f.service.current().model.apiKey, "temp");
    QCOMPARE(f.service.current().model.refreshToken, "original");
    QVERIFY(f.service.temporary());
    QCOMPARE(fixture.writes, 0);
    QVERIFY(!QFile::exists(f.path));

    QVERIFY(f.service.apply({model}));
    QTRY_VERIFY(!f.service.busy());
    const auto before = readFile(f.path);
    fixture.failWrite = true;
    QSignalSpy failure(&client, &ChatGptAuth::failed);
    client.refresh(model.refreshToken, &f.service.refreshPool());
    QTRY_COMPARE(failure.size(), 1);
    QVERIFY(failure.first().first().toString().contains("钥匙串"));
    QCOMPARE(f.service.current().model.refreshToken, "rotated");
    QCOMPARE(readFile(f.path), before);
    fixture.failWrite = false;
    QVERIFY(f.service.apply(f.service.current()));
    QTRY_VERIFY(!f.service.busy());
    AssistantSettings reload(isolated(f.dir));
    reload.ensureLoaded();
    QTRY_COMPARE(reload.state(), Phase::Ready);
    QCOMPARE(reload.current().model.refreshToken, "rotated");
  }

  void chatGptRefreshErrors() {
    Server auth;
    QVERIFY(auth.listen(QHostAddress::LocalHost));
    auth.status = "401 Unauthorized";
    auth.replies = {
        R"({"error":{"code":"refresh_token_reused","message":"private"}})",
        R"({"error":"refresh_token_expired"})",
        R"({"error":{"code":"refresh_token_revoked"}})",
        R"({"error":"private"})"};
    Fixture f;
    f.service.ensureLoaded();
    f.service.refreshPool().setEndpoints({.tokenUrl = auth.model().baseUrl});
    auto model = auth.model(Protocol::ChatGpt);
    model.refreshToken = "private";
    model.tokenExpiresAt = 1;
    ModelFetcher fetcher;
    fetcher.setRefreshPool(f.service.refreshPool());
    QSignalSpy failures(&fetcher, &ModelFetcher::failed);
    for (auto message : {"已被使用", "已过期", "撤销", "401"}) {
      model.refreshToken = QByteArray("private-") + QByteArray::number(auth.headers.size());
      QVERIFY(fetcher.fetch(model));
      QTRY_COMPARE(failures.size(), 1);
      const auto error = failures.takeFirst().first().toString();
      QVERIFY(error.contains(message));
      QVERIFY(error.contains("重新登录"));
      QVERIFY(!error.contains("private"));
      if (!error.contains("401")) {
        QVERIFY(fetcher.fetch(model));
        QTRY_COMPARE(failures.size(), 1);
        QCOMPARE(failures.takeFirst().first().toString(), error);
      } else {
        QVERIFY(f.service.refreshPool().rejection(model.refreshToken).isEmpty());
      }
    }
    QCOMPARE(auth.headers.size(), 4);
    QCOMPARE(fixture.writes, 0);
  }

  void automaticChatGptRefreshDoesNotBlockClose() {
    Server server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    auto model = server.model(Protocol::ChatGpt);
    model.refreshToken = "mock-refresh";
    server.replies = {R"({"models":[{"slug":"other"},{"slug":"test"}]})"};
    Fixture f;
    f.service.ensureLoaded();
    QVERIFY(f.service.apply({model}));
    QTRY_VERIFY(!f.service.busy());
    const auto ui = f.open();
    auto *models = control<QComboBox>(ui.section, "assistantModelCombo");
    QTRY_COMPARE(models->count(), 2);
    QCOMPARE(ui.name->text(), model.name);
    QVERIFY(f.page.pendingPageKeys().isEmpty());

    // 直接模拟拉取模型时的续期回调，不访问真实登录服务。
    auto *fetcher = control<ModelFetcher>(ui.section);
    model.apiKey = "mock-renewed";
    fetcher->tokenRefreshed(model);
    QVERIFY(f.page.pendingPageKeys().isEmpty());
    QVERIFY(!ui.save->isEnabled() && !ui.discard->isEnabled());

    ui.name->clear();
    fetcher->fetched({"other", model.name});
    QVERIFY(ui.name->text().isEmpty());
    ui.name->setText(model.name);
    QVERIFY(f.page.pendingPageKeys().isEmpty());

    const int timeout = ui.timeout->value();
    ui.timeout->setValue(timeout + 1);
    fetcher->tokenRefreshed(model);
    QCOMPARE(ui.timeout->value(), timeout + 1);
    QCOMPARE(f.page.pendingPageKeys(), QStringList{"assistant"});
    ui.timeout->setValue(timeout);
    QVERIFY(f.page.pendingPageKeys().isEmpty());
    QCOMPARE(fixture.writes, 1);
    QVERIFY(f.page.close());
  }

  void chatGptCatalogVisibility() {
    const auto models = ModelFetcher::parseModels(Protocol::ChatGpt, R"({"models":[
      {"slug":"hidden","visibility":"hide","supported_in_api":true},
      {"slug":"chatgpt-only","visibility":"list","supported_in_api":false},
      {"slug":"internal","visibility":"none"},
      {"slug":"legacy"},
      {"slug":"chatgpt-only","visibility":"list"}
    ]})");
    QCOMPARE(models, QStringList({"chatgpt-only", "legacy"}));
    QCOMPARE(ModelFetcher::parseModels(Protocol::ChatGpt,
                                       R"({"data":[{"id":"fallback"}]})"),
             QStringList({"fallback"}));
  }

  void independentChatGptLoginDoesNotReplaceApiProfile() {
    Server server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    Fixture f;
    f.service.ensureLoaded();
    auto api = server.model();
    api.apiKey = "original-api-key";
    QVERIFY(f.service.apply({api}));
    QTRY_VERIFY(!f.service.busy());
    const auto profile = f.service.activeProfileId();
    const auto address = server.model(Protocol::ChatGpt).baseUrl;
    const ChatGptTokens login{"chat-access", "chat-refresh", "user", 4102444800LL, {}};
    QSignalSpy writes(&f.service, &AssistantSettings::loginSaved);
    QVERIFY(f.service.saveChatGptLogin(address, login));
    QTRY_COMPARE(writes.size(), 1);
    QVERIFY(writes.first().first().toBool());
    QCOMPARE(f.service.current().model, api);
    QCOMPARE(f.service.activeProfileId(), profile);
    QCOMPARE(f.service.profiles().size(), 1);
    QVERIFY(!f.service.removeCurrentProfile());
    QCOMPARE(fixture.entries.size(), 2);
    f.service.reload();
    QTRY_COMPARE(f.service.state(), Phase::Ready);
    QCOMPARE(f.service.current().model, api);
    const auto pending = f.service.savedLogin(address);
    QVERIFY(pending);
    QCOMPARE(pending->refreshToken, login.refreshToken);
    QVERIFY(!f.service.savedLogin(address.resolved(QUrl("/other"))));
    QVERIFY(f.service.clear());
    QTRY_COMPARE(f.service.state(), Phase::Ready);
    QVERIFY(fixture.entries.isEmpty());
    QVERIFY(!f.service.hasStoredData());
    QVERIFY(!f.service.savedLogin(address));
  }

  void chatGptOAuthLoginAndPersistence() {
    // 构造包含 https://api.openai.com/auth -> chatgpt_account_id 和 email 的测试 JWT
    const auto makeJwt = [](const QJsonObject &payload) {
      const QByteArray hdr =
          QByteArray(R"({"alg":"none","typ":"JWT"})")
              .toBase64(QByteArray::Base64UrlEncoding |
                        QByteArray::OmitTrailingEquals);
      const QByteArray body =
          QJsonDocument(payload)
              .toJson(QJsonDocument::Compact)
              .toBase64(QByteArray::Base64UrlEncoding |
                        QByteArray::OmitTrailingEquals);
      return hdr + "." + body + ".sig";
    };
    const QByteArray accessJwt = makeJwt(QJsonObject{
        {"email", "player@example.com"},
        {"exp", qint64(4102444800LL)},
        {"https://api.openai.com/auth",
         QJsonObject{{"chatgpt_account_id", "acct-chatgpt-42"}}}});
    const QByteArray refreshTok = "rt-chatgpt-secret-999";

    // 本地模拟 OAuth token 服务 + ChatGPT Codex 后端
    QTcpServer backend;
    int refreshAttempts = 0;
    QByteArray lastResponsesHeader;
    QJsonObject lastResponsesBody;
    QByteArray lastModelsHeader;
    connect(&backend, &QTcpServer::newConnection, &backend, [&] {
      auto *socket = backend.nextPendingConnection();
      connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
      connect(socket, &QTcpSocket::readyRead, socket,
              [&, socket, buf = QByteArray{}]() mutable {
                buf += socket->readAll();
                const auto pos = buf.indexOf("\r\n\r\n");
                if (pos < 0)
                  return;
                const auto header = buf.left(pos);
                const auto lower = header.toLower();
                int length = 0;
                for (const auto &line : lower.split('\n'))
                  if (line.startsWith("content-length:"))
                    length = line.mid(15).trimmed().toInt();
                if (buf.size() < pos + 4 + length)
                  return;
                const auto firstLine = header.left(header.indexOf("\r\n"));
                const auto parts = firstLine.split(' ');
                const auto path =
                    parts.size() >= 2 ? QString::fromLatin1(parts[1]) : QString{};
                if (path == "/oauth/token") {
                  if (buf.mid(pos + 4).contains("grant_type=refresh_token")) {
                    ++refreshAttempts;
                    socket->write("HTTP/1.1 401 Unauthorized\r\nConnection: close\r\n"
                                  "Content-Type: application/json\r\n\r\n"
                                  R"({"error":{"code":"refresh_token_reused"}})");
                    socket->disconnectFromHost();
                    return;
                  }
                  const QJsonObject tokenResp{
                      {"id_token", QString::fromLatin1(makeJwt({{"exp", 1}}))},
                      {"access_token", QString::fromLatin1(accessJwt)},
                      {"refresh_token", QString::fromLatin1(refreshTok)},
                      {"expires_in", 3600}};
                  const auto body =
                      QJsonDocument(tokenResp).toJson(QJsonDocument::Compact);
                  socket->write("HTTP/1.1 200 OK\r\nConnection: close\r\n"
                                "Content-Type: application/json\r\n"
                                "Content-Length: " +
                                QByteArray::number(body.size()) + "\r\n\r\n" +
                                body);
                } else if (path.startsWith("/backend-api/codex/models")) {
                  lastModelsHeader = lower;
                  const QByteArray body =
                      R"({"models":[
                        {"slug":"gpt-5.3-codex","supported_in_api":true},
                        {"slug":"hidden-model","visibility":"hide","supported_in_api":true},
                        {"slug":"gpt-5.2","supported_in_api":true}
                      ]})";
                  socket->write("HTTP/1.1 200 OK\r\nConnection: close\r\n"
                                "Content-Type: application/json\r\n"
                                "Content-Length: " +
                                QByteArray::number(body.size()) + "\r\n\r\n" +
                                body);
                } else if (path == "/backend-api/codex/responses") {
                  lastResponsesHeader = lower;
                  lastResponsesBody =
                      QJsonDocument::fromJson(buf.mid(pos + 4)).object();
                  const QByteArray sse =
                      "data: {\"type\":\"response.output_text.delta\",\"delta\":\"OK\"}\n\n"
                      "data: {\"type\":\"response.completed\",\"response\":"
                      "{\"status\":\"completed\",\"output\":[{\"type\":\"message\","
                      "\"content\":[{\"type\":\"output_text\",\"text\":\"OK\"}]}]}}\n\n";
                  socket->write("HTTP/1.1 200 OK\r\nConnection: close\r\n"
                                "Content-Type: text/event-stream\r\n"
                                "Content-Length: " +
                                QByteArray::number(sse.size()) + "\r\n\r\n" +
                                sse);
                }
                socket->disconnectFromHost();
              });
    });
    QVERIFY(backend.listen(QHostAddress::LocalHost));

    Fixture f;
    const auto ui = f.open();
    auto *modelCombo = control<QComboBox>(ui.section, "assistantModelCombo");
    auto *loginBtn = control<QPushButton>(ui.section, "chatgptLoginButton");
    auto *accountLabel = control<QLabel>(ui.section, "chatgptAccountStatus");

    ui.section->setChatGptAuthEndpoints({
        .authorizeUrl = QUrl(QString("http://127.0.0.1:%1/oauth/authorize")
                                 .arg(backend.serverPort())),
        .tokenUrl = QUrl(QString("http://127.0.0.1:%1/oauth/token")
                             .arg(backend.serverPort())),
        .clientId = QStringLiteral("app_test_client"),
        .callbackPort = 0,
        .openBrowser = [](const QUrl &authUrl) {
          const QUrlQuery q(authUrl);
          const QUrl redirect(q.queryItemValue("redirect_uri"));
          const QString state = q.queryItemValue("state");
          auto *client = new QTcpSocket;
          QObject::connect(client, &QTcpSocket::connected, client,
                           [client, redirect, state] {
                             const QByteArray req =
                                 "GET " + redirect.path().toLatin1() +
                                 "?code=test-auth-code&state=" +
                                 state.toLatin1() +
                                 " HTTP/1.1\r\nHost: localhost\r\n"
                                 "Connection: close\r\n\r\n";
                             client->write(req);
                           });
          QObject::connect(client, &QTcpSocket::disconnected, client,
                           &QObject::deleteLater);
          client->connectToHost(QHostAddress::LocalHost, redirect.port());
          return true;
        },
    });

    // 切换到 ChatGPT 登录
    ui.protocol->setCurrentIndex(
        ui.protocol->findData(int(Protocol::ChatGpt)));
    QCOMPARE(ui.url->text(),
             Model::defaultBaseUrl(Protocol::ChatGpt).toString());
    ui.url->setText(QString("http://127.0.0.1:%1/backend-api/codex")
                        .arg(backend.serverPort()));
    QVERIFY(!ui.save->isEnabled());

    // 点击登录 ChatGPT，完成 PKCE 回调并自动获取模型列表
    loginBtn->click();
    QTRY_VERIFY_WITH_TIMEOUT(!lastModelsHeader.isEmpty(), 4000);
    QVERIFY(lastModelsHeader.startsWith(
        "get /backend-api/codex/models?client_version=0.180.0 "));
    QTRY_COMPARE_WITH_TIMEOUT(modelCombo->count(), 2, 4000);
    QCOMPARE(modelCombo->itemText(0), "gpt-5.3-codex");
    QCOMPARE(modelCombo->itemText(1), "gpt-5.2");
    QCOMPARE(ui.name->text(), "gpt-5.3-codex");
    QVERIFY(accountLabel->text().contains("player@example.com"));
    QVERIFY(lastModelsHeader.contains("chatgpt-account-id: acct-chatgpt-42"));
    verifyPrivate(f.page, QString::fromLatin1(accessJwt));
    verifyPrivate(f.page, QString::fromLatin1(refreshTok));

    // 尚未保存模型时，登录已入钥匙串，不应应用其他表单字段。
    QCOMPARE(fixture.writes, 1);
    QVERIFY(!f.service.configured());
    QVERIFY(f.service.profiles().isEmpty());
    AssistantSettings loginOnly(isolated(f.dir));
    loginOnly.ensureLoaded();
    QTRY_COMPARE(loginOnly.state(), Phase::Ready);
    QVERIFY(!loginOnly.configured());
    const auto storedLogin = loginOnly.savedLogin(QUrl(ui.url->text()));
    QVERIFY(storedLogin);
    QCOMPARE(storedLogin->refreshToken, refreshTok);
    QVERIFY(!loginOnly.savedLogin(QUrl("https://other.example.com")));
    QVERIFY(!readFile(f.path).contains(refreshTok));
    QVERIFY(!readFile(f.path).contains(accessJwt));
    // 保存配置，验证 assistant.json 不含明文凭据
    QVERIFY(ui.save->isEnabled());
    ui.save->click();
    QTRY_VERIFY(!ui.section->state().busy && !ui.section->state().dirty);
    const auto json = readFile(f.path);
    QVERIFY(!json.contains(accessJwt));
    QVERIFY(!json.contains(refreshTok));
    QCOMPARE(fixture.writes, 1);
    QCOMPARE(f.service.profiles().size(), 1);
    QVERIFY(json.contains("\"chatgpt\""));

    // 重新加载配置并测试连接（验证 SSE + instructions + ChatGPT-Account-ID）
    AssistantSettings reloaded(isolated(f.dir));
    reloaded.ensureLoaded();
    QTRY_COMPARE(reloaded.state(), Phase::Ready);
    QCOMPARE(reloaded.current().model.protocol, Protocol::ChatGpt);
    QCOMPARE(reloaded.current().model.name, "gpt-5.3-codex");
    QCOMPARE(reloaded.current().model.accountId, "acct-chatgpt-42");
    QCOMPARE(reloaded.current().model.refreshToken, refreshTok);
    QCOMPARE(reloaded.current().model.tokenExpiresAt, 4102444800LL);

    QVERIFY(decide(ui.test));
    QTRY_VERIFY_WITH_TIMEOUT(ui.status->text().contains("连接成功"), 4000);
    QVERIFY(lastResponsesHeader.contains("chatgpt-account-id: acct-chatgpt-42"));
    QCOMPARE(lastResponsesBody["stream"].toBool(), true);
    QCOMPARE(lastResponsesBody["store"].toBool(), false);
    QVERIFY(!lastResponsesBody["instructions"].toString().isEmpty());

    // 重新登录自动应用凭据，不能顺带保存超时或丢弃未保存输入。
    const auto originalTimeout = f.service.current().timeoutSeconds;
    ui.timeout->setValue(originalTimeout + 1);
    QSignalSpy loginWrites(&f.service, &AssistantSettings::loginSaved);
    QSignalSpy settingsWrites(&f.service, &AssistantSettings::saveFinished);
    loginBtn->click();
    QTRY_COMPARE(loginWrites.size(), 1);
    QVERIFY(loginWrites.first().first().toBool());
    QCOMPARE(settingsWrites.size(), 0);
    QCOMPARE(f.service.current().timeoutSeconds, originalTimeout);
    QCOMPARE(ui.timeout->value(), originalTimeout + 1);
    QVERIFY(ui.save->isEnabled() && ui.discard->isEnabled());
    ui.discard->click();
    QVERIFY(f.page.pendingPageKeys().isEmpty());

    // 已保存的旧登录被拒绝。重新授权后无需点击保存，立即发消息并从钥匙串读回。
    auto expired = f.service.current();
    expired.model.apiKey = "expired-access";
    expired.model.refreshToken = "spent-refresh";
    expired.model.tokenExpiresAt = 1;
    QVERIFY(f.service.apply(expired));
    QTRY_VERIFY(!f.service.busy());
    const auto beforeRecovery = readFile(f.path);
    ChatPage chat(f.service);
    chat.show();
    auto *input = control<QPlainTextEdit>(&chat);
    auto *output = control<AssistantTranscript>(&chat);
    auto *send = control<QPushButton>(&chat, "send");
    input->setPlainText("retry-me");
    send->click();
    QTRY_VERIFY(output->toPlainText().contains("已被使用"));
    QTRY_VERIFY(accountLabel->text().contains("失效"));
    QVERIFY(!ui.test->isEnabled());
    loginBtn->click();
    QTRY_COMPARE(loginWrites.size(), 2);
    QVERIFY(!ui.section->state().dirty);
    QVERIFY(!ui.save->isEnabled());
    QVERIFY(!ui.section->findChild<QMessageBox *>());
    QTRY_COMPARE(f.service.current().model.refreshToken, refreshTok);
    QVERIFY(readFile(f.path) != beforeRecovery);
    QCOMPARE(accountLabel->text(), f.service.current().model.accountLabel);
    lastResponsesHeader.clear();
    input->setPlainText("retry-me");
    send->click();
    QTRY_VERIFY(output->toPlainText().contains("OK"));
    QVERIFY(lastResponsesHeader.contains("authorization: bearer " + accessJwt.toLower()));
    QCOMPARE(refreshAttempts, 1);
    fixture.failWrite = true;
    const auto savedJson = readFile(f.path);
    loginBtn->click();
    QTRY_COMPARE(loginWrites.size(), 3);
    QVERIFY(!loginWrites.last().first().toBool());
    QVERIFY(ui.status->text().contains("未保存"));
    QCOMPARE(readFile(f.path), savedJson);
    QCOMPARE(f.service.current().model.refreshToken, refreshTok);
    fixture.failWrite = false;
    reloaded.reload();
    QTRY_COMPARE(reloaded.state(), Phase::Ready);
    QCOMPARE(reloaded.current().model.refreshToken, refreshTok);
  }
};

int main(int argc, char **argv) {
  QTemporaryDir home;
  const auto root = isolated(home);
  for (const auto *var : {"HOME", "XDG_CONFIG_HOME", "XDG_CACHE_HOME",
                          "XDG_DATA_HOME", "XDG_STATE_HOME", "XDG_RUNTIME_DIR",
                          "TMPDIR", "TMP", "TEMP", "APPDATA", "LOCALAPPDATA"}) {
    if (!root.mkdir(var,
                    QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner))
      return 1;
    qputenv(var, QFile::encodeName(root.filePath(var)));
  }
  qputenv("QT_QPA_PLATFORM", "offscreen");
  qputenv("QT_QPA_PLATFORMTHEME", "");
  qputenv("QT_STYLE_OVERRIDE", "Fusion");
  qputenv("QT_IM_MODULE", "compose");
  qputenv("QT_IM_MODULES", "compose");
  QApplication application(argc, argv);
  QNetworkProxy::setApplicationProxy(QNetworkProxy::NoProxy);
  AssistantSettingsSectionTest tests;
  return QTest::qExec(&tests, argc, argv);
}

#include "AssistantSettingsSectionTest.moc"
