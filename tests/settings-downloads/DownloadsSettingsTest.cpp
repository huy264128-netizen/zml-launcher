#include "../FieldFill.hpp"
#include "../resources/MockApi.hpp"
#include "AppContext/AppContext.hpp"
#include "Download/DownloadManager.hpp"
#include "Gui/DownloadCenterWidget.hpp"
#include "Gui/DownloadsSettingsSection.hpp"
#include "Gui/MirrorSettingsSection.hpp"
#include "Download/MirrorRanker.hpp"
#include <QCheckBox>
#include <QTabBar>
#include "Gui/MainWindow.hpp"
#include "Gui/TabManager.hpp"
#include "ModSource/CurseForgeSource.hpp"
#include <QNetworkProxy>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTest>

namespace {
using Section = DownloadsSettingsSection;
using Mirrors = MirrorSettingsSection;
using Error = SettingsSection::Error;

class FakeDownloads final : public DownloadManager {
public:
  int current = 6;
  int writes = 0;
  bool reject = false;
  bool ignore = false;

  DownloadTaskPtr download(QStringList, QString, QString) override {
    QTest::qFail("Unexpected task submission.", __FILE__, __LINE__);
    return {};
  }
  void refreshTask(const DownloadTaskPtr &) override {
    QFAIL("Unexpected task polling.");
  }
  int concurrency() const override { return current; }
  bool setConcurrency(int value) override {
    ++writes;
    if (reject || value < 1 || value > DownloadManager::maxConcurrency)
      return false;
    if (!ignore)
      publish(value);
    return true;
  }
  void publish(int value) {
    current = value;
    emit concurrencyChanged(value);
  }
};

struct Form {
  explicit Form(SettingsPage &page)
      : section(page.findChild<Section *>()),
        limit(page.findChild<QSpinBox *>("settingsDownloadConcurrency")),
        retry(page.findChild<QPushButton *>("downloadsCheckAccess")),
        access(page.findChild<QLabel *>("downloadsAccessNotice")),
        concurrency(page.findChild<QLabel *>("downloadsLimitNotice")) {}
  bool valid() const { return section && limit && retry && access && concurrency; }
  Section *section;
  QSpinBox *limit;
  QPushButton *retry;
  QLabel *access, *concurrency;
};

struct KeyForm {
  explicit KeyForm(SettingsPage &page)
      : section(page.findChild<Mirrors *>()),
        input(page.findChild<QLineEdit *>("downloadsSessionKey")),
        use(page.findChild<QPushButton *>("downloadsUseKey")),
        discard(page.findChild<QPushButton *>("downloadsDiscardKey")),
        clear(page.findChild<QPushButton *>("downloadsClearKey")),
        status(page.findChild<QLabel *>("downloadsKeyStatus")) {
    if (section) section->selectService("curseforge");
  }
  bool valid() const { return section && input && use && discard && clear && status; }
  Mirrors *section;
  QLineEdit *input;
  QPushButton *use, *discard, *clear;
  QLabel *status;
};

SettingsPage::Page otherPage() {
  return {"other", "其他", {}, 10, [](QWidget *parent) {
            return new SettingsSection(SettingsSection::SaveMode::Managed,
                                       parent);
          }};
}

bool allow() { return true; }
} // namespace

class DownloadsSettingsTest final : public QObject {
  Q_OBJECT
signals:
  void accessChanged();
  void sessionChanged();

private slots:
  void init() { QVERIFY(!CurseForgeSource::configured()); }
  void cleanup() {
    zml::sources::MirrorRanker::probeFixture = {};
    CurseForgeSource::setFixturePort(0);
    QVERIFY(CurseForgeSource::setSessionKey({}));
  }
  void factoryAndCenter();
  void mirrorOrder();
  void mirrorStartupRanking();
  void mirrorRankingOverrides();
  void refusalAndRetry();
  void authorizationAndDraft();
  void missingServiceAndUnsupportedBackend();
  void sessionKeyAndConfiguration();
  void invalidKeyAndExternalChanges();
  void hostLayoutAndClose();
};

