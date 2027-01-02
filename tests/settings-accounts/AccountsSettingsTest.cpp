#include "../FieldFill.hpp"
#include "../../src/Gui/LauncherStyle_p.hpp"
#include "../player-services/TestHttpServer.hpp"
#include "Account/OAuth.hpp"
#include "Account/SkinService.hpp"
#include "AppContext/AppContext.hpp"
#include "Gui/AccountsSettingsSection.hpp"
#include "Gui/MainWindow.hpp"
#include "Gui/TabManager.hpp"
#include "Gui/TopBar.hpp"
#include <QBuffer>
#include <QComboBox>
#include <QFileDialog>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QNetworkProxy>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QTabBar>
#include <QTemporaryDir>
#include <QToolButton>
#include <QtTest>

namespace {
using Section = AccountsSettingsSection;
using Error = SettingsSection::Error;
using Result = Section::AuthResult;
using Services = Section::Services;

const QUuid playerId("{00112233-4455-6677-8899-aabbccddeeff}");
const QUuid otherId("{99aabbcc-ddee-ff00-1122-334455667788}");

QString key(const QUuid &id) { return id.toString(QUuid::Id128); }
MicrosoftOnlineProfile unverified(QUuid id = otherId, QString name = "Other") {
  MicrosoftOnlineProfile entry;
  entry.username = name;
  entry.uuid = id;
  entry.refreshToken = "fixture-refresh";
  entry.xuid = "private-xuid";
  return entry;
}

bool writeFile(const QString &name, const QByteArray &data) {
  QFile file(name);
  return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
}
QByteArray readFile(const QString &name) {
  QFile file(name);
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}
QByteArray png(int height = 64) {
  QImage picture(64, height, QImage::Format_RGBA8888);
  picture.fill(QColor(78, 142, 170));
  picture.setPixelColor(8, 8, Qt::green);
  picture.setText("Comment", "private-note");
  QBuffer data;
  data.open(QIODevice::WriteOnly);
  picture.save(&data, "png");
  return data.data();
}
QByteArray playerJson() {
  return R"({"id":"00112233445566778899aabbccddeeff","name":"Fixture","skins":[{"state":"ACTIVE","variant":"SLIM","url":"https://textures.minecraft.net/texture/0123456789abcdef0123456789abcdef"}]})";
}
ApiResponse authorized(const ApiRequest &request) {
  if (request.path == "/ms")
    return {
        200,
        R"({"access_token":"fixture-ms","refresh_token":"fixture-refresh"})"};
  if (request.path == "/xbl" || request.path == "/xsts")
    return {
        200,
        R"({"Token":"fixture-xbox","DisplayClaims":{"xui":[{"uhs":"123","xid":"42"}]}})"};
  if (request.path == "/login")
    return {200, R"({"access_token":"fixture-game","expires_in":3600})"};
  if (request.path == "/owned")
    return {200, R"({"items":[{"name":"game_minecraft"}]})"};
  if (request.path == "/profile")
    return {200, playerJson()};
  return {404};
}
void loopback(MinecraftAuthSession &session, TestHttpServer &api) {
  session.setEndpoints({api.url("/ms"), api.url("/xbl"), api.url("/xsts"),
                        api.url("/login"), api.url("/owned"),
                        api.url("/profile")});
}
void confirm(bool yes, std::function<void()> during = {}) {
  QTimer::singleShot(0, qApp, [yes, during] {
    auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
    QVERIFY(box);
    QCOMPARE(box->defaultButton(), box->button(QMessageBox::No));
    QCOMPARE(box->textFormat(), Qt::PlainText);
    if (during)
      during();
    box->button(yes ? QMessageBox::Yes : QMessageBox::No)->click();
  });
}
void fileDialog(const QString &path, std::function<void()> during = {}) {
  QTimer::singleShot(0, qApp, [path, during] {
    auto *dlg = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
    QVERIFY(dlg);
    if (during)
      during();
    dlg->selectFile(path);
    static_cast<QDialog *>(dlg)->accept();
  });
}

struct Harness {
  QTemporaryDir dir;
  AppContext context{QDir(dir.path())};
  std::unique_ptr<QObject> owner = std::make_unique<QObject>();
  Section::Access access{.writable = true};
  SkinService skins;
  Section::AuthDone pending;
  QUuid authTarget;
  std::function<void()> notify;
  int subscriptions = 0, authCount = 0, cancels = 0, removals = 0;
  SettingsPage host;
  Section *form = nullptr;

  Services services() {
    Services s;
    s.owner = owner.get();
    s.access = [this] { return access; };
    s.observe = [this](QObject *receiver, std::function<void()> call) {
      ++subscriptions;
      notify = [guard = QPointer(receiver), call = std::move(call)] {
        if (guard)
          call();
      };
    };
    s.authenticate = [this](QUuid request, QUuid target,
                            Section::AuthDone done) {
      ++authCount;
      authTarget = target;
      pending = std::move(done);
      access.cancellableRequest = request;
      access.writable = false;
      notify();
      return true;
    };
    s.cancel = [this](QUuid request) {
      if (access.cancellableRequest != request)
        return false;
      ++cancels;
      access = {.writable = true};
      notify();
      return true;
    };
    s.remove = [this](QUuid id, std::function<void(bool)> done) {
      ++removals;
      context.OnlineProfiles.removeIf(
          [id](const auto &p) { return p.uuid == id; });
      done(true);
      return true;
    };
    s.skins = &skins;
    return s;
  }

