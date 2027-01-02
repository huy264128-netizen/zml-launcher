#include "../FieldFill.hpp"
#include "AppContext/AppCredentials.hpp"
#include "Gui/CloudSettingsSection.hpp"
#include "AppContext/AppContext.hpp"
#include "CloudStorage/StorageManager.hpp"
#include "Gui/MainWindow.hpp"
#include "Gui/TabManager.hpp"

#include <QDesktopServices>
#include <QNetworkProxy>
#include <QOAuthHttpServerReplyHandler>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QSslConfiguration>
#include <QTest>
#include <QUrlQuery>

using namespace zml::storage;

namespace {
using Error = SettingsSection::Error;
using Phase = StorageManager::State;

QDir tempRoot(const QTemporaryDir &dir) {
  if (!dir.isValid())
    qFatal("No test directory");
  return QDir(dir.path());
}

QByteArray readFile(const QString &path) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly))
    return {};
  return file.readAll();
}

bool writeFile(const QString &path, const QByteArray &bytes) {
  QFile file(path);
  return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

StorageAccount local(const QString &name, const QString &path) {
  StorageAccount account;
  account.provider = Provider::Local;
  account.name = name;
  account.rootDirectory = path;
  return account;
}

struct Fixture {
  QTemporaryDir root;
  AppContext context{tempRoot(root)};
  bool allowed = true;
  bool oauth = true;
  QPointer<CloudSettingsSection> section;
  SettingsPage page;

  CloudSettingsSection::Access access() {
    return {[this] { return allowed; }, [this] { return oauth; },
            [this](CloudSettingsSection &opened) { section = &opened; }};
  }
  bool open() {
    if (!page.registerPage(CloudSettingsSection::makePage(context, access())))
      return false;
    page.resize(1000, 700);
    page.show();
    return section;
  }
  StorageManager &manager() { return context.storageAccounts(); }
  QString file() const { return root.filePath("storageAccounts.json"); }
  template <class T> T *get(const char *name) const {
    auto *item = page.findChild<T *>(name);
    if (!item)
      qFatal("Missing test widget %s", name);
    return item;
  }
  QPushButton *button(const char *name) const { return get<QPushButton>(name); }
  QLineEdit *line(const char *name) const { return get<QLineEdit>(name); }
  QLabel *status() const { return get<QLabel>("storageStatus"); }
  QListWidget *list() const { return get<QListWidget>("storageAccountList"); }
  QCheckBox *preferred() const { return get<QCheckBox>("storagePreferred"); }
  void selectProvider(const QString &id) const {
    auto *box = get<QComboBox>("storageProvider");
    box->setCurrentIndex(box->findData(id));
  }
  void newLocal(const QString &name, const QString &dir) const {
    button("addStorage")->click();
    selectProvider(Provider::Local);
    line("storageName")->setText(name);
    line("storagePath")->setText(dir);
  }
  void newDav(const QString &url) const {
    button("addStorage")->click();
    selectProvider(Provider::WebDav);
    line("storageName")->setText("NAS");
    line("storageEndpoint")->setText(url);
    line("storageUsername")->setText("mock-user");
    line("storagePassword")->setText("fixture-password");
  }
};

bool cleanUi(QWidget &root, const QString &secret) {
  for (const auto *widget : root.findChildren<QWidget *>()) {
    if (widget->toolTip().contains(secret) ||
        widget->accessibleDescription().contains(secret) ||
        widget->accessibleName().contains(secret) ||
        widget->statusTip().contains(secret))
      return false;
    for (const auto &key : widget->dynamicPropertyNames())
      if (widget->property(key).toString().contains(secret))
        return false;
    if (auto *label = qobject_cast<const QLabel *>(widget);
        label && label->text().contains(secret))
      return false;
    if (auto *line = qobject_cast<const QLineEdit *>(widget);
        line && line->echoMode() != QLineEdit::Password &&
        line->text().contains(secret))
      return false;
    if (auto *list = qobject_cast<const QListWidget *>(widget))
      for (int i = 0; i < list->count(); ++i)
        if (list->item(i)->text().contains(secret) ||
            list->item(i)->toolTip().contains(secret))
          return false;
  }
  return true;
}

void choose(QMessageBox::StandardButton answer) {
  QTRY_VERIFY(qobject_cast<QMessageBox *>(QApplication::activeModalWidget()));
  auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
  QCOMPARE(box->textFormat(), Qt::PlainText);
  QCOMPARE(box->defaultButton(), box->button(QMessageBox::No));
  box->button(answer)->click();
}
} // namespace

class CloudSettingsSectionTest final : public QObject {
  Q_OBJECT
  int browserCalls = 0;
  QString stateToken, requestedClient, requestedPath;

public slots:
  void interceptBrowser(const QUrl &url) {
    ++browserCalls;
    requestedPath = url.path();
    requestedClient = QUrlQuery(url).queryItemValue("client_id");
    stateToken = QUrlQuery(url).queryItemValue("state");
  }

private slots:
  void initTestCase() {
    QDesktopServices::setUrlHandler("https", this, "interceptBrowser");
  }
  void cleanupTestCase() { QDesktopServices::unsetUrlHandler("https"); }
  void lazyLoadAndRetry();
  void localLifecycle();
  void saveFailureAndRetry();
  void releaseDuringCheck();
  void cancelAndRefresh();
  void concurrentEdits();
  void externallyChangedFile();
  void permissionRaceAndConfirmation();
  void editorAndAuthorization();
  void layoutAndPalette();
  void unavailableKeychain();
  void privateKeychainAndLoopback();
};