void DownloadsSettingsTest::factoryAndCenter() {
  FakeDownloads manager;
  DownloadCenterWidget center(manager);
  auto *peer = center.findChild<QSpinBox *>("downloadConcurrency");
  QVERIFY(peer);
  int queries = 0;
  int bindings = 0;
  QPointer<Section> section;
  {
    SettingsPage page;
    auto downloads = Section::page(
        manager,
        [&] {
          ++queries;
          return true;
        },
        [&](Section &created) {
          section = &created;
          ++bindings;
        });
    QCOMPARE(downloads.key, "downloads");
    QCOMPARE(downloads.title, "下载与网络");
    QCOMPARE(downloads.order, 40);
    QVERIFY(!downloads.icon.isNull());
    QVERIFY(page.registerPage(std::move(downloads)));
    QVERIFY(page.registerPage(otherPage()));
    QCOMPARE(page.pageKeys(), QStringList({"other", "downloads"}));
    QVERIFY(page.selectPage("downloads"));
    QCOMPARE(queries, 0);
    QCOMPARE(bindings, 0);
    page.show();
    QTRY_VERIFY(section && section->isVisible());
    Form form(page);
    QVERIFY(form.valid());
    QVERIFY(!page.findChild<QLineEdit *>("downloadsSessionKey"));
    QCOMPARE(section->saveMode(), SettingsSection::SaveMode::Managed);
    QVERIFY(section->canWrite());
    QVERIFY(page.findChild<QPushButton *>("settingsApply")->isHidden());
    QVERIFY(page.findChild<QPushButton *>("settingsDiscard")->isHidden());
    QCOMPARE(form.limit->minimum(), 1);
    QCOMPARE(form.limit->maximum(), DownloadManager::maxConcurrency);
    QVERIFY(!form.limit->keyboardTracking());
    QCOMPARE(form.limit->value(), manager.current);
    QVERIFY(form.concurrency->text().contains("本次运行"));
    QSignalSpy changes(form.limit, &QSpinBox::valueChanged);
    manager.publish(11);
    QCOMPARE(peer->value(), 11);
    QCOMPARE(form.limit->value(), 11);
    page.refreshCurrentPage();
    QCOMPARE(changes.count(), 0);
    QCOMPARE(manager.writes, 0);

    form.limit->setValue(1);
    QCOMPARE(manager.current, 1);
    QCOMPARE(peer->value(), 1);
    QCOMPARE(manager.writes, 1);
    peer->setValue(DownloadManager::maxConcurrency);
    QCOMPARE(form.limit->value(), DownloadManager::maxConcurrency);
    QCOMPARE(manager.writes, 2);
    QCOMPARE(changes.count(), 1);

    form.limit->setFocus();
    form.limit->selectAll();
    QTest::keyClicks(form.limit, "12");
    QCOMPARE(manager.writes, 2);
    QTest::keyClick(form.limit, Qt::Key_Return);
    QCOMPARE(manager.current, 12);
    QCOMPARE(manager.writes, 3);
    QVERIFY(page.pendingPageKeys().isEmpty());
    QVERIFY(page.selectPage("other"));
    manager.current = 3;
    QVERIFY(page.selectPage("downloads"));
    QCOMPARE(form.limit->value(), 3);
    QCOMPARE(manager.writes, 3);
    QCOMPARE(bindings, 1);
    QCOMPARE(page.findChild<Section *>(), section.data());
    QVERIFY(manager.tasks().isEmpty());
  }
  QVERIFY(!section);
  manager.publish(14);
  QCOMPARE(peer->value(), 14);
}

void DownloadsSettingsTest::refusalAndRetry() {
  FakeDownloads manager;
  SettingsPage page;
  QVERIFY(page.registerPage(Section::page(manager, allow)));
  page.show();
  Form form(page);
  QVERIFY(form.valid());
  manager.reject = true;
  form.limit->setValue(8);
  QCOMPARE(form.limit->value(), 6);
  QCOMPARE(manager.current, 6);
  QCOMPARE(manager.writes, 1);
  QCOMPARE(form.section->state().error, Error::Save);
  QVERIFY(form.concurrency->isVisible());
  QVERIFY(form.concurrency->text().contains("重试"));
  QVERIFY(form.limit->isEnabled());
  QVERIFY(page.pendingPageKeys().isEmpty());
  manager.reject = false;
  manager.ignore = true;
  form.limit->setValue(8);
  QCOMPARE(form.limit->value(), 6);
  QCOMPARE(manager.writes, 2);
  QCOMPARE(form.section->state().error, Error::Save);
  manager.ignore = false;
  // 未收到通知时也不能用旧界面覆盖刚发生的并发调整。
  manager.current = 13;
  form.limit->setValue(9);
  QCOMPARE(manager.writes, 2);
  QCOMPARE(form.limit->value(), 13);
  QCOMPARE(form.section->state().error, Error::Save);
  form.limit->setValue(9);
  QCOMPARE(manager.current, 9);
  QCOMPARE(manager.writes, 3);
  QCOMPARE(form.section->state().error, Error::None);
}