  bool show(Services s) {
    if (!host.registerPage(makeAccountsSettingsPage(context, std::move(s))))
      return false;
    host.resize(980, 800);
    host.show();
    QCoreApplication::processEvents();
    form = host.findChild<Section *>();
    return form;
  }
  bool show() { return show(services()); }
  auto *accounts() { return form->findChild<QListWidget *>("onlineProfiles"); }
  auto *defaults() {
    return form->findChild<QComboBox *>("defaultAccountSelector");
  }
  auto *model() { return form->findChild<QComboBox *>("skinModel"); }
  auto *button(const char *name) {
    return form->findChild<QPushButton *>(name);
  }
  auto *label(const char *name) { return form->findChild<QLabel *>(name); }
  void click(const char *name) {
    auto *b = button(name);
    QVERIFY(b);
    QVERIFY2(b->isEnabled() && !b->isHidden(), name);
    b->click();
  }
  void complete(Result result, QUuid id = {}) {
    access = {.writable = true};
    pending(result, id);
  }
  void choose(const QString &path) {
    fileDialog(path);
    click("chooseSkin");
  }
};
} // namespace

class AccountsSettingsTest final : public QObject {
  Q_OBJECT
  MicrosoftOnlineProfile player;

private slots:
  void initTestCase() {
    QNetworkProxy::setApplicationProxy(QNetworkProxy::NoProxy);
    TestHttpServer api;
    QVERIFY(api.listen(QHostAddress::LocalHost));
    api.respond = authorized;
    MinecraftAuthSession session;
    loopback(session, api);
    QSignalSpy result(&session, &MinecraftAuthSession::authenticated);
    session.exchangeMicrosoftTokens("fixture-refresh", "fixture-ms");
    QTRY_COMPARE_WITH_TIMEOUT(result.count(), 1, 5000);
    player = result.first().first().value<MicrosoftOnlineProfile>();
    QCOMPARE(player.uuid, playerId);
    QVERIFY(player.launchAccount());
  }

  void factoryAndLoad() {
    Harness h;
    h.context.OnlineProfiles = {unverified(), player};
    h.context.settings.defaultAccount = key(playerId);
    h.context.settings.initialized = true;
    h.context.requireInit = false;
    auto descriptor = makeAccountsSettingsPage(h.context, h.services());
    QCOMPARE(descriptor.key, "accounts");
    QCOMPARE(descriptor.title, "游戏账号");
    QCOMPARE(descriptor.order, 30);
    QVERIFY(!descriptor.icon.isNull());
    QVERIFY(h.host.registerPage(std::move(descriptor)));
    QVERIFY(h.host.registerPage({"first", "First", {}, 10, [](QWidget *parent) {
                                   return new SettingsSection(
                                       SettingsSection::SaveMode::Immediate,
                                       parent);
                                 }}));
    QCOMPARE(h.host.pageKeys(), QStringList({"first", "accounts"}));
    h.host.show();
    QCOMPARE(h.subscriptions, 0);
    QVERIFY(!h.host.findChild<Section *>());
    QVERIFY(h.host.selectPage("accounts"));
    h.form = h.host.findChild<Section *>();
    QVERIFY(h.form);
    QCOMPARE(h.form->saveMode(), SettingsSection::SaveMode::Managed);
    QCOMPARE(h.subscriptions, 1);
    QCOMPARE(h.accounts()->count(), 2);
    QCOMPARE(h.accounts()->currentRow(), 1);
    QVERIFY(h.accounts()->item(0)->text().contains("需刷新"));
    QVERIFY(h.accounts()->item(1)->text().contains("已验证"));
    QVERIFY(h.button("readSkin")->isEnabled());
    QCOMPARE(h.defaults()->currentData().toString(), key(playerId));
    QSignalSpy changed(h.defaults(), &QComboBox::currentIndexChanged);
    h.host.refreshCurrentPage();
    h.notify();
    QCOMPARE(changed.count(), 0);
    h.accounts()->setCurrentRow(0);
    QCOMPARE(h.defaults()->currentData().toString(), key(playerId));
    QVERIFY(!h.button("readSkin")->isEnabled());
    QVERIFY(!h.button("uploadSkin")->isEnabled());
    QVERIFY(!h.button("resetSkin")->isEnabled());
    QVERIFY(!h.context.OnlineProfiles.first().launchAccount());
    QVERIFY(!h.form->state().dirty);
    QVERIFY(h.host.pendingPageKeys().isEmpty());
    QVERIFY(h.host.findChild<QPushButton *>("settingsApply")->isHidden());
    QVERIFY(!QFile::exists(h.context.launcherConfig));
    QVERIFY(h.host.selectPage("first"));
    QVERIFY(h.host.selectPage("accounts"));
    QCOMPARE(h.subscriptions, 1);
    QCOMPARE(h.accounts()->currentRow(), 0);
    QCOMPARE(h.authCount, 0);
    QCOMPARE(h.removals, 0);
  }