void CloudSettingsSectionTest::lazyLoadAndRetry() {
  Fixture f;
  auto page = CloudSettingsSection::makePage(f.context);
  QCOMPARE(page.key, "cloud");
  QCOMPARE(page.order, 60);
  QCOMPARE(page.title, "云存储");
  QVERIFY(!page.icon.isNull());
  QVERIFY(f.page.registerPage(std::move(page)));
  QVERIFY(f.page.registerPage(
      {"first", "first", {}, 5, [](QWidget *parent) {
         return new SettingsSection(SettingsSection::SaveMode::Managed, parent);
       }}));
  f.page.show();
  QCOMPARE(f.page.currentPageKey(), "first");
  QVERIFY(!f.page.findChild<CloudSettingsSection *>());
  // 在注册后才放入坏配置。若注册时预读，首次激活将错误地显示空的可用列表。
  QVERIFY(writeFile(f.file(), "[broken"));
  QVERIFY(f.page.selectPage("cloud"));
  auto *section = f.page.findChild<CloudSettingsSection *>();
  QVERIFY(section);
  QCOMPARE(section->saveMode(), SettingsSection::SaveMode::Managed);
  QCOMPARE(section->state().error, Error::Load);
  QVERIFY(f.get<QLabel>("storageTitle")->text().contains("暂不可用"));
  QVERIFY(!section->canWrite());
  QVERIFY(!f.button("addStorage")->isEnabled());
  QVERIFY(!f.button("settingsApply")->isVisible());
  QVERIFY(!f.button("settingsDiscard")->isVisible());
  QCOMPARE(readFile(f.file()), "[broken");
  QVERIFY(writeFile(f.file(), "[]"));
  f.button("reloadStorage")->click();
  QCOMPARE(section->state().error, Error::None);
  QVERIFY(f.get<QLabel>("storageTitle")->text().contains("尚未添加"));
  QVERIFY(!section->canWrite());
  QVERIFY(f.status()->text().contains("无法确认管理权限"));
  QVERIFY(!f.button("addStorage")->isEnabled());
  QVERIFY(f.page.pendingPageKeys().isEmpty());
  QVERIFY(f.page.selectPage("first"));
  QVERIFY(f.page.selectPage("cloud"));
  QCOMPARE(section, f.page.findChild<CloudSettingsSection *>());
  QVERIFY(!QFile::exists(f.context.launcherConfig));
}

void CloudSettingsSectionTest::localLifecycle() {
  QTemporaryDir folder;
  QVERIFY(folder.isValid());
  Fixture f;
  const QByteArray launcher = R"({"initialized":false,"other":"keep"})";
  QVERIFY(writeFile(f.context.launcherConfig, launcher));
  QVERIFY(f.open());
  QVERIFY(f.section->canWrite());
  QSignalSpy finished(&f.manager(), &StorageManager::finished);
  QSignalSpy closed(&f.page, &SettingsPage::closeBlocked);
  f.newLocal("Archive", "relative");
  QVERIFY(f.preferred()->isChecked());
  QVERIFY(!f.preferred()->isEnabled());
  f.button("saveStorage")->click();
  QCOMPARE(f.section->state().error, Error::Validation);
  QVERIFY(f.section->state().dirty);
  QVERIFY(finished.isEmpty());
  QCOMPARE(f.page.pendingPageKeys(), QStringList{"cloud"});
  QVERIFY(!f.page.close());
  QCOMPARE(closed.size(), 1);
  f.line("storagePath")->setText(folder.path());
  f.page.refreshCurrentPage();
  QCOMPARE(f.line("storagePath")->text(), folder.path());
  f.button("saveStorage")->click();
  QCOMPARE(finished.size(), 1); // local save completes synchronously
  QVERIFY(f.page.pendingPageKeys().isEmpty());
  QVERIFY(f.button("editStorage")->isEnabled());
  QCOMPARE(f.manager().accounts().size(), 1);
  const auto first = f.manager().defaultAccountId();
  QVERIFY(!first.isNull());
  QVERIFY(!f.manager().capabilities(first));
  f.newLocal("Archive", folder.path());
  f.preferred()->setChecked(true);
  f.button("saveStorage")->click();
  const auto second = f.manager().defaultAccountId();
  QVERIFY(second != first);
  QCOMPARE(f.list()->currentItem()->data(Qt::UserRole).toUuid(), second);
  f.button("editStorage")->click();
  QVERIFY(!f.section->state().dirty);
  QVERIFY(!f.get<QComboBox>("storageProvider")->isEnabled());
  f.line("storageName")->setText("Renamed");
  QVERIFY(f.section->state().dirty);
  f.line("storageName")->setText("Archive");
  QVERIFY(!f.section->state().dirty);
  f.line("storageName")->setText("Renamed");
  f.button("saveStorage")->click();
  QCOMPARE(f.manager().accounts().last().name, "Renamed");
  QCOMPARE(f.manager().accounts().last().uuid, second);
  QCOMPARE(f.manager().accounts().first().name, "Archive");

  {
    AppContext restarted(tempRoot(f.root));
    SettingsPage page;
    QVERIFY(page.registerPage(CloudSettingsSection::makePage(restarted)));
    page.show();
    QCOMPARE(page.findChild<QListWidget *>("storageAccountList")->count(), 2);
    QCOMPARE(restarted.storageAccounts().defaultAccountId(), second);
    QCOMPARE(restarted.storageAccounts().accounts().last().name, "Renamed");
    QVERIFY(restarted.requireInit && !restarted.settings.initialized);
  }

  f.button("removeStorage")->click();
  choose(QMessageBox::No);
  QCOMPARE(f.manager().accounts().size(), 2);
  f.button("removeStorage")->click();
  choose(QMessageBox::Yes);
  QCOMPARE(f.manager().accounts().size(), 1);
  QCOMPARE(f.manager().defaultAccountId(), first);
  QCOMPARE(f.list()->currentItem()->data(Qt::UserRole).toUuid(), first);
  QCOMPARE(readFile(f.context.launcherConfig), launcher);
  QVERIFY(f.context.requireInit && !f.context.settings.initialized);
  QVERIFY(tempRoot(folder).isEmpty());
}