void DownloadsSettingsTest::authorizationAndDraft() {
  FakeDownloads manager;
  bool allowed = false;
  SettingsPage page;
  QVERIFY(page.registerPage(Section::page(
      manager, [&] { return allowed; },
      [this](Section &s) {
        connect(this, &DownloadsSettingsTest::accessChanged, &s,
                &Section::refreshAvailability);
      })));
  QVERIFY(page.registerPage(otherPage()));
  QVERIFY(page.selectPage("downloads"));
  page.show();
  Form form(page);
  QVERIFY(form.valid());
  QVERIFY(!form.section->canWrite());
  QVERIFY(!form.limit->isEnabled());
  QVERIFY(form.access->isVisible() && form.retry->isVisible());
  form.limit->setValue(4);
  QCOMPARE(form.limit->value(), manager.current);
  QCOMPARE(manager.writes, 0);
  allowed = true;
  form.retry->click();
  QVERIFY(form.limit->isEnabled());
  QVERIFY(!form.access->isVisible() && !form.retry->isVisible());
  form.limit->setFocus();
  form.limit->selectAll();
  QTest::keyClicks(form.limit, "12");
  allowed = false;
  emit accessChanged();
  QCOMPARE(manager.writes, 0);
  QCOMPARE(form.limit->value(), manager.current);
  QCOMPARE(form.limit->text(), form.limit->locale().toString(manager.current));
  allowed = true;
  emit accessChanged();
  // 不发送权限通知。每种提交都要在操作前重新查询。
  allowed = false;
  form.limit->setValue(9);
  QCOMPARE(manager.writes, 0);
  QCOMPARE(form.limit->value(), manager.current);
  QVERIFY(!form.section->canWrite());
  allowed = true;
  emit accessChanged();
  QTemporaryDir profile;
  QVERIFY(page.registerPage(Mirrors::page(QDir(profile.path()), [&] { return allowed; },
      [this](Mirrors &section) {
        connect(this, &DownloadsSettingsTest::accessChanged, &section, &Mirrors::refreshAvailability);
      })));
  QVERIFY(page.selectPage("mirrors"));
  KeyForm key(page);
  QVERIFY(key.valid());
  QTest::keyClicks(key.input, "draft");
  QCOMPARE(page.pendingPageKeys(), QStringList{"mirrors"});
  QVERIFY(key.use->isEnabled());
  QSignalSpy refresh(key.section, &Mirrors::refreshRequested);
  QVERIFY(page.selectPage("other"));
  manager.publish(14);
  QVERIFY(page.selectPage("mirrors"));
  page.refreshCurrentPage();
  QCOMPARE(refresh.count(), 0);
  QCOMPARE(form.limit->value(), 14);
  QVERIFY(key.input->text() == "draft");
  form.limit->setValue(7);
  QCOMPARE(manager.current, 7);
  QVERIFY(key.section->state().dirty);
  QVERIFY(!CurseForgeSource::configured());
  allowed = false;
  key.use->click();
  QVERIFY(!CurseForgeSource::configured());
  QVERIFY(!key.section->canWrite());
  QVERIFY(key.discard->isEnabled());
  QVERIFY(!key.input->isEnabled() && !key.use->isEnabled());
  QVERIFY(key.input->text() == "draft");
  key.discard->click();
  QVERIFY(key.input->text().isEmpty());
  QVERIFY(page.pendingPageKeys().isEmpty());
  QCOMPARE(manager.current, 7);

  allowed = true;
  emit accessChanged();
  key.input->setText("mock-token");
  key.use->click();
  QVERIFY(CurseForgeSource::configured() && key.clear->isEnabled());
  allowed = false;
  key.clear->click();
  QVERIFY(CurseForgeSource::configured());
  QVERIFY(!key.clear->isEnabled());
  allowed = true;
  emit accessChanged();
  key.input->setText("other-key");
  allowed = false;
  emit accessChanged();
  QVERIFY(!key.use->isEnabled() && key.discard->isEnabled());
  key.discard->click();
  QVERIFY(CurseForgeSource::configured());
  QVERIFY(page.pendingPageKeys().isEmpty());
}

void DownloadsSettingsTest::missingServiceAndUnsupportedBackend() {
  {
    auto backend = std::make_unique<FakeDownloads>();
    SettingsPage page;
    QVERIFY(page.registerPage(Section::page(*backend, allow)));
    backend.reset();
    page.show();
    Form form(page);
    QVERIFY(form.valid());
    QCOMPARE(form.section->state().error, Error::Load);
    QVERIFY(!form.limit->isEnabled());
    QVERIFY(form.access->isVisible() && form.access->text().contains("不可用"));
  }
  {
    FakeDownloads backend;
    SettingsPage page;
    QVERIFY(page.registerPage(Section::page(backend, {})));
    page.show();
    Form form(page);
    QVERIFY(form.valid());
    QVERIFY(!form.section->canWrite());
    QVERIFY(form.access->text().contains("权限"));
    QVERIFY(!form.limit->isEnabled());
  }
  auto manager = std::make_unique<FakeDownloads>();
  manager->current = 0;
  SettingsPage page;
  QVERIFY(page.registerPage(Section::page(*manager, allow)));
  page.show();
  Form form(page);
  QVERIFY(form.valid());
  QVERIFY(!form.limit->isVisible() && !form.limit->isEnabled());
  QVERIFY(form.concurrency->text().contains("不支持"));
  manager->publish(DownloadManager::maxConcurrency + 1);
  QVERIFY(!form.limit->isVisible());
  manager->publish(8);
  QVERIFY(form.limit->isVisible() && form.limit->isEnabled());
  QCOMPARE(form.limit->value(), 8);
  QCOMPARE(manager->writes, 0);
  manager.reset();
  QCOMPARE(form.section->state().error, Error::Load);
  QVERIFY(!form.section->canWrite() && !form.limit->isEnabled());
  QVERIFY(page.close());
}