  void defaultIsolationAndConflict() {
    Harness h;
    h.context.OnlineProfiles = {player, unverified()};
    QVERIFY(h.context.saveLauncherSettings(h.context.settings));
    auto &root = h.context.minecraftDirs.emplaceBack(h.context);
    auto &bound = root.instances.emplaceBack(h.context);
    bound.selectedOnlineAccount = key(otherId);
    bound.selectedAccountType = "online";
    bound.config = h.dir.filePath("instance.json");
    QVERIFY(writeFile(bound.config, "untouched"));
    QVERIFY(h.show());
    QSignalSpy saved(h.form, &Section::defaultAccountSaved);
    h.defaults()->setCurrentIndex(1);
    QVERIFY(h.form->state().dirty);
    QCOMPARE(h.host.pendingPageKeys(), QStringList({"accounts"}));
    QVERIFY(!h.host.close());
    h.context.settings.preferredJava = h.dir.filePath("runtime");
    h.context.settings.checkLauncherUpdates = true;
    h.notify();
    QCOMPARE(h.defaults()->currentData().toString(), key(playerId));
    h.click("saveDefaultAccount");
    QCOMPARE(saved.count(), 1);
    QVERIFY(!h.form->state().dirty);
    QCOMPARE(h.context.settings.defaultAccount, key(playerId));
    QCOMPARE(bound.selectedOnlineAccount, key(otherId));
    QCOMPARE(bound.selectedAccountType, "online");
    QCOMPARE(readFile(bound.config), "untouched");
    const auto raw = readFile(h.context.launcherConfig);
    const auto json = QJsonDocument::fromJson(raw).object();
    QCOMPARE(json["defaultAccount"].toString(), key(playerId));
    QCOMPARE(json["preferredJava"].toString(), h.dir.filePath("runtime"));
    QVERIFY(json["checkLauncherUpdates"].toBool());
    QVERIFY(json["initialized"].toBool());
    QVERIFY(!raw.contains("Fixture") && !raw.contains("fixture-") &&
            !raw.contains("xuid"));
    QVERIFY(!QFile::exists(h.context.javaConfig));
    QVERIFY(!QFile::exists(h.dir.filePath("onlineProfiles.json")));

    h.defaults()->setCurrentIndex(0);
    h.context.settings.defaultAccount = key(otherId);
    h.click("saveDefaultAccount"); // external change without a notification
    QCOMPARE(saved.count(), 1);
    QCOMPARE(h.form->state().error, Error::Validation);
    QVERIFY(h.form->state().dirty);
    QCOMPARE(h.defaults()->currentData().toString(), QString{});
    QCOMPARE(h.context.settings.defaultAccount, key(otherId));
    QCOMPARE(readFile(h.context.launcherConfig), raw);
    h.access.writable = false;
    h.notify();
    QVERIFY(!h.form->canWrite());
    QVERIFY(!h.defaults()->isEnabled());
    h.click("discardDefaultAccount");
    QCOMPARE(h.defaults()->currentData().toString(), key(otherId));
    QVERIFY(h.host.pendingPageKeys().isEmpty());
    h.access.writable = true;
    h.notify();
    h.defaults()->setCurrentIndex(1);
    h.context.OnlineProfiles.removeFirst();
    h.notify();
    QCOMPARE(h.form->state().error, Error::Validation);
    QCOMPARE(h.defaults()->currentData().toString(), key(playerId));
    QVERIFY(!h.button("saveDefaultAccount")->isEnabled());
    h.click("discardDefaultAccount");
    QCOMPARE(h.defaults()->currentData().toString(), key(otherId));
    QVERIFY(h.host.close());
  }

  void firstRunAndSaveRetry() {
    Harness h;
    h.context.OnlineProfiles = {player};
    QVERIFY(h.show());
    QVERIFY(h.context.requireInit);
    QVERIFY(!h.defaults()->isEnabled());
    QVERIFY(h.label("defaultAccountStatus")->text().contains("首次"));
    QVERIFY(!QFile::exists(h.context.launcherConfig));
    QVERIFY(h.context.saveLauncherSettings(h.context.settings));
    h.notify();
    QVERIFY(h.defaults()->isEnabled());
    h.defaults()->setCurrentIndex(1);
    const auto path = h.context.launcherConfig;
    h.context.launcherConfig = h.dir.path(); // cannot replace a directory
    h.click("saveDefaultAccount");
    QCOMPARE(h.form->state().error, Error::Save);
    QVERIFY(h.form->state().dirty);
    QVERIFY(h.context.settings.defaultAccount.isEmpty());
    h.context.launcherConfig = path;
    h.click("saveDefaultAccount");
    QCOMPARE(h.context.settings.defaultAccount, key(playerId));
    QVERIFY(!h.form->state().dirty);

    Harness before;
    before.context.OnlineProfiles = {player};
    auto hooks = before.services();
    hooks.saveDefault = [&](QString baseline, QString next) {
      if (baseline != before.context.settings.defaultAccount)
        return false;
      auto latest = before.context.settings;
      latest.defaultAccount = next;
      KVConfigManager manager(before.context.launcherConfig);
      latest.bind(manager);
      if (!manager.save())
        return false;
      before.context.settings = latest;
      before.notify();
      return true;
    };
    QVERIFY(before.show(hooks));
    before.defaults()->setCurrentIndex(1);
    before.context.settings.autoInstallJava = true;
    before.click("saveDefaultAccount");
    QVERIFY(!before.form->state().dirty);
    QVERIFY(!before.context.settings.initialized && before.context.requireInit);
    const auto json =
        QJsonDocument::fromJson(readFile(before.context.launcherConfig))
            .object();
    QCOMPARE(json["defaultAccount"].toString(), key(playerId));
    QVERIFY(!json["initialized"].toBool(true));
    QVERIFY(json["autoInstallJava"].toBool());
  }

  void hiddenDraftRechecksSessionAndBaseline() {
    Harness h;
    h.context.OnlineProfiles = {player, unverified()};
    QVERIFY(h.context.saveLauncherSettings(h.context.settings));
    QVERIFY(h.show());
    h.defaults()->setCurrentIndex(1);
    QVERIFY(h.form->state().dirty);
    h.host.hide();
    h.context.OnlineProfiles.first().invalidateSession();
    h.context.settings.defaultAccount = key(otherId);
    h.host.show();
    QTRY_COMPARE(h.form->state().error, Error::Validation);
    QCOMPARE(h.defaults()->currentData().toString(), key(playerId));
    QVERIFY(!h.button("readSkin")->isEnabled());
    QVERIFY(!h.button("saveDefaultAccount")->isEnabled());
    h.click("discardDefaultAccount");
    QCOMPARE(h.defaults()->currentData().toString(), key(otherId));
    h.context.settings.defaultAccount = "invalid-private-field";
    h.notify();
    QVERIFY(!h.defaults()->currentData().isValid());
    QVERIFY(!h.defaults()->currentText().contains("private"));
    h.defaults()->setCurrentIndex(0);
    h.click("saveDefaultAccount");
    QVERIFY(h.context.settings.defaultAccount.isEmpty());
    QVERIFY(!h.form->state().dirty);
  }