void CloudSettingsSectionTest::saveFailureAndRetry() {
  QTemporaryDir workspace;
  const auto root = tempRoot(workspace);
  AppContext context(QDir(root.filePath("profile")));
  SettingsPage page;
  QVERIFY(page.registerPage(
      CloudSettingsSection::makePage(context, {[] { return true; }, {}, {}})));
  page.show();
  auto *section = page.findChild<CloudSettingsSection *>();
  QVERIFY(section);
  auto &manager = context.storageAccounts();
  auto *save = page.findChild<QPushButton *>("saveStorage");
  page.findChild<QPushButton *>("addStorage")->click();
  auto *types = page.findChild<QComboBox *>("storageProvider");
  types->setCurrentIndex(types->findData(Provider::Local));
  auto *name = page.findChild<QLineEdit *>("storageName");
  name->setText("Recoverable");
  page.findChild<QLineEdit *>("storagePath")->setText(root.absolutePath());
  // 仅临时夹具的空目录缺失，模拟首次保存失败。
  QVERIFY(root.rmdir("profile"));
  save->click();
  QCOMPARE(section->state().error, Error::Save);
  QVERIFY(section->state().dirty && !section->state().busy &&
          save->isEnabled());
  QVERIFY(manager.accounts().isEmpty());
  QCOMPARE(name->text(), "Recoverable");
  QVERIFY(root.mkdir("profile"));
  save->click();
  QCOMPARE(manager.accounts().size(), 1);
  QCOMPARE(manager.accounts().first().name, "Recoverable");
  QCOMPARE(section->state().error, Error::None);
  QVERIFY(page.pendingPageKeys().isEmpty());
}

void CloudSettingsSectionTest::releaseDuringCheck() {
  Fixture f;
  auto &manager = f.manager();
  QVERIFY(manager.save(local("Local", f.root.path())));
  const auto id = manager.defaultAccountId();
  {
    SettingsPage host;
    QVERIFY(host.registerPage(
        CloudSettingsSection::makePage(f.context, f.access())));
    host.show();
    host.findChild<QPushButton *>("checkStorage")->click();
    QCOMPARE(manager.state(), Phase::Checking);
  }
  QVERIFY(!f.section);
  QCOMPARE(manager.state(), Phase::Ready);
  QVERIFY(!manager.capabilities(id));
  {
    SettingsPage observer;
    QVERIFY(observer.registerPage(
        CloudSettingsSection::makePage(f.context, f.access())));
    observer.show();
    QVERIFY(manager.check(id));
  }
  QVERIFY(!f.section);
  QCOMPARE(manager.state(), Phase::Checking);
  QTRY_COMPARE(manager.state(), Phase::Ready);
  QVERIFY(manager.capabilities(id));
}

void CloudSettingsSectionTest::cancelAndRefresh() {
  Fixture f;
  QVERIFY(f.open());
  const auto path = f.root.filePath("empty");
  f.newLocal("Local", path);
  f.button("saveStorage")->click();
  const auto id = f.manager().defaultAccountId();
  auto *check = f.button("checkStorage");
  auto *cancel = f.button("cancelStorage");
  auto *features = f.get<QTreeWidget>("storageFeatures");
  check->click();
  QVERIFY(f.section->state().busy);
  QVERIFY(!f.page.close());
  QTRY_VERIFY(!f.section->state().busy);
  QCOMPARE(f.section->state().error, Error::Operation);
  QVERIFY(!f.manager().capabilities(id));
  QVERIFY(!features->isVisible());
  QVERIFY(!QFileInfo::exists(path));
  QVERIFY(QDir().mkpath(path));

  check->click();
  QVERIFY(cancel->isVisible() && cancel->isEnabled());
  cancel->click();
  QVERIFY(!f.section->state().busy);
  QCOMPARE(f.section->state().error, Error::None);
  QVERIFY(!f.manager().capabilities(id));
  QVERIFY(f.status()->text().contains("取消"));
  check->click();
  QTRY_VERIFY(!f.section->state().busy);
  const auto report = f.manager().capabilities(id);
  QVERIFY(report);
  QCOMPARE(report->support(Capability::List), Support::Advertised);
  QCOMPARE(features->topLevelItemCount(), 13);
  QCOMPARE(features->topLevelItem(0)->text(1), "服务商声明支持，尚未验证");
  QCOMPARE(features->topLevelItem(9)->text(1), "不支持");
  const auto checkId = report->checkId;
  f.page.refreshCurrentPage();
  QCOMPARE(f.manager().capabilities(id)->checkId, checkId);
  QVERIFY(f.manager().markUnsupported(*report, Capability::Upload));
  QCOMPARE(features->topLevelItem(2)->text(1), "不支持");
  QVERIFY(QDir(path).isEmpty());

  // 另一个入口的检测不能由本页取消，也不能用先前的结果冒充本次成功。
  QVERIFY(f.manager().check(id));
  QVERIFY(!cancel->isVisible());
  QVERIFY(!check->isEnabled());
  QVERIFY(!features->isVisible());
  QVERIFY(f.page.pendingPageKeys().isEmpty());
  cancel->click();
  QCOMPARE(f.manager().state(), Phase::Checking);
  f.manager().cancel();
  QCOMPARE(features->topLevelItemCount(), 0);
  QVERIFY(check->isEnabled());
  QVERIFY(!f.manager().capabilities(id));
}