void DownloadsSettingsTest::mirrorOrder() {
  using namespace zml::sources;
  QTemporaryDir profile;
  QVERIFY(profile.isValid());
  QDir dir(profile.path());
  const auto restore = qScopeGuard([] {
    for (const auto &service : services)
      Routes::setEnabled(service.platform, {"official"});
  });
  SettingsPage page;
  QVERIFY(page.registerPage(Mirrors::page(dir, allow)));
  for (const auto &service : services)
    QCOMPARE(Routes::enabled(service.platform), QStringList({"official", service.mirror}));
  QVERIFY(CurseForgeSource::available() && !CurseForgeSource::configured());
  QVERIFY(!dir.exists("mirrorSources.json"));
  page.show();
  auto *section = page.findChild<Mirrors *>();
  auto *tabs = page.findChild<QTabBar *>("mirrorServices");
  auto *list = page.findChild<QListWidget *>("mirrorPriority");
  auto *up = page.findChild<QPushButton *>("mirrorUp");
  auto *down = page.findChild<QPushButton *>("mirrorDown");
  QVERIFY(section && tabs && list && up && down);
  QCOMPARE(tabs->count(), 9);
  QSignalSpy changes(section, &Mirrors::sourceChanged);
  for (const auto &service : services) {
    section->selectService(service.id);
    QCOMPARE(tabs->tabData(tabs->currentIndex()).toString(), service.id);
    QCOMPARE(list->count(), 2);
    QCOMPARE(list->item(0)->checkState(), Qt::Checked);
    QCOMPARE(list->item(1)->checkState(), Qt::Checked);
    list->item(1)->setCheckState(Qt::Unchecked);
    QCOMPARE(Routes::enabled(service.platform), QStringList({"official"}));
    list->item(0)->setCheckState(Qt::Unchecked);
    QCOMPARE(list->item(0)->checkState(), Qt::Checked);
    list->item(1)->setCheckState(Qt::Checked);
    QCOMPARE(Routes::enabled(service.platform), QStringList({"official", service.mirror}));
    up->click();
    QCOMPARE(Routes::enabled(service.platform), QStringList({service.mirror, "official"}));
    down->click();
    QCOMPARE(Routes::enabled(service.platform), QStringList({"official", service.mirror}));
    up->click();
    list->item(1)->setCheckState(Qt::Unchecked);
    QCOMPARE(Routes::enabled(service.platform), QStringList({service.mirror}));
  }
  QCOMPARE(changes.count(), 6 * tabs->count());
  QVERIFY(CurseForgeSource::available() && !CurseForgeSource::configured());
  for (const auto &service : services)
    Routes::setEnabled(service.platform, {"official"});
  SettingsPage reopened;
  QVERIFY(reopened.registerPage(Mirrors::page(dir, allow)));
  for (const auto &service : services)
    QCOMPARE(Routes::enabled(service.platform), QStringList({service.mirror}));
  reopened.show();
  list = reopened.findChild<QListWidget *>("mirrorPriority");
  QCOMPARE(list->item(0)->data(Qt::UserRole).toString(), "bmclapi");
  QCOMPARE(list->item(1)->checkState(), Qt::Unchecked);
  QVERIFY(!dir.exists("launcher.json"));
  QVERIFY(dir.rename("mirrorSources.json", "saved.json"));
  QVERIFY(dir.mkdir("mirrorSources.json"));
  list->item(1)->setCheckState(Qt::Checked);
  QCOMPARE(list->item(1)->checkState(), Qt::Unchecked);
  QCOMPARE(Routes::enabled(Platform::Minecraft), QStringList({"bmclapi"}));
}