  void readFailureAndRetry() {
    Harness h;
    const auto online = h.dir.filePath("onlineProfiles.json");
    QVERIFY(writeFile(online, "[invalid"));
    h.context.readConfig();
    auto hooks = h.services();
    h.access.canRetryLoad = true;
    bool allow = false;
    hooks.retryLoad = [&] {
      if (!allow || !writeFile(online, "[]"))
        return false;
      h.context.readConfig(); // only this isolated empty fixture
      return true;
    };
    QVERIFY(h.show(hooks));
    QCOMPARE(h.form->state().error, Error::Load);
    QVERIFY(!h.form->canWrite());
    QVERIFY(!h.button("signInMicrosoft")->isEnabled());
    h.click("retryProfiles");
    QCOMPARE(h.form->state().error, Error::Load);
    allow = true;
    h.click("retryProfiles");
    QCOMPARE(h.form->state().error, Error::None);
    QVERIFY(h.form->canWrite());
    QVERIFY(h.button("signInMicrosoft")->isEnabled());
    QVERIFY(!h.button("removeMicrosoft")->isEnabled());
    QVERIFY(!h.context.settings.initialized);
    QVERIFY(h.host.pendingPageKeys().isEmpty());
  }

  void missingDependenciesAndBusy() {
    Harness h;
    h.context.OnlineProfiles = {player};
    QVERIFY(h.show(Services{}));
    QVERIFY(!h.form->canWrite());
    QCOMPARE(h.accounts()->count(), 1);
    for (const auto name :
         {"signInMicrosoft", "refreshMicrosoft", "removeMicrosoft", "readSkin",
          "chooseSkin", "resetSkin", "saveDefaultAccount"})
      QVERIFY(!h.button(name)->isEnabled());
    QVERIFY(h.label("accountAvailability")->text().contains("未连接"));

    Harness busy;
    busy.context.OnlineProfiles = {player};
    busy.access.writable = false;
    busy.access.cancellableRequest = QUuid::createUuid();
    QVERIFY(busy.show());
    QVERIFY(!busy.form->canWrite());
    QVERIFY(!busy.button("cancelMicrosoft")->isVisible());
    QVERIFY(busy.host.pendingPageKeys().isEmpty());
    busy.access.writable = true;
    busy.notify();
    QVERIFY(busy.button("signInMicrosoft")->isEnabled());
    busy.access.writable = false;
    busy.click("signInMicrosoft");
    QCOMPARE(busy.authCount, 0);
    QVERIFY(!busy.form->canWrite());
  }

  void authCancellationPersistenceAndStaleResults() {
    Harness h;
    h.context.OnlineProfiles = {unverified()};
    QVERIFY(h.context.saveLauncherSettings(h.context.settings));
    QVERIFY(h.show());
    h.defaults()->setCurrentIndex(1);
    h.click("signInMicrosoft");
    QVERIFY(h.authTarget.isNull());
    QVERIFY(h.form->state().busy && h.form->state().dirty);
    QVERIFY(!h.host.close());
    QVERIFY(!h.button("removeMicrosoft")->isEnabled());
    auto stale = h.pending;
    h.click("cancelMicrosoft");
    QCOMPARE(h.cancels, 1);
    QVERIFY(!h.form->state().busy && h.form->state().dirty);
    h.click("refreshMicrosoft");
    QCOMPARE(h.authTarget, otherId);
    stale(Result::Saved, playerId);
    QVERIFY(h.form->state().busy);
    h.access.savingProfiles = true;
    h.notify();
    QVERIFY(!h.button("cancelMicrosoft")->isVisible());
    h.complete(Result::SaveFailed);
    QCOMPARE(h.form->state().error, Error::Save);
    QVERIFY(h.label("accountStatus")->text().contains("钥匙串"));
    QVERIFY(!h.form->state().busy && h.form->state().dirty);
    QVERIFY(!h.context.OnlineProfiles.first().launchAccount());
    h.click("refreshMicrosoft");
    h.context.OnlineProfiles.append(player);
    h.complete(Result::Saved, playerId); // wrong UUID for the requested refresh
    QCOMPARE(h.form->state().error, Error::Operation);
    QCOMPARE(h.accounts()->currentRow(), 0);
    h.click("signInMicrosoft");
    h.complete(Result::Saved, playerId);
    QCOMPARE(h.form->state().error, Error::None);
    QCOMPARE(h.accounts()->currentRow(), 1);
    QCOMPARE(h.defaults()->currentData().toString(), key(otherId));
    QVERIFY(h.context.settings.defaultAccount.isEmpty());
    h.click("discardDefaultAccount");
    QVERIFY(h.host.pendingPageKeys().isEmpty());
    h.click("signInMicrosoft");
    auto late = h.pending;
    h.owner.reset();
    QVERIFY(!h.form->state().busy);
    QVERIFY(!h.form->canWrite());
    late(Result::Saved, playerId);
    QCOMPARE(h.form->state().error, Error::Operation);
    QVERIFY(h.host.close());
  }

  void synchronousRefusalAndDestruction() {
    Section::AuthDone late;
    {
      Harness h;
      auto hooks = h.services();
      bool accept = false;
      hooks.authenticate = [&](QUuid, QUuid, Section::AuthDone done) {
        if (!accept)
          return false;
        h.context.OnlineProfiles.append(player);
        done(Result::Saved, playerId);
        late = done;
        return true;
      };
      QVERIFY(h.show(hooks));
      h.click("signInMicrosoft");
      QCOMPARE(h.form->state().error, Error::Operation);
      QVERIFY(!h.form->state().busy);
      accept = true;
      h.click("signInMicrosoft");
      QCOMPARE(h.form->state().error, Error::None);
      QVERIFY(!h.form->state().busy);
      QCOMPARE(h.accounts()->count(), 1);
      late(Result::Failed, {});
      QCOMPARE(h.form->state().error, Error::None);
    }
    late(Result::SaveFailed, {}); // receiver already released by SettingsPage
    {
      Harness h;
      QVERIFY(h.show());
      h.click("signInMicrosoft");
      late = h.pending;
    }
    late(Result::Saved, playerId);
  }