void CloudSettingsSectionTest::concurrentEdits() {
  Fixture f;
  QVERIFY(f.page.registerPage(
      {"other", "other", {}, 70, [](QWidget *parent) {
         return new SettingsSection(SettingsSection::SaveMode::Managed, parent);
       }}));
  QVERIFY(f.manager().save(local("First", f.root.path())));
  QVERIFY(f.manager().save(local("Second", f.root.path())));
  QVERIFY(f.open());
  auto *save = f.button("saveStorage");
  auto *discard = f.button("discardStorage");
  f.button("editStorage")->click();
  f.line("storageName")->setText("Draft");
  QVERIFY(f.page.selectPage("other"));
  f.page.hide();
  f.page.show();
  QVERIFY(!f.page.close());
  QCOMPARE(f.page.currentPageKey(), "cloud");
  QCOMPARE(f.line("storageName")->text(), "Draft");
  auto other = f.manager().accounts().last();
  other.name = "Independent";
  QVERIFY(f.manager().save(other));
  QVERIFY(save->isEnabled());
  auto first = f.manager().accounts().first();
  first.name = "Changed";
  QVERIFY(f.manager().save(first));
  QCOMPARE(f.section->state().error, Error::Save);
  QVERIFY(f.section->state().dirty);
  QVERIFY(!save->isEnabled());
  QCOMPARE(f.line("storageName")->text(), "Draft");
  save->click();
  QCOMPARE(f.manager().accounts().first().name, "Changed");
  discard->click();
  QVERIFY(f.page.pendingPageKeys().isEmpty());
  f.button("editStorage")->click();
  QCOMPARE(f.line("storageName")->text(), "Changed");
  f.line("storageName")->setText("Unsaved");
  auto bytes = readFile(f.file());
  QVERIFY(writeFile(f.file(), "{"));
  QVERIFY(f.manager().reload());
  QCOMPARE(f.section->state().error, Error::Load);
  QVERIFY(!save->isEnabled() && discard->isEnabled());
  QVERIFY(writeFile(f.file(), bytes));
  f.button("reloadStorage")->click();
  QCOMPARE(f.line("storageName")->text(), "Unsaved");
  QVERIFY(f.section->state().dirty && save->isEnabled());
  save->click();
  QCOMPARE(f.manager().accounts().first().name, "Unsaved");
  QCOMPARE(f.manager().accounts().last().name, "Independent");

  f.newLocal("Third", f.root.path());
  f.preferred()->setChecked(true);
  other.isDefault = true;
  QVERIFY(f.manager().save(other));
  QVERIFY(!save->isEnabled());
  QCOMPARE(f.manager().defaultAccountId(), other.uuid);
  discard->click();
  f.list()->setCurrentRow(0);
  f.button("editStorage")->click();
  f.line("storageName")->setText("Removed");
  QVERIFY(f.manager().remove(first.uuid));
  QVERIFY(!save->isEnabled());
  QCOMPARE(f.line("storageName")->text(), "Removed");
  discard->click();
  QCOMPARE(f.list()->count(), 1);
  QCOMPARE(f.manager().accounts().first().name, "Independent");
}

void CloudSettingsSectionTest::externallyChangedFile() {
  Fixture f;
  QVERIFY(f.manager().save(local("A", f.root.path())));
  QVERIFY(f.open());
  f.button("editStorage")->click();
  f.line("storageName")->setText("Draft");
  {
    AppContext external(tempRoot(f.root));
    QVERIFY(external.storageAccounts().save(local("B", f.root.path())));
  }
  const auto other = readFile(f.file());
  f.button("saveStorage")->click();
  QCOMPARE(f.section->state().error, Error::Load);
  QVERIFY(f.section->state().dirty && !f.section->canWrite());
  QCOMPARE(readFile(f.file()), other);
  f.button("reloadStorage")->click();
  QVERIFY(f.section->state().dirty && f.section->canWrite());
  QCOMPARE(f.line("storageName")->text(), "Draft");
  f.button("saveStorage")->click();
  QCOMPARE(f.manager().accounts().size(), 2);
  QCOMPARE(f.manager().accounts().first().name, "Draft");
  QCOMPARE(f.manager().accounts().last().name, "B");
  f.button("editStorage")->click();
  f.line("storageName")->setText("Uncommitted");
  auto replacement = readFile(f.file());
  replacement.replace("Draft", "Other");
  QVERIFY(writeFile(f.file(), replacement));
  f.button("saveStorage")->click();
  f.button("reloadStorage")->click();
  QCOMPARE(f.section->state().error, Error::Save);
  QVERIFY(f.section->state().dirty && !f.section->canWrite());
  QCOMPARE(f.line("storageName")->text(), "Uncommitted");
  f.button("discardStorage")->click();
  QCOMPARE(f.manager().accounts().first().name, "Other");
  QCOMPARE(readFile(f.file()), replacement);

  f.button("checkStorage")->click();
  QTRY_VERIFY(!f.section->state().busy);
  QVERIFY(f.get<QTreeWidget>("storageFeatures")->isVisible());
  QVERIFY(writeFile(f.file(), "[]"));
  f.page.refreshCurrentPage();
  QCOMPARE(f.section->state().error, Error::Load);
  QVERIFY(!f.get<QTreeWidget>("storageFeatures")->isVisible());
  f.button("reloadStorage")->click();
  QCOMPARE(f.list()->count(), 0);
  QVERIFY(f.section->canWrite());
}