void DownloadsSettingsTest::mirrorStartupRanking() {
  using namespace zml::sources;
  QTemporaryDir profile;
  QVERIFY(profile.isValid());
  QDir dir(profile.path());
  QStringList probes;
  MirrorRanker::probeFixture = [&](const QString &host, QObject *, auto finish) {
    probes.append(host);
    if (host == bmclHost)
      finish(32);
    else if (host == "resources.download.minecraft.net")
      finish(12);
    else if (host == "libraries.minecraft.net")
      finish(32);
    else if (host == "api.modrinth.com")
      finish(-1);
    else if (host == mcimHost)
      finish(70);
    else
      finish(60);
  };

  {
    SettingsPage page;
    QVERIFY(page.registerPage(Mirrors::page(dir, allow)));
    // 尚未打开设置页，先用配置顺序；同一主机仅发起一次握手。
    QVERIFY(probes.isEmpty());
    QCOMPARE(Routes::enabled(Platform::Minecraft).first(), "official");
    QTRY_COMPARE(probes.size(), 11);
    QCOMPARE(probes.count(bmclHost), 1);
    QCOMPARE(probes.count(mcimHost), 1);
    QVERIFY(!page.findChild<Mirrors *>());
    QCOMPARE(Routes::enabled(Platform::Minecraft), QStringList({"bmclapi", "official"}));
    QCOMPARE(Routes::enabled(Platform::Assets).first(), "official");
    QCOMPARE(Routes::enabled(Platform::Libraries).first(), "official");
    QCOMPARE(Routes::enabled(Platform::Modrinth), QStringList({"mcim", "official"}));
    QCOMPARE(Routes::enabled(Platform::CurseForge).first(), "official");
    QCOMPARE(fileUrls({"https://piston-meta.mojang.com/mc/game/version_manifest_v2.json"}).first(),
             "https://bmclapi2.bangbang93.com/mc/game/version_manifest_v2.json");
    QVERIFY(!dir.exists("mirrorSources.json") && !dir.exists("mirrorPolicy.json"));

    page.show();
    auto *toggle = page.findChild<QCheckBox *>("mirrorAutoRank");
    auto *list = page.findChild<QListWidget *>("mirrorPriority");
    QVERIFY(toggle && toggle->isChecked() && list);
    QCOMPARE(list->item(0)->data(Qt::UserRole).toString(), "bmclapi");
    QVERIFY(list->item(0)->text().contains("32 ms"));
    QVERIFY(list->item(1)->text().contains("60 ms"));
    QVERIFY(dir.mkdir("mirrorPolicy.json"));
    toggle->click();
    QVERIFY(toggle->isChecked());
    QCOMPARE(Routes::enabled(Platform::Minecraft).first(), "bmclapi");
    QVERIFY(dir.rmdir("mirrorPolicy.json"));
    toggle->click();
    QVERIFY(!toggle->isChecked());
    QCOMPARE(list->item(0)->data(Qt::UserRole).toString(), "official");
    QVERIFY(!list->item(0)->text().contains("ms"));
    for (const auto &service : services)
      QCOMPARE(Routes::enabled(service.platform), QStringList({"official", service.mirror}));
    QVERIFY(!dir.exists("mirrorSources.json"));
  }
  probes.clear();
  SettingsPage reopened;
  QVERIFY(reopened.registerPage(Mirrors::page(dir, allow)));
  reopened.show();
  QCoreApplication::processEvents();
  auto *toggle = reopened.findChild<QCheckBox *>("mirrorAutoRank");
  QVERIFY(toggle && !toggle->isChecked());
  QVERIFY(probes.isEmpty());
  toggle->click();
  QTRY_COMPARE(Routes::enabled(Platform::Minecraft).first(), "bmclapi");
  auto *list = reopened.findChild<QListWidget *>("mirrorPriority");
  QCOMPARE(list->currentItem()->data(Qt::UserRole).toString(), "official");
  QCOMPARE(list->currentRow(), 1);
  list->item(0)->setCheckState(Qt::Unchecked);
  QCOMPARE(Routes::enabled(Platform::Minecraft), QStringList({"official"}));
  QCOMPARE(list->item(0)->data(Qt::UserRole).toString(), "official");
  QFile file(dir.filePath("mirrorSources.json"));
  QVERIFY(file.open(QIODevice::ReadOnly));
  const auto entries = QJsonDocument::fromJson(file.readAll()).array();
  for (const auto &entry : entries)
    QCOMPARE(entry.toObject().value("order").toArray().first().toString(), "official");
}

void DownloadsSettingsTest::mirrorRankingOverrides() {
  using namespace zml::sources;
  QTemporaryDir profile;
  QVERIFY(profile.isValid());
  QDir dir(profile.path());
  QFile file(dir.filePath("mirrorSources.json"));
  QVERIFY(file.open(QIODevice::WriteOnly));
  file.write(R"([
    {"service":"minecraft","order":["official","bmclapi"],"enabled":["official","bmclapi"]},
    {"service":"assets","order":["official","bmclapi"],"enabled":["official","bmclapi"]},
    {"service":"libraries","order":["official","bmclapi"],"enabled":["official"]},
    {"service":"modrinth","order":["mcim","official"],"enabled":["mcim","official"]}
  ])");
  file.close();
  QMap<QString, QPointer<QObject>> pending;
  MirrorRanker::probeFixture = [&](const QString &host, QObject *owner, auto finish) {
    pending.insert(host, owner);
    if (host == bmclHost)
      finish(28);
    else if (host == mcimHost || host == "api.modrinth.com")
      finish(-1);
  };
  SettingsPage page;
  QVERIFY(page.registerPage(Mirrors::page(dir, allow)));
  page.show();
  QTRY_COMPARE(pending.size(), 5);
  QVERIFY(!pending.contains("libraries.minecraft.net"));
  QVERIFY(!pending.contains("api.curseforge.com"));
  QCOMPARE(Routes::enabled(Platform::Modrinth), QStringList({"mcim", "official"}));
  auto *list = page.findChild<QListWidget *>("mirrorPriority");
  auto *down = page.findChild<QPushButton *>("mirrorDown");
  auto *toggle = page.findChild<QCheckBox *>("mirrorAutoRank");
  QVERIFY(list && down && toggle && toggle->isChecked());
  QVERIFY(list->item(0)->text().contains("测速中"));
  down->click();
  QCOMPARE(Routes::enabled(Platform::Minecraft).first(), "bmclapi");
  QVERIFY(!pending.value("piston-meta.mojang.com"));
  auto assets = pending.value("resources.download.minecraft.net");
  QVERIFY(assets);
  toggle->click();
  QVERIFY(!assets);
  QCOMPARE(Routes::enabled(Platform::Minecraft).first(), "bmclapi");
  QCOMPARE(Routes::enabled(Platform::Assets).first(), "official");
  toggle->click();
  page.findChild<Mirrors *>()->selectService("assets");
  // 官方源无响应，超时后仍保留为备用来源。
  QTRY_COMPARE_WITH_TIMEOUT(Routes::enabled(Platform::Assets),
                            QStringList({"bmclapi", "official"}), 6000);
  QVERIFY(list->item(1)->text().contains("测速失败"));
  toggle->click();
  QCOMPARE(Routes::enabled(Platform::Assets).first(), "official");
  QCOMPARE(Routes::enabled(Platform::Minecraft).first(), "bmclapi");
}