  void sharedRefreshLoopback() {
    TestHttpServer api;
    QVERIFY(api.listen(QHostAddress::LocalHost));
    api.respond = authorized;
    MinecraftAuthSession shared;
    loopback(shared, api);
    Harness h;
    h.context.OnlineProfiles = {player};
    auto hooks = h.services();
    hooks.authenticate = [&](QUuid ticket, QUuid id, Section::AuthDone done) {
      if (shared.isBusy() || id != h.context.OnlineProfiles.first().uuid)
        return false;
      h.context.OnlineProfiles.first().invalidateSession();
      h.pending = std::move(done);
      h.access = {.writable = false, .cancellableRequest = ticket};
      h.notify();
      shared.refresh(h.context.OnlineProfiles.first());
      return true;
    };
    connect(&shared, &MinecraftAuthSession::authenticated, h.owner.get(),
            [&](MicrosoftOnlineProfile profile) {
              h.access = {.writable = false, .savingProfiles = true};
              h.notify();
              h.context.OnlineProfiles = {profile};
            });
    connect(&shared, &MinecraftAuthSession::failed, h.owner.get(),
            [&](const QString &) { h.complete(Result::Failed); });
    QVERIFY(h.show(hooks));
    h.click("refreshMicrosoft");
    QVERIFY(!h.context.OnlineProfiles.first().launchAccount());
    QTRY_VERIFY_WITH_TIMEOUT(h.access.savingProfiles, 5000);
    QVERIFY(h.context.OnlineProfiles.first().launchAccount());
    QVERIFY(h.form->state().busy);
    QVERIFY(!h.button("readSkin")->isEnabled());
    QVERIFY(!h.button("cancelMicrosoft")->isVisible());
    h.complete(Result::Saved, playerId);
    QVERIFY(!h.form->state().busy);
    QVERIFY(h.button("readSkin")->isEnabled());
    QCOMPARE(api.requests.first().path, "/ms");
    api.respond = [](const ApiRequest &) -> ApiResponse {
      return {401, "fixture-refresh"};
    };
    h.click("refreshMicrosoft");
    QTRY_VERIFY_WITH_TIMEOUT(!h.form->state().busy, 5000);
    QCOMPARE(h.form->state().error, Error::Operation);
    QVERIFY(!h.context.OnlineProfiles.first().launchAccount());
    QVERIFY(!h.button("readSkin")->isEnabled());
    QVERIFY(!h.label("accountStatus")->text().contains("fixture-refresh"));
  }

  void removeConfirmationAndRace() {
    Harness h;
    h.context.OnlineProfiles = {player, unverified()};
    QVERIFY(h.show());
    confirm(false);
    h.click("removeMicrosoft");
    QCOMPARE(h.removals, 0);
    confirm(true, [&] { h.access.writable = false; });
    h.click("removeMicrosoft");
    QCOMPARE(h.removals, 0);
    h.access.writable = true;
    h.notify();
    confirm(true, [&] {
      h.context.OnlineProfiles.removeFirst();
      h.notify();
    });
    h.click("removeMicrosoft");
    QCOMPARE(h.removals, 0);
    QCOMPARE(h.context.OnlineProfiles.first().uuid, otherId);
    QVERIFY(!h.form->state().busy);
  }

  void removeAsyncAndDefaultRetry() {
    Harness h;
    h.context.OnlineProfiles = {player};
    auto settings = h.context.settings;
    settings.defaultAccount = key(playerId);
    QVERIFY(h.context.saveLauncherSettings(settings));
    auto &instance =
        h.context.minecraftDirs.emplaceBack(h.context).instances.emplaceBack(
            h.context);
    instance.selectedOnlineAccount = key(playerId);
    auto hooks = h.services();
    std::function<void(bool)> pending;
    hooks.remove = [&](QUuid id, std::function<void(bool)> done) {
      if (id != playerId)
        return false;
      pending = std::move(done);
      return true;
    };
    QVERIFY(h.show(hooks));
    confirm(true);
    h.click("removeMicrosoft");
    QVERIFY(h.form->state().busy);
    QVERIFY(!h.host.close());
    pending(false);
    QCOMPARE(h.form->state().error, Error::Save);
    QVERIFY(!h.form->state().busy);
    QCOMPARE(h.context.settings.defaultAccount, key(playerId));
    const auto stale = pending;
    confirm(true);
    h.click("removeMicrosoft");
    stale(true);
    QVERIFY(h.form->state().busy);
    // Only the empty list is persisted. No existing metadata and no Keychain
    // job.
    const auto original = h.context.launcherConfig;
    h.context.launcherConfig = h.dir.path();
    h.context.OnlineProfiles.clear();
    h.context.saveOnlineProfiles(
        [&](bool ok, const QString &) { pending(ok); });
    QTRY_VERIFY(!h.form->state().busy);
    QCOMPARE(h.form->state().error, Error::Save);
    QVERIFY(h.form->state().dirty);
    const auto data = readFile(h.dir.filePath("onlineProfiles.json"));
    QVERIFY(QJsonDocument::fromJson(data).isArray());
    QVERIFY(QJsonDocument::fromJson(data).array().isEmpty());
    h.context.launcherConfig = original;
    h.context.settings.autoUpdateJava = true;
    h.click("saveDefaultAccount");
    QVERIFY(h.context.settings.defaultAccount.isEmpty());
    QVERIFY(!h.form->state().dirty);
    QVERIFY(h.context.settings.autoUpdateJava);
    QCOMPARE(instance.selectedOnlineAccount, key(playerId));
    QVERIFY(h.host.pendingPageKeys().isEmpty());
  }