void CloudSettingsSectionTest::permissionRaceAndConfirmation() {
  Fixture f;
  QVERIFY(f.open());
  f.newLocal("Unsaved", f.root.path());
  f.allowed = false; // 授权信号尚未送达，写入前仍必须复核。
  f.button("saveStorage")->click();
  QVERIFY(f.manager().accounts().isEmpty());
  QVERIFY(!f.section->canWrite());
  QVERIFY(f.section->state().dirty && f.button("discardStorage")->isEnabled());
  f.allowed = true;
  QVERIFY(f.button("reloadStorage")->isVisible());
  f.button("reloadStorage")->click();
  QVERIFY(f.section->canWrite());
  QCOMPARE(f.line("storageName")->text(), "Unsaved");
  f.allowed = false;
  f.section->refreshAccess();
  f.button("discardStorage")->click();
  QVERIFY(!f.section->state().dirty);
  f.allowed = true;
  f.section->refreshAccess();
  f.newLocal("First", f.root.path());
  auto revoke =
      connect(f.section, &SettingsSection::stateChanged, &f.page, [&] {
        if (f.section->state().busy)
          f.allowed = false;
      });
  f.button("saveStorage")->click();
  QVERIFY(f.manager().accounts().isEmpty());
  QVERIFY(!f.section->state().busy && f.section->state().dirty);
  disconnect(revoke);
  f.allowed = true;
  f.section->refreshAccess();
  f.button("saveStorage")->click();
  QCOMPARE(f.manager().accounts().size(), 1);
  f.button("removeStorage")->click();
  f.allowed = false;
  choose(QMessageBox::Yes);
  QCOMPARE(f.manager().accounts().size(), 1);
  f.allowed = true;
  f.section->refreshAccess();
  f.button("removeStorage")->click();
  auto item = f.manager().accounts().first();
  item.name = "Revised";
  QVERIFY(f.manager().save(item));
  choose(QMessageBox::Yes);
  QCOMPARE(f.manager().accounts().size(), 1);
  QCOMPARE(f.manager().accounts().first().name, "Revised");
  f.button("checkStorage")->click();
  f.allowed = false;
  f.section->refreshAccess();
  QCOMPARE(f.manager().state(), Phase::Ready);
  QVERIFY(!f.section->state().busy);
  QVERIFY(!f.manager().capabilities(item.uuid));
}

void CloudSettingsSectionTest::editorAndAuthorization() {
  Fixture f;
  f.oauth = false;
  QVERIFY(f.open());
  f.newDav("https://user:fixture-password@example.invalid/dav/?token=redact");
  auto *save = f.button("saveStorage");
  auto *login = f.button("authorizeStorage");
  auto *password = f.line("storagePassword");
  QCOMPARE(password->echoMode(), QLineEdit::Password);
  save->click();
  QCOMPARE(f.section->state().error, Error::Validation);
  QVERIFY(!f.status()->text().contains("fixture-password"));
  QCOMPARE(f.status()->textFormat(), Qt::PlainText);
  f.selectProvider(Provider::S3);
  QVERIFY(password->text().isEmpty() && !password->isUndoAvailable());
  QVERIFY(f.line("storageEndpoint")->text().isEmpty());
  f.line("storageEndpoint")->setText("https://example.invalid/bucket");
  f.line("storageRegion")->setText("us-east-1");
  f.line("storageAccessKeyId")->setText("fixture-access-key");
  save->click();
  QCOMPARE(f.section->state().error, Error::Validation);
  QCOMPARE(f.line("storageAccessKeyId")->echoMode(), QLineEdit::Password);
  QCOMPARE(f.line("storageSecretKey")->echoMode(), QLineEdit::Password);
  f.selectProvider(Provider::Dropbox);
  QVERIFY(!save->isVisible() && login->isVisible() && !login->isEnabled());
  QVERIFY(f.line("storageAccessKeyId")->text().isEmpty());
  QVERIFY(f.status()->text().contains("OAuth"));
  QVERIFY(!f.line("storageClientSecret")->isVisible());
  f.selectProvider(Provider::OneDrive);
  auto *custom = f.get<QCheckBox>("storageCustomApp");
  QVERIFY(custom->isVisible() && !custom->isChecked() && !custom->isEnabled());
  QVERIFY(!f.line("storageClientId")->isVisible());
  f.oauth = true;
  f.section->refreshAccess();
  const int beforeMicrosoft = browserCalls;
  login->click();
  QTRY_COMPARE(browserCalls, beforeMicrosoft + 1);
  QCOMPARE(requestedClient, AppCredentials::Microsoft::clientId);
  QCOMPARE(requestedPath, "/consumers/oauth2/v2.0/authorize");
  f.button("cancelStorage")->click();
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  custom->click();
  QVERIFY(f.line("storageClientId")->isVisible());
  f.line("storageClientId")->setText("custom-microsoft");
  login->click();
  QTRY_COMPARE(browserCalls, beforeMicrosoft + 2);
  QCOMPARE(requestedClient, "custom-microsoft");
  QCOMPARE(requestedPath, "/common/oauth2/v2.0/authorize");
  f.button("cancelStorage")->click();
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  auto *privacy = f.get<QLabel>("storagePrivacyPolicy");
  QVERIFY(privacy && !privacy->isVisible());
  f.selectProvider(Provider::GoogleDrive);
  QVERIFY(privacy->isVisible() && privacy->openExternalLinks());
  QVERIFY(privacy->textInteractionFlags().testFlag(Qt::LinksAccessibleByKeyboard));
  QVERIFY(privacy->text().contains("https://zml.aaa000111.top/privacy/"));
  QVERIFY(!custom->isChecked());
  QVERIFY(!f.line("storageClientId")->isVisible());
  QVERIFY(!f.line("storageClientSecret")->isVisible());
  const int beforeDefault = browserCalls;
  login->click();
  QTRY_COMPARE(browserCalls, beforeDefault + 1);
  QCOMPARE(requestedClient, "fixture-google-app");
  QVERIFY(cleanUi(f.page, "fixture-google-secret"));
  f.button("cancelStorage")->click();
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  custom->click();
  QVERIFY(privacy->isVisible());
  QVERIFY(f.line("storageClientSecret")->isVisible());
  f.line("storageClientId")->setText("example-desktop-app");
  login->click();
  QCOMPARE(f.section->state().error, Error::Validation);
  auto *secret = f.line("storageClientSecret");
  secret->setText("fixture-client-secret");
  QCOMPARE(secret->echoMode(), QLineEdit::Password);
  const int initialCalls = browserCalls;
  login->click();
  QTRY_COMPARE(browserCalls, initialCalls + 1);
  QCOMPARE(requestedClient, "example-desktop-app");
  QCOMPARE(f.manager().state(), Phase::Authorizing);
  QVERIFY(f.section->state().dirty && f.section->state().busy);
  QVERIFY(!f.button("discardStorage")->isEnabled());
  QVERIFY(cleanUi(f.page, "fixture-client-secret"));
  f.button("cancelStorage")->click();
  QVERIFY(!f.section->state().busy && f.section->state().dirty);
  QVERIFY(f.manager().accounts().isEmpty());
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  login->click();
  QTRY_COMPARE(browserCalls, initialCalls + 2);
  auto *handler = f.manager().findChild<QOAuthHttpServerReplyHandler *>();
  QVERIFY(handler && handler->isListening());
  QVERIFY(!stateToken.isEmpty());
  // 只模拟拒绝，不提交授权码，不会触发令牌交换。
  handler->callbackReceived(
      {{"state", stateToken}, {"error", "access_denied"}});
  QTRY_VERIFY(!f.section->state().busy);
  QCOMPARE(f.section->state().error, Error::Operation);
  QVERIFY(f.section->state().dirty);
  QVERIFY(login->isEnabled());
  login->click();
  f.oauth = false;
  f.section->refreshAccess();
  QCOMPARE(f.manager().state(), Phase::Ready);
  QVERIFY(!f.section->state().busy && !login->isEnabled());
  f.button("discardStorage")->click();
  QVERIFY(secret->text().isEmpty() && !secret->isUndoAvailable());
  QVERIFY(!QFile::exists(f.file()));
}