void DownloadsSettingsTest::sessionKeyAndConfiguration() {
  QTemporaryDir profile;
  QVERIFY(profile.isValid());
  QFile config(profile.filePath("launcher.json"));
  const QByteArray original =
      R"({"initialized":false,"scanJavaOnStartup":false,"unknown":42})";
  QVERIFY(config.open(QFile::WriteOnly));
  QCOMPARE(config.write(original), original.size());
  config.close();
  AppContext context(QDir(profile.path()));
  QVERIFY(context.requireInit && !context.settings.initialized);
  QVERIFY(!context.settings.scanJavaOnStartup);

  MockApi api;
  QVERIFY(api.listen(QHostAddress::LocalHost));
  api.respond = [](MockApi::Request request) {
    if (request.url.path() == "/curseforge/v1/mods/search")
      request.url.setPath("/v1/mods/search");
    return MockApi::curse(request, MockApi::project(), MockApi::file());
  };
  CurseForgeSource::setFixturePort(api.serverPort());
  SettingsPage page;
  QVERIFY(page.registerPage(Mirrors::page(QDir(profile.path()), allow)));
  page.show();
  KeyForm form(page);
  QVERIFY(form.valid());
  QCOMPARE(form.input->echoMode(), QLineEdit::Password);
  QVERIFY(form.input->inputMethodHints().testFlag(Qt::ImhSensitiveData));
  QVERIFY(!form.use->isEnabled() && !form.clear->isEnabled());
  QVERIFY(!form.discard->isEnabled());
  QVERIFY(form.use->text().contains("仅本次"));
  QVERIFY(form.status->text().contains("未设置"));

  QTest::failOnWarning(QRegularExpression(".*mock-token.*"));
  const auto checkPresentation = [&] {
    for (auto *widget : page.findChildren<QWidget *>()) {
      QVERIFY(!widget->toolTip().contains("mock-token"));
      QVERIFY(!widget->accessibleName().contains("mock-token"));
      QVERIFY(!widget->accessibleDescription().contains("mock-token"));
      for (const auto &property : widget->dynamicPropertyNames()) {
        const QVariant value = widget->property(property.constData());
        if (value.canConvert<QString>())
          QVERIFY(!value.toString().contains("mock-token"));
      }
    }
    for (auto *text : page.findChildren<QLabel *>())
      QVERIFY(!text->text().contains("mock-token"));
    const auto *item = page.findChild<QListWidget *>()->item(0);
    QVERIFY(!item->text().contains("mock-token"));
    QVERIFY(!item->toolTip().contains("mock-token"));
    QVERIFY(!form.input->displayText().contains("mock-token"));
    QVERIFY(!form.input->placeholderText().contains("mock-token"));
  };
  QTest::keyClicks(form.input, "mock-token");
  checkPresentation();
  QVERIFY(!CurseForgeSource::configured());
  form.use->click();
  QVERIFY(CurseForgeSource::configured());
  QVERIFY(form.input->text().isEmpty() && !form.input->isUndoAvailable());
  QVERIFY(page.pendingPageKeys().isEmpty());
  QVERIFY(form.status->text().contains("已设置"));
  QVERIFY(form.clear->isEnabled());
  page.refreshCurrentPage();
  checkPresentation();
  QVERIFY(api.received.isEmpty());

  // 新进程即使继承同一个 HOME，也不能读到当前进程的密钥。
  QProcess child;
  child.start(QCoreApplication::applicationFilePath(),
              {"--check-empty-session"});
  QVERIFY(child.waitForFinished(10000));
  QCOMPARE(child.exitStatus(), QProcess::NormalExit);
  QCOMPARE(child.exitCode(), 0);

  CurseForgeSource source;
  auto query = source.search({});
  QTRY_VERIFY_WITH_TIMEOUT(query.isFinished(), 5000);
  QVERIFY(query.result().has_value());
  QCOMPARE(api.received.size(), 1);
  QVERIFY(api.received.first().keyMatches);
  QVERIFY(!api.received.first().url.toString().contains("mock-token"));

  form.input->setText("staged-replacement");
  QVERIFY(!form.clear->isEnabled());
  form.discard->click();
  QVERIFY(CurseForgeSource::configured());
  QVERIFY(form.input->text().isEmpty() && !form.input->isUndoAvailable());
  form.clear->click();
  QVERIFY(!CurseForgeSource::configured());
  QVERIFY(!form.clear->isEnabled());
  QVERIFY(form.status->text().contains("未设置"));
  auto mirrored = source.search({});
  QTRY_VERIFY(mirrored.isFinished());
  QVERIFY(mirrored.result().has_value());
  QCOMPARE(api.received.size(), 2);
  QCOMPARE(api.received.last().url.path(), "/curseforge/v1/mods/search");
  QVERIFY(!api.received.last().keyMatches);

  QVERIFY(context.requireInit && !context.settings.initialized);
  QVERIFY(!context.settings.scanJavaOnStartup);
  QVERIFY(config.open(QFile::ReadOnly));
  QCOMPARE(config.readAll(), original);
  QCOMPARE(context.launcherProfileDir.entryList(QDir::Files | QDir::Hidden),
           QStringList{"launcher.json"});

  auto *list = form.section->findChild<QListWidget *>("mirrorPriority");
  QVERIFY(list && list->count() == 2);
  list->item(1)->setCheckState(Qt::Unchecked);
  auto rejected = source.search({});
  QTRY_VERIFY(rejected.isFinished());
  QVERIFY(!rejected.result().has_value());
  QCOMPARE(rejected.result().error().code, ModSourceError::Code::AccessDenied);
  QCOMPARE(api.received.size(), 2);
}