  void removalKeepsConcurrentDefaultChange() {
    Harness h;
    h.context.OnlineProfiles = {player, unverified()};
    auto options = h.context.settings;
    options.defaultAccount = key(playerId);
    QVERIFY(h.context.saveLauncherSettings(options));
    auto hooks = h.services();
    std::function<void(bool)> removed;
    hooks.remove = [&](QUuid, std::function<void(bool)> done) {
      removed = std::move(done);
      return true;
    };
    QVERIFY(h.show(hooks));
    confirm(true);
    h.click("removeMicrosoft");
    h.context.OnlineProfiles.removeFirst();
    options.defaultAccount = key(otherId);
    QVERIFY(h.context.saveLauncherSettings(options));
    h.notify();
    removed(true);
    QCOMPARE(h.context.settings.defaultAccount, key(otherId));
    QCOMPARE(h.defaults()->currentData().toString(), key(otherId));
    QVERIFY(!h.form->state().dirty && !h.form->state().busy);
  }

  void skinReadSaveUploadRestore() {
    TestHttpServer api;
    QVERIFY(api.listen(QHostAddress::LocalHost));
    api.respond = [](const ApiRequest &request) -> ApiResponse {
      if (request.path.startsWith("/texture/"))
        return {200, png(), "image/png"};
      if (request.method == "DELETE")
        return {204};
      return {200, playerJson()};
    };
    Harness h;
    h.skins.useLoopback(api.serverPort());
    h.context.OnlineProfiles = {player, unverified()};
    QVERIFY(h.show());
    QVERIFY(api.requests.isEmpty());
    h.click("readSkin");
    QVERIFY(h.form->state().busy);
    QTRY_VERIFY_WITH_TIMEOUT(h.button("saveSkin")->isEnabled(), 5000);
    QCOMPARE(api.requests.count(), 2);
    QVERIFY(api.requests.first().headers.contains("Bearer fixture-game"));
    QVERIFY(!api.requests.last().headers.toLower().contains("authorization"));
    QCOMPARE(h.label("currentSkin")->pixmap().size(), QSize(180, 160));
    QVERIFY(h.label("currentSkinModel")->text().contains("纤细"));
    const auto exported = h.dir.filePath("saved.png");
    fileDialog(exported, [&] { h.access.writable = false; });
    h.click("saveSkin");
    QVERIFY(!QFile::exists(exported));
    h.access.writable = true;
    h.notify();
    fileDialog(exported);
    h.click("saveSkin");
    QCOMPARE(QImage(exported).size(), QSize(64, 64));
    QVERIFY(QImage(exported).textKeys().isEmpty());

    const auto path = h.dir.filePath("private-file.png");
    QVERIFY(writeFile(path, png()));
    h.choose(path);
    QVERIFY(h.form->state().dirty);
    QVERIFY(!h.accounts()->isEnabled());
    h.model()->setCurrentIndex(1);
    QCOMPARE(h.label("localSkin")->pixmap().size(), QSize(180, 160));
    QVERIFY(!h.host.close());
    QCOMPARE(api.requests.size(), 2);
    confirm(false);
    h.click("uploadSkin");
    QCOMPARE(api.requests.size(), 2);
    confirm(true);
    h.click("uploadSkin");
    QVERIFY(h.form->state().dirty && h.form->state().busy);
    QTRY_VERIFY(!h.form->state().busy);
    QCOMPARE(h.form->state().error, Error::None);
    QVERIFY(!h.form->state().dirty);
    QVERIFY(h.accounts()->isEnabled());
    QVERIFY(!h.button("saveSkin")->isEnabled());
    QCOMPARE(api.requests.size(), 3);
    QCOMPARE(api.requests.last().method, "POST");
    QCOMPARE(api.requests.last().path, "/minecraft/profile/skins");
    const auto body = api.requests.last().body;
    QVERIFY(body.contains("name=\"variant\"\r\n\r\nslim"));
    QVERIFY(!body.contains("private-file") && !body.contains("private-note"));
    QVERIFY(!body.contains("fixture-refresh") &&
            !body.contains("fixture-game"));
    confirm(false);
    h.click("resetSkin");
    QCOMPARE(api.requests.size(), 3);
    confirm(true);
    h.click("resetSkin");
    QTRY_VERIFY(!h.form->state().busy);
    QCOMPARE(api.requests.last().method, "DELETE");
    QCOMPARE(api.requests.last().path, "/minecraft/profile/skins/active");
    QVERIFY(h.label("skinStatus")->text().contains("已恢复"));
    QVERIFY(h.host.pendingPageKeys().isEmpty());
  }

  void skinFailureAndIdentity() {
    TestHttpServer api;
    QVERIFY(api.listen(QHostAddress::LocalHost));
    api.respond = [](const ApiRequest &) -> ApiResponse {
      return {403, "fixture-game", "application/json", {}, 50};
    };
    Harness h;
    h.skins.useLoopback(api.serverPort());
    h.context.OnlineProfiles = {player, unverified()};
    QVERIFY(h.show());
    const auto path = h.dir.filePath("skin.png");
    QVERIFY(writeFile(path, "invalid"));
    h.choose(path);
    QCOMPARE(h.form->state().error, Error::Validation);
    QVERIFY(!h.form->state().dirty);
    QVERIFY(writeFile(path, png(32)));
    h.choose(path);
    QVERIFY(h.form->state().dirty);
    QVERIFY(!h.model()->isEnabled());
    QCOMPARE(h.model()->currentIndex(), 0);
    confirm(true, [&] { h.access.writable = false; });
    h.click("uploadSkin");
    QVERIFY(api.requests.isEmpty());
    QVERIFY(h.form->state().dirty);
    h.access.writable = true;
    h.notify();
    confirm(true);
    h.click("uploadSkin");
    QTRY_VERIFY(!h.form->state().busy);
    QCOMPARE(h.form->state().error, Error::Operation);
    QVERIFY(!h.label("skinStatus")->text().contains("fixture-game"));
    QVERIFY(h.form->state().dirty);
    QVERIFY(
        api.requests.last().body.contains("name=\"variant\"\r\n\r\nclassic"));
    confirm(true, [&] {
      h.context.OnlineProfiles.removeFirst();
      h.notify();
    });
    h.click("uploadSkin");
    QVERIFY(h.form->state().dirty);
    QVERIFY(!h.button("uploadSkin")->isEnabled());
    QCOMPARE(api.requests.size(), 1);
    h.access.writable = false;
    h.notify();
    h.click("discardSkin");
    QVERIFY(!h.form->state().dirty);
    QVERIFY(h.host.pendingPageKeys().isEmpty());
    QVERIFY(h.label("localSkin")->pixmap().isNull());
  }