void CloudSettingsSectionTest::layoutAndPalette() {
  QTemporaryDir root;
  AppContext context(tempRoot(root));
  auto &manager = context.storageAccounts();
  QVERIFY(manager.save(local(QString(180, 'W'), root.path())));
  QVERIFY(manager.save(local("Local", root.path())));
  const auto initial = QApplication::palette();
  const auto restore = qScopeGuard([&] { QApplication::setPalette(initial); });
  TabManager tabs;
  auto *home = new QWidget;
  auto *page = new SettingsPage;
  QVERIFY(page->registerPage(CloudSettingsSection::makePage(
      context, {[] { return true; }, [] { return true; }, {}})));
  tabs.createTab("首页", home);
  tabs.createTab("设置", page);
  MainWindow window(tabs);
  window.resize(1200, 800);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));
  auto *top = window.findChild<QTabBar *>("launcherTabs");
  QVERIFY(top && top->count() == 2);
  QVERIFY(!page->findChild<CloudSettingsSection *>());
  QTest::mouseClick(top, Qt::LeftButton, Qt::NoModifier,
                    top->tabRect(1).center());
  QTRY_VERIFY(page->isVisible());
  bool hasScale = false;
  const auto scale =
      qEnvironmentVariable("QT_SCALE_FACTOR").toDouble(&hasScale);
  if (hasScale)
    QCOMPARE(window.devicePixelRatioF(), scale);
  auto *section = page->findChild<CloudSettingsSection *>();
  auto *list = page->findChild<QListWidget *>("storageAccountList");
  auto *area = qobject_cast<QScrollArea *>(
      page->findChild<QStackedWidget *>("settingsContent")->currentWidget());
  auto *title = page->findChild<QLabel *>("storageTitle");
  QVERIFY(section && list && title && area);
  QVERIFY(section->findChildren<QScrollArea *>().isEmpty());
  QVERIFY(section->findChildren<QTabBar *>().isEmpty());
  const auto preview = [&window](const QString &name) {
    QCoreApplication::processEvents();
    if (qEnvironmentVariableIsSet("ZML_CLOUD_PREVIEW"))
      QVERIFY(window.grab().save(name + ".png"));
  };
  QTRY_VERIFY(title->mapTo(section, QPoint{}).x() >
              list->mapTo(section, list->rect().topRight()).x());
  QTRY_COMPARE(area->horizontalScrollBar()->maximum(), 0);
  QTRY_VERIFY(section->findChild<QLabel *>("storageSummary")
                  ->text()
                  .contains(QChar(0x2026)));
  preview("cloud-before");
  list->setCurrentRow(1);
  section->findChild<QPushButton *>("checkStorage")->click();
  QTRY_VERIFY(!section->state().busy);
  preview("cloud-wide");
  window.resize(720, 480);
  QTRY_VERIFY(title->mapTo(section, QPoint{}).y() >
              list->mapTo(section, list->rect().bottomLeft()).y());
  QTRY_COMPARE(area->horizontalScrollBar()->maximum(), 0);
  auto *probe = section->findChild<QPushButton *>("checkStorage");
  QTRY_VERIFY(area->viewport()->rect().contains(
      probe->mapTo(area->viewport(), probe->rect().center())));
  preview("cloud-narrow");
  auto *editor = section->findChild<QPushButton *>("addStorage");
  editor->click();
  auto *provider = section->findChild<QComboBox *>("storageProvider");
  provider->setCurrentIndex(provider->findData(Provider::S3));
  auto *name = section->findChild<QLineEdit *>("storageName");
  name->setText("S3");
  QTRY_COMPARE(area->horizontalScrollBar()->maximum(), 0);
  QTRY_VERIFY(area->verticalScrollBar()->maximum() > 0);
  const auto sheet = window.styleSheet();
  auto dark = initial;
  for (auto role : {QPalette::Window, QPalette::Button, QPalette::Base})
    dark.setColor(role, QColor("#202328"));
  for (auto role : {QPalette::WindowText, QPalette::ButtonText, QPalette::Text})
    dark.setColor(role, QColor("#ededed"));
  QApplication::setPalette(dark);
  QTRY_VERIFY(sheet != window.styleSheet());
  QTRY_COMPARE(name->palette().color(QPalette::Base),
               zml::test::fieldFill(dark));
  QCOMPARE(name->text(), "S3");
  auto *endpoint = section->findChild<QLineEdit *>("storageEndpoint");
  QVERIFY(endpoint->palette().color(QPalette::PlaceholderText).lightness() >
          endpoint->palette().color(QPalette::Base).lightness());
  auto *save = section->findChild<QPushButton *>("saveStorage");
  area->ensureWidgetVisible(save);
  QTRY_VERIFY(area->viewport()->rect().contains(
      save->mapTo(area->viewport(), save->rect().center())));
  preview("cloud-dark");
  window.resize(1200, 800);
  QTRY_VERIFY(area->viewport()->width() > 700);
  preview("cloud-editor");
  connect(page, &SettingsPage::closeBlocked, page,
          [&] { tabs.selectTab(page); });
  auto *bar = window.findChild<QWidget *>("launcherBar");
  QVERIFY(bar);
  QToolButton *close = nullptr, *minimize = nullptr;
  for (auto *control : bar->findChildren<QToolButton *>()) {
    if (control->accessibleName() == "最小化")
      minimize = control;
    if (control->accessibleName() == "关闭")
      close = control;
  }
  QVERIFY(close && minimize);
  if (QApplication::platformName() == "offscreen") {
    const auto origin = window.pos();
    const auto start = bar->rect().center();
    QTest::mousePress(bar, Qt::LeftButton, Qt::NoModifier, start);
    QTest::mouseMove(bar, start + QPoint(18, 6));
    QTest::mouseRelease(bar, Qt::LeftButton, Qt::NoModifier, start);
    QVERIFY(window.pos() != origin);
  }
  QTest::mouseClick(minimize, Qt::LeftButton);
  QTRY_VERIFY(window.isMinimized());
  window.showNormal();
  QTRY_VERIFY(!window.isMinimized());
  QTest::mouseClick(top, Qt::LeftButton, Qt::NoModifier,
                    top->tabRect(0).center());
  QVERIFY(home->isVisible());
  QSignalSpy blocked(page, &SettingsPage::closeBlocked);
  QTest::mouseClick(close, Qt::LeftButton);
  QTRY_VERIFY(section->isVisible());
  QCOMPARE(blocked.size(), 1);
  QCOMPARE(blocked.first().first().toString(), "cloud");
  QCOMPARE(name->text(), "S3");
  section->findChild<QPushButton *>("discardStorage")->click();
  QTest::mouseClick(close, Qt::LeftButton);
  QTRY_VERIFY(!window.isVisible());
}