void DownloadsSettingsTest::invalidKeyAndExternalChanges() {
  QTemporaryDir profile;
  SettingsPage page;
  QVERIFY(page.registerPage(otherPage()));
  QVERIFY(page.registerPage(Mirrors::page(QDir(profile.path()), allow, [this](Mirrors &s) {
    connect(this, &DownloadsSettingsTest::sessionChanged, &s,
            &Mirrors::externalSessionKeyChanged);
  })));
  QVERIFY(page.selectPage("mirrors"));
  page.show();
  KeyForm form(page);
  QVERIFY(form.valid());
  for (const auto &invalid :
       QStringList{" ", "bad key", "key\nline", "中文", QString(1025, 'A')}) {
    form.input->setText(invalid);
    form.use->click();
    QVERIFY(form.section->state().dirty);
    QCOMPARE(form.section->state().error, Error::Validation);
    QVERIFY(!CurseForgeSource::configured());
    QVERIFY(form.input->text() == invalid);
    QVERIFY(!form.use->isEnabled());
    QCOMPARE(form.status->textFormat(), Qt::PlainText);
    QVERIFY(form.discard->isEnabled());
  }
  form.input->setText(QString(1024, 'A'));
  form.use->click();
  QVERIFY(CurseForgeSource::configured());
  QVERIFY(!form.section->state().dirty);
  QCOMPARE(form.section->state().error, Error::None);
  form.input->setText("bad key");
  form.use->click();
  QVERIFY(CurseForgeSource::configured());
  form.input->clear();
  QVERIFY(CurseForgeSource::configured());
  QVERIFY(page.pendingPageKeys().isEmpty());
  form.input->setText("mock-token");
  form.use->click();
  QVERIFY(!form.section->state().dirty);
  QVERIFY(CurseForgeSource::configured());

  // 保持已配置时服务只公开布尔值，由宿主转发无凭据的变更通知。
  form.input->setText("draft");
  QVERIFY(CurseForgeSource::setSessionKey("external"));
  emit sessionChanged();
  QVERIFY(form.section->state().dirty && !form.use->isEnabled());
  QCOMPARE(form.section->state().error, Error::Save);
  QVERIFY(form.input->text() == "draft");
  QVERIFY(form.status->text().contains("其他位置"));
  form.discard->click();
  QVERIFY(CurseForgeSource::configured());
  form.input->setText("another-draft");
  QVERIFY(page.selectPage("other"));
  QVERIFY(CurseForgeSource::setSessionKey({}));
  QVERIFY(page.selectPage("mirrors"));
  QVERIFY(!form.use->isEnabled());
  QVERIFY(form.input->text() == "another-draft");
  form.discard->click();
  QVERIFY(!CurseForgeSource::configured());

  // 没有通知时，提交前也要比较当前状态和草稿基线。
  form.input->setText("local");
  QVERIFY(CurseForgeSource::setSessionKey("external"));
  form.use->click();
  QVERIFY(form.section->state().dirty);
  QCOMPARE(form.section->state().error, Error::Save);
  QVERIFY(!form.use->isEnabled());
  QVERIFY(form.input->text() == "local");
  form.discard->click();
  QVERIFY(CurseForgeSource::configured());
  QCOMPARE(form.section->state().error, Error::None);
  QVERIFY(page.pendingPageKeys().isEmpty());
}