  void cancelledAndStaleRead() {
    TestHttpServer api;
    QVERIFY(api.listen(QHostAddress::LocalHost));
    api.respond = [](const ApiRequest &req) -> ApiResponse {
      if (req.path.startsWith("/texture/"))
        return {200, png(), "image/png", {}, 40};
      return {200, playerJson(), "application/json", {}, 80};
    };
    Harness h;
    h.context.OnlineProfiles = {player};
    h.skins.useLoopback(api.serverPort());
    QVERIFY(h.show());
    h.click("readSkin");
    QTRY_COMPARE(api.requests.count(), 1);
    h.click("stopSkinRead");
    QVERIFY(h.host.pendingPageKeys().isEmpty());
    h.click("readSkin");
    h.context.OnlineProfiles.first().invalidateSession();
    h.notify();
    QTRY_VERIFY_WITH_TIMEOUT(!h.form->state().busy, 5000);
    QVERIFY(!h.button("saveSkin")->isEnabled());
    QVERIFY(h.label("currentSkin")->pixmap().isNull());
    QVERIFY(!h.button("readSkin")->isEnabled());
  }

  void serviceDisconnectedWithBothDrafts_data() {
    QTest::addColumn<bool>("ownerFirst");
    QTest::newRow("skin-service") << false;
    QTest::newRow("auth-owner") << true;
  }

  void serviceDisconnectedWithBothDrafts() {
    QFETCH(bool, ownerFirst);
    TestHttpServer api;
    QVERIFY(api.listen(QHostAddress::LocalHost));
    api.respond = [](const ApiRequest &) -> ApiResponse {
      return {204, {}, "application/json", {}, 1000};
    };
    Harness h;
    h.context.OnlineProfiles = {player};
    QVERIFY(h.context.saveLauncherSettings(h.context.settings));
    auto skins = std::make_unique<SkinService>();
    skins->useLoopback(api.serverPort());
    auto hooks = h.services();
    hooks.skins = skins.get();
    QVERIFY(h.show(hooks));
    h.defaults()->setCurrentIndex(1);
    const auto path = h.dir.filePath("preview.png");
    QVERIFY(writeFile(path, png()));
    h.choose(path);
    confirm(true);
    h.click("uploadSkin");
    QTRY_COMPARE(api.requests.count(), 1);
    QVERIFY(h.form->state().busy);
    if (ownerFirst)
      h.owner.reset();
    else
      skins.reset();
    QVERIFY(!h.form->state().busy);
    QVERIFY(h.form->state().dirty);
    QCOMPARE(h.form->state().error, Error::Operation);
    QVERIFY(!h.button("uploadSkin")->isEnabled());
    QVERIFY(h.label("skinStatus")->text().contains("断开"));
    QVERIFY(h.label(ownerFirst ? "accountAvailability" : "skinHint")
                ->text()
                .contains("未连接"));
    h.click("discardSkin");
    QVERIFY(h.form->state().dirty);
    QCOMPARE(h.defaults()->currentData().toString(), key(playerId));
    h.owner.reset();
    h.click("discardDefaultAccount");
    QVERIFY(h.host.pendingPageKeys().isEmpty());
    QVERIFY(h.context.settings.defaultAccount.isEmpty());
  }

  void permissionChangedOnBusy() {
    Harness h;
    h.context.OnlineProfiles = {player};
    QVERIFY(h.show());
    connect(h.form, &SettingsSection::stateChanged, &h.host, [&] {
      if (h.form->state().busy)
        h.access.writable = false;
    });
    h.click("signInMicrosoft");
    QCOMPARE(h.authCount, 0);
    QVERIFY(!h.form->state().busy);
    QVERIFY(!h.form->canWrite());
  }

  void hostNavigationAndClose() {
    Harness h;
    h.context.OnlineProfiles = {player};
    QVERIFY(h.context.saveLauncherSettings(h.context.settings));
    TabManager tabs;
    tabs.createTab("首页", new QWidget);
    auto *settings = new SettingsPage;
    QVERIFY(settings->registerPage(
        makeAccountsSettingsPage(h.context, h.services())));
    connect(settings, &SettingsPage::closeBlocked, settings,
            [&tabs, settings] { tabs.selectTab(settings); });
    tabs.createTab("设置", settings);
    MainWindow window(tabs);
    window.resize(720, 480);
    window.show();
    window.activateWindow();
    QTRY_VERIFY(window.isActiveWindow());
    QCOMPARE(h.subscriptions, 0);
    auto *top = window.findChild<QTabBar *>("launcherTabs");
    QVERIFY(top);
    QCOMPARE(top->count(), 2);
    QTest::keyClick(&window, Qt::Key_2, Qt::ControlModifier);
    QTRY_VERIFY(settings->isVisible());
    h.form = settings->findChild<Section *>();
    QVERIFY(h.form);
    QVERIFY(h.form->findChildren<QTabBar *>().isEmpty());
    QVERIFY(h.form->findChildren<QScrollArea *>().isEmpty());
    h.defaults()->setCurrentIndex(1);
    QTest::mouseClick(top, Qt::LeftButton, Qt::NoModifier,
                      top->tabRect(0).center());
    QVERIFY(!settings->isVisible());
    auto *bar = window.findChild<TopBar *>();
    QVERIFY(bar);
    QToolButton *close = nullptr, *minimize = nullptr;
    for (auto *button : bar->findChildren<QToolButton *>()) {
      if (button->accessibleName() == "关闭")
        close = button;
      if (button->accessibleName() == "最小化")
        minimize = button;
    }
    QVERIFY(close && minimize);
    if (QApplication::platformName() == "offscreen") {
      const auto original = window.pos();
      const auto start = bar->rect().center();
      const auto end = start + QPoint(12, 5);
      QTest::mousePress(bar, Qt::LeftButton, Qt::NoModifier, start);
      QTest::mouseMove(bar, end);
      QTest::mouseRelease(bar, Qt::LeftButton, Qt::NoModifier, end);
      QVERIFY(window.pos() != original);
    }
    QTest::mouseClick(minimize, Qt::LeftButton);
    QTRY_VERIFY(window.isMinimized());
    window.showNormal();
    QTRY_VERIFY(!window.isMinimized());
    QSignalSpy blocked(settings, &SettingsPage::closeBlocked);
    QTest::mouseClick(close, Qt::LeftButton);
    QCOMPARE(blocked.count(), 1);
    QCOMPARE(blocked.first().first().toString(), "accounts");
    QTRY_VERIFY(settings->isVisible());
    QCOMPARE(h.defaults()->currentData().toString(), key(playerId));
    QVERIFY(h.context.settings.defaultAccount.isEmpty());
    h.click("discardDefaultAccount");
    QVERIFY(window.close());
  }