void CloudSettingsSectionTest::unavailableKeychain() {
#ifdef Q_OS_LINUX
  QVERIFY(qEnvironmentVariable("DBUS_SESSION_BUS_ADDRESS").endsWith("/no-bus"));
  Fixture f;
  QVERIFY(f.open());
  f.newDav("https://example.invalid/storage");
  auto *save = f.button("saveStorage");
  save->click();
  QTRY_VERIFY(!f.section->state().busy);
  QCOMPARE(f.section->state().error, Error::Save);
  QVERIFY(f.section->state().dirty && save->isEnabled());
  QVERIFY(!f.line("storagePassword")->text().isEmpty());
  QVERIFY(f.manager().accounts().isEmpty());
  QVERIFY(!QFile::exists(f.file()));
  QVERIFY(cleanUi(f.page, "fixture-password"));
  f.button("discardStorage")->click();
  QVERIFY(f.line("storagePassword")->text().isEmpty());
  QVERIFY(f.page.pendingPageKeys().isEmpty());
#else
  QSKIP("The unavailable Secret Service fixture is Linux-only");
#endif
}

void CloudSettingsSectionTest::privateKeychainAndLoopback() {
  if (!qEnvironmentVariableIsSet("ZML_CLOUD_TEST_CA"))
    QSKIP("Requires private Secret Service and loopback TLS");
  const auto url = qEnvironmentVariable("ZML_CLOUD_TEST_URL");
  QCOMPARE(QUrl(url).host(), "127.0.0.1");
  QCOMPARE(QUrl(url).scheme(), "https");
  const auto certs =
      QSslCertificate::fromPath(qEnvironmentVariable("ZML_CLOUD_TEST_CA"));
  QCOMPARE(certs.size(), 1);
  auto ssl = QSslConfiguration::defaultConfiguration();
  ssl.setCaCertificates(certs);
  QSslConfiguration::setDefaultConfiguration(ssl);
  Fixture f;
  QVERIFY(f.open());
  auto *save = f.button("saveStorage");
  auto *check = f.button("checkStorage");
  auto *edit = f.button("editStorage");
  auto *discard = f.button("discardStorage");
  auto *cancel = f.button("cancelStorage");
  auto &manager = f.manager();
  f.newDav(url + "/dav/");
  save->click();
  QCOMPARE(manager.state(), Phase::Saving);
  QVERIFY(f.section->state().dirty && f.section->state().busy);
  QVERIFY(!cancel->isVisible() && !discard->isEnabled());
  QVERIFY(!f.page.close());
  QTRY_VERIFY(!f.section->state().busy);
  QCOMPARE(f.section->state().error, Error::None);
  QCOMPARE(manager.accounts().size(), 1);
  const auto dav = manager.defaultAccountId();
  QVERIFY(!dav.isNull());
  QVERIFY(f.line("storagePassword")->text().isEmpty());
  QVERIFY(manager.accounts().first().password.isEmpty());
  edit->click();
  QVERIFY(f.line("storagePassword")->text().isEmpty());
  f.line("storageName")->setText("New NAS");
  save->click();
  QTRY_VERIFY(!f.section->state().busy);
  QCOMPARE(manager.accounts().first().name, "New NAS");
  check->click();
  QTRY_VERIFY(!f.section->state().busy);
  const auto report = manager.capabilities(dav);
  QVERIFY(report);
  QCOMPARE(report->support(Capability::List), Support::Advertised);
  QCOMPARE(report->support(Capability::Upload), Support::Unsupported);
  QCOMPARE(report->availableBytes.value_or(0), 2048);
  edit->click();
  f.line("storageUsername")->setText("changed");
  save->click();
  QCOMPARE(f.section->state().error, Error::Validation);
  QCOMPARE(manager.accounts().first().username, "mock-user");
  discard->click();

  // 共享服务只换凭据时元数据没有变化，仍需拒绝覆盖当前草稿。
  edit->click();
  f.line("storageName")->setText("Stale");
  auto changed = manager.accounts().first();
  changed.password = "fixture-refused";
  QVERIFY(manager.save(changed));
  QTRY_COMPARE(manager.state(), Phase::Ready);
  QVERIFY(f.section->state().dirty && !save->isEnabled());
  discard->click();
  check->click();
  QTRY_VERIFY(!f.section->state().busy);
  QCOMPARE(f.section->state().error, Error::Operation);
  QVERIFY(!manager.capabilities(dav));
  QVERIFY(f.status()->text().contains("权限"));
  QVERIFY(cleanUi(f.page, "denied-response"));
  edit->click();
  f.line("storagePassword")->setText("fixture-password");
  save->click();
  QTRY_VERIFY(!f.section->state().busy);
  QCOMPARE(f.section->state().error, Error::None);

  f.button("addStorage")->click();
  f.selectProvider(Provider::S3);
  f.line("storageName")->setText("Test S3");
  f.line("storageEndpoint")->setText(url + "/bucket");
  f.line("storageRegion")->setText("us-east-1");
  f.line("storageAccessKeyId")->setText("fixture-id");
  f.line("storageSecretKey")->setText("fixture-secret");
  save->click();
  QTRY_VERIFY(!f.section->state().busy);
  QCOMPARE(manager.accounts().size(), 2);
  const auto bucket = manager.accounts().last().uuid;
  check->click();
  QTRY_VERIFY(!f.section->state().busy);
  const auto listing = manager.capabilities(bucket);
  QVERIFY(listing);
  QCOMPARE(listing->support(Capability::List), Support::Verified);
  QCOMPARE(listing->support(Capability::Upload), Support::Unknown);
  QCOMPARE(listing->support(Capability::Download), Support::Unknown);

  StorageAccount oauth;
  oauth.provider = Provider::OneDrive;
  oauth.name = "Drive";
  oauth.clientId = "example-application";
  oauth.grantedScopes = {"Files.ReadWrite.AppFolder", "untrusted-scope"};
  oauth.refreshToken = "fixture-refresh";
  QVERIFY(manager.save(oauth));
  QTRY_COMPARE(manager.state(), Phase::Ready);
  QCOMPARE(manager.accounts().size(), 3);
  f.list()->setCurrentRow(2);
  auto *summary = f.get<QLabel>("storageSummary");
  QVERIFY(summary->text().contains("读写应用文件夹"));
  QVERIFY(!summary->text().contains("untrusted-scope"));
  check->click();
  choose(QMessageBox::No);
  QCOMPARE(manager.state(), Phase::Ready);
  edit->click();
  QVERIFY(save->isVisible());
  f.line("storageClientId")->setText("different");
  QVERIFY(!save->isVisible());
  discard->click();

  const auto json = readFile(f.file());
  QVERIFY(!json.isEmpty());
  for (const auto *secret :
       {"fixture-password", "fixture-id", "fixture-secret", "fixture-refresh",
        "password", "accessKeyId", "secretAccessKey", "refreshToken"}) {
    QVERIFY(!json.contains(secret));
    QVERIFY(cleanUi(f.page, secret));
  }
  {
    AppContext restarted(tempRoot(f.root));
    SettingsPage page;
    QVERIFY(page.registerPage(CloudSettingsSection::makePage(
        restarted, {[] { return true; }, {}, {}})));
    page.show();
    auto &again = restarted.storageAccounts();
    QTRY_COMPARE(again.state(), Phase::Ready);
    QCOMPARE(again.accounts().size(), 3);
    QCOMPARE(again.defaultAccountId(), dav);
    page.findChild<QPushButton *>("checkStorage")->click();
    QTRY_COMPARE(again.state(), Phase::Ready);
    QVERIFY(again.capabilities(dav));
    auto *list = page.findChild<QListWidget *>("storageAccountList");
    list->setCurrentRow(1);
    page.findChild<QPushButton *>("checkStorage")->click();
    QTRY_COMPARE(again.state(), Phase::Ready);
    QVERIFY(again.capabilities(bucket));
    list->setCurrentRow(2);
    QVERIFY(!page.findChild<QPushButton *>("checkStorage")->isEnabled());
  }
  f.list()->setCurrentRow(0);
  f.button("removeStorage")->click();
  choose(QMessageBox::Yes);
  QTRY_VERIFY(!f.section->state().busy);
  QCOMPARE(manager.accounts().size(), 2);
  QCOMPARE(manager.defaultAccountId(), bucket);
  QVERIFY(!QFile::exists(f.context.launcherConfig));
}