void DownloadsSettingsTest::hostLayoutAndClose() {
  QTemporaryDir profile;
  const auto initial = QApplication::palette();
  const auto restore = qScopeGuard([&] { QApplication::setPalette(initial); });
  QApplication::setPalette(QApplication::style()->standardPalette());
  TabManager tabs;
  auto *home = new QWidget;
  tabs.createTab("首页", home);
  auto *page = new SettingsPage;
  QVERIFY(page->registerPage(otherPage()));
  QVERIFY(page->registerPage(Mirrors::page(QDir(profile.path()), allow)));
  QVERIFY(page->selectPage("mirrors"));
  tabs.createTab("设置", page);
  connect(page, &SettingsPage::closeBlocked, page,
          [&tabs, page] { tabs.selectTab(page); });
  MainWindow host(tabs);
  host.resize(1200, 800);
  host.show();
  host.activateWindow();
  QTRY_VERIFY(host.isActiveWindow());
  QVERIFY(!page->findChild<Mirrors *>());
  QTest::keyClick(&host, Qt::Key_2, Qt::ControlModifier);
  QTRY_VERIFY(page->isVisible());
  KeyForm form(*page);
  QVERIFY(form.valid());
  QVERIFY(!form.section->findChild<QScrollArea *>());
  QVERIFY(form.section->findChild<QTabBar *>("mirrorServices"));
  QVERIFY(!form.section->findChild<QDialog *>());
  auto *content = page->findChild<QStackedWidget *>("settingsContent");
  auto *area = qobject_cast<QScrollArea *>(content->currentWidget());
  auto *outer = host.findChild<QScrollArea *>("workspace");
  auto *bar = host.findChild<TopBar *>();
  QVERIFY(area && outer && bar);
  QVERIFY(!form.input->accessibleName().isEmpty());
  const auto verify = [&](const QString &shot) {
    QCoreApplication::processEvents();
    QCOMPARE(outer->horizontalScrollBar()->maximum(), 0);
    QCOMPARE(area->horizontalScrollBar()->maximum(), 0);
    for (QWidget *control :
         QList<QWidget *>{form.input, form.clear, form.use,
                          form.discard, form.status}) {
      QVERIFY(control->isVisible());
      const auto pos = control->mapTo(form.section, QPoint());
      QVERIFY(form.section->rect().contains(QRect(pos, control->size())));
    }
    QVERIFY(form.use->geometry().right() < form.discard->geometry().left());
    QVERIFY(form.input->width() >= form.use->width() + form.discard->width());
    QVERIFY(form.input->palette().text().color() !=
            form.input->palette().base().color());
    if (qEnvironmentVariableIsSet("ZML_SETTINGS_PREVIEW"))
      QVERIFY(host.grab().save(shot + ".png"));
  };
  verify("downloads-wide");
  const int wide = form.input->width();
  const auto sheet = host.styleSheet();
  QVERIFY(sheet.contains("QLineEdit"));
  host.resize(720, 480);
  QTRY_VERIFY(form.input->width() < wide);
  verify("downloads-narrow");
  form.input->setText("preview");
  QPalette dark = initial;
  for (auto role : {QPalette::Window, QPalette::Button})
    dark.setColor(role, QColor("#25272b"));
  dark.setColor(QPalette::Base, QColor("#191b1e"));
  for (auto role : {QPalette::Text, QPalette::WindowText, QPalette::ButtonText})
    dark.setColor(role, QColor("#f1f3f7"));
  QApplication::setPalette(dark);
  QTRY_VERIFY(host.styleSheet() != sheet);
  QTRY_COMPARE(form.input->palette().base().color(), zml::test::fieldFill(dark));
  verify("downloads-dark");
  QVERIFY(form.input->text() == "preview");

  QToolButton *close = nullptr, *minimize = nullptr;
  for (auto *button : bar->findChildren<QToolButton *>()) {
    if (button->accessibleName() == "关闭")
      close = button;
    if (button->accessibleName() == "最小化")
      minimize = button;
  }
  QVERIFY(close && minimize);
  if (QApplication::platformName() == "offscreen") {
    const auto start = bar->rect().center();
    const auto position = host.pos();
    QTest::mousePress(bar, Qt::LeftButton, Qt::NoModifier, start);
    QTest::mouseMove(bar, start + QPoint(20, 10));
    QTest::mouseRelease(bar, Qt::LeftButton, Qt::NoModifier, start);
    QVERIFY(host.pos() != position);
  }
  QTest::mouseClick(minimize, Qt::LeftButton);
  QTRY_VERIFY(host.isMinimized());
  host.showNormal();
  QTRY_VERIFY(!host.isMinimized());
  QVERIFY(page->selectPage("other"));
  tabs.selectTab(home);
  QVERIFY(!page->isVisible());
  QSignalSpy blocked(page, &SettingsPage::closeBlocked);
  QTest::mouseClick(close, Qt::LeftButton);
  QCOMPARE(blocked.count(), 1);
  QCOMPARE(blocked.first().first().toString(), "mirrors");
  QVERIFY(host.isVisible() && page->isVisible());
  QCOMPARE(page->currentPageKey(), "mirrors");
  QVERIFY(form.input->text() == "preview");
  QVERIFY(!CurseForgeSource::configured());
  QTest::mouseClick(form.discard, Qt::LeftButton);
  QVERIFY(page->pendingPageKeys().isEmpty());
  QTest::mouseClick(close, Qt::LeftButton);
  QVERIFY(!host.isVisible());
}

int main(int argc, char **argv) {
  if (argc == 2 && QByteArray(argv[1]) == "--check-empty-session")
    return CurseForgeSource::configured() ? 1 : 0;
  QTemporaryDir home;
  if (!home.isValid())
    return 1;
  for (const auto *var :
       {"HOME", "XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_CACHE_HOME",
        "XDG_RUNTIME_DIR", "XDG_STATE_HOME"})
    qputenv(var, home.path().toUtf8());
  QStandardPaths::setTestModeEnabled(true);
  QApplication app(argc, argv);
  QNetworkProxy::setApplicationProxy(QNetworkProxy::NoProxy);
  app.setQuitOnLastWindowClosed(false);
  DownloadsSettingsTest test;
  return QTest::qExec(&test, argc, argv);
}

#include "DownloadsSettingsTest.moc"