  void paletteNarrowAndPrivacy() {
    const auto initial = QApplication::palette();
    const auto cleanup =
        qScopeGuard([&] { QApplication::setPalette(initial); });
    QApplication::setPalette(QApplication::style()->standardPalette());
    Harness h;
    h.context.OnlineProfiles = {player,
                                unverified(otherId, "<b>private-xuid</b>")};
    QVERIFY(h.show());
    h.host.setStyleSheet(launcherStyle(h.host.palette()));
    auto *area = h.form->parentWidget()->parentWidget();
    auto *scroll = qobject_cast<QScrollArea *>(area);
    QVERIFY(scroll);
    int wideY = -1;
    for (auto wide : {true, false}) {
      h.host.resize(wide ? QSize(1200, 800) : QSize(720, 480));
      QCoreApplication::processEvents();
      QTRY_COMPARE(scroll->horizontalScrollBar()->maximum(), 0);
      const auto a = h.label("currentSkin")->mapTo(h.form, QPoint{});
      const auto b = h.label("localSkin")->mapTo(h.form, QPoint{});
      if (wide) {
        QCOMPARE(a.y(), b.y());
        QVERIFY(a.x() < b.x());
        wideY = b.y();
      } else {
        QVERIFY(scroll->verticalScrollBar()->maximum() > 0);
        QVERIFY(b.y() > wideY);
        QVERIFY(b.y() > a.y());
      }
      if (qEnvironmentVariableIsSet("ZML_ACCOUNTS_PREVIEW"))
        QVERIFY(h.host.grab().save(wide ? "accounts-wide.png"
                                        : "accounts-narrow.png"));
    }
    QPalette dark = QApplication::palette();
    dark.setColor(QPalette::Base, QColor("#14171b"));
    dark.setColor(QPalette::AlternateBase, QColor("#292f36"));
    dark.setColor(QPalette::Window, QColor("#22262c"));
    dark.setColor(QPalette::Button, QColor("#22262c"));
    dark.setColor(QPalette::WindowText, Qt::white);
    dark.setColor(QPalette::Text, Qt::white);
    dark.setColor(QPalette::ButtonText, Qt::white);
    QApplication::setPalette(dark);
    QCoreApplication::processEvents();
    h.host.setStyleSheet(launcherStyle(QApplication::palette()));
    h.host.resize(1200, 880);
    QCoreApplication::processEvents();
    QTRY_COMPARE(scroll->horizontalScrollBar()->maximum(), 0);
    QTRY_VERIFY(zml::test::hasFieldFill(h.accounts(), dark));
    QTRY_COMPARE(h.button("signInMicrosoft")->palette().buttonText().color(),
                 dark.windowText().color());
    QTRY_VERIFY(
        h.label("skinHint")->palette().windowText().color().lightness() > 170);
    if (qEnvironmentVariableIsSet("ZML_ACCOUNTS_PREVIEW"))
      QVERIFY(h.host.grab().save("accounts-dark.png"));
    QString text;
    for (const auto *w : h.host.findChildren<QWidget *>()) {
      text += w->toolTip() + w->accessibleName() + w->accessibleDescription();
      for (const auto &property : w->dynamicPropertyNames())
        text += w->property(property).toString();
      if (auto *label = qobject_cast<const QLabel *>(w))
        text += label->text();
      if (auto *list = qobject_cast<const QListWidget *>(w)) {
        for (int row = 0; row < list->count(); ++row)
          text += list->item(row)->text() + list->item(row)->toolTip();
      }
    }
    for (const auto *label : h.form->findChildren<QLabel *>())
      QCOMPARE(label->textFormat(), Qt::PlainText);
    for (const auto secret :
         {"fixture-refresh", "fixture-game", "private-xuid", "fixture-ms"})
      QVERIFY(!text.contains(secret));
  }
};

int main(int argc, char **argv) {
  QTemporaryDir home;
  if (!home.isValid())
    return 1;
  for (const auto name : {"HOME", "XDG_CONFIG_HOME", "XDG_DATA_HOME",
                          "XDG_CACHE_HOME", "XDG_RUNTIME_DIR"})
    qputenv(name, home.path().toUtf8());
  qputenv("DBUS_SESSION_BUS_ADDRESS",
          "unix:path=" + home.filePath("missing").toUtf8());
  QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
  QApplication app(argc, argv);
  AccountsSettingsTest test;
  return QTest::qExec(&test, argc, argv);
}
#include "AccountsSettingsTest.moc"