int main(int argc, char **argv) {
  QTemporaryDir home;
  if (!home.isValid())
    return 1;
  const bool isolated = qEnvironmentVariableIsSet("ZML_CLOUD_TEST_CA");
  if (!isolated) {
    for (auto *name : {"HOME", "XDG_DATA_HOME", "XDG_CONFIG_HOME",
                       "XDG_CACHE_HOME", "XDG_RUNTIME_DIR"})
      qputenv(name, home.path().toUtf8());
    qputenv("DBUS_SESSION_BUS_ADDRESS",
            "unix:path=" + home.path().toUtf8() + "/no-bus");
    qputenv("XDG_CURRENT_DESKTOP", "GNOME");
  } else if (!qEnvironmentVariableIsSet("DBUS_SESSION_BUS_ADDRESS") ||
             qEnvironmentVariable("ZML_CLOUD_TEST_CA") !=
                 QDir::home().filePath("server.crt")) {
    return 2;
  }
  QStandardPaths::setTestModeEnabled(true);
  QApplication app(argc, argv);
  app.setQuitOnLastWindowClosed(false);
  QNetworkProxy::setApplicationProxy(QNetworkProxy::NoProxy);
  CloudSettingsSectionTest test;
  return QTest::qExec(&test, argc, argv);
}
#include "CloudSettingsSectionTest.moc"
