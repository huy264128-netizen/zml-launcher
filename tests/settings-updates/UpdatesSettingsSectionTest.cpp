#include "Gui/UpdatesSettingsSection.hpp"
#include "../player-services/TestHttpServer.hpp"
#include "AppContext/AppContext.hpp"
#include "Download/DownloadManager.hpp"
#include "Gui/MainWindow.hpp"
#include "Gui/TabManager.hpp"
#include "Update/LauncherUpdater.hpp"

#include <QCryptographicHash>
#include <QNetworkProxy>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTest>
#include <archive.h>
#include <archive_entry.h>

namespace {
using Phase = LauncherUpdater::State;
using Error = SettingsSection::Error;
using Bindings = UpdatesSettingsSection::Bindings;

bool writeFile(const QString &path, const QByteArray &bytes) {
  QFile file(path);
  return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

QByteArray readFile(const QString &path) {
  QFile file(path);
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

// 测试包只含独立的微型夹具。安装目标和备份都限制在 QTemporaryDir。
QByteArray testPackage() {
  if (LauncherUpdater::packageName().isEmpty())
    return {};
  const auto prefix =
      LauncherUpdater::packageName().chopped(4).toLatin1() + '/';
  const auto binary = readFile(ZML_UPDATE_FIXTURE);
  if (binary.isEmpty())
    return {};
  QByteArray data(binary.size() + 65536, Qt::Uninitialized);
  size_t size = 0;
  auto *zip = archive_write_new();
  bool ok = archive_write_set_format_zip(zip) == ARCHIVE_OK &&
            archive_write_open_memory(zip, data.data(), data.size(), &size) ==
                ARCHIVE_OK;
  auto add = [&](const QByteArray &name, const QByteArray &content) {
    auto *entry = archive_entry_new();
    archive_entry_set_pathname(entry, (prefix + name).constData());
    archive_entry_set_filetype(entry, AE_IFREG);
    archive_entry_set_size(entry, content.size());
    ok &= archive_write_header(zip, entry) == ARCHIVE_OK;
    ok &= archive_write_data(zip, content.data(), content.size()) ==
          content.size();
    archive_entry_free(entry);
  };
  add("zml-version.txt", "1.3.0\n");
#ifdef Q_OS_WIN
  add("zml.exe", binary);
#else
  add("zml", binary);
#endif
  ok &= archive_write_close(zip) == ARCHIVE_OK;
  archive_write_free(zip);
  return ok ? data.first(size) : QByteArray{};
}

class Downloads final : public DownloadManager {
public:
  bool reject = false, acceptCancel = true;
  int cancellations = 0;
  DownloadTaskPtr last;
  bool supports(Action action) const override {
    return action == Action::Cancel;
  }
  bool perform(const DownloadTaskPtr &task, Action action) override {
    if (task != last || action != Action::Cancel)
      return false;
    ++cancellations;
    if (!acceptCancel)
      return false;
    updateTask(task, DownloadTask::State::Removed, task->completedBytes(),
               task->totalBytes());
    return true;
  }
  DownloadTaskPtr download(QStringList urls, QString folder,
                           QString name) override {
    if (reject)
      return {};
    last = DownloadTaskPtr::create(urls, folder, name);
    registerTask(last);
    return last;
  }
  void refreshTask(const DownloadTaskPtr &) override {}
  void report(DownloadTask::State state, qint64 received = 0) {
    updateTask(last, state, received, received, "secret mock error");
  }
  bool finish(const QByteArray &data) {
    if (!last ||
        !writeFile(QDir(last->directory()).filePath(last->fileName()), data))
      return false;
    report(DownloadTask::State::Complete, data.size());
    return true;
  }
};

struct Fixture {
  QTemporaryDir root;
  AppContext context{QDir(root.filePath("profile"))};
  TestHttpServer api;
  Downloads downloads;
  LauncherUpdater updater{downloads};
  const QString path = root.filePath("temporary-zml");
  const QByteArray original = "old fixture";
  const QByteArray zip = testPackage();
  const QByteArray digest =
      QCryptographicHash::hash(zip, QCryptographicHash::Sha256);
  const QString notes = "改进启动速度。\n<b>这是纯文本</b>";
  QString tag = "v1.3.0";
  int httpCode = 200, delay = 0, observed = 0;
  bool authorized = true;
  QObject notification;

  bool start(bool initialized = true) {
    if (!root.isValid() || zip.isEmpty() ||
        !api.listen(QHostAddress::LocalHost) || !writeFile(path, original) ||
        !QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner |
                                         QFile::ExeOwner))
      return false;
    if (initialized && !context.saveLauncherSettings(context.settings))
      return false;
    updater.useLoopback(api.serverPort(), path);
    api.respond = [this](const ApiRequest &request) -> ApiResponse {
      if (request.path !=
          "/repos/huy264128-netizen/zml-launcher/releases/latest")
        return {404, "secret mock error"};
      if (httpCode != 200)
        return {httpCode, "secret mock error"};
      const QString base =
          "https://github.com/huy264128-netizen/zml-launcher/releases/";
      const auto name = LauncherUpdater::packageName();
      const QJsonObject asset{
          {"name", name},
          {"size", zip.size()},
          {"state", "uploaded"},
          {"browser_download_url", base + "download/" + tag + "/" + name},
          {"digest", "sha256:" + QString::fromLatin1(digest.toHex())}};
      const QJsonObject object{{"tag_name", tag},
                               {"draft", false},
                               {"prerelease", false},
                               {"html_url", base + "tag/" + tag},
                               {"assets", QJsonArray{asset}},
                               {"body", notes}};
      return {
          200, QJsonDocument(object).toJson(), "application/json", {}, delay};
    };
    return true;
  }

  Bindings bindings() {
    return {.canModify = [this] { return authorized; },
            .saveStartupCheck = {},
            .releaseNotes =
                [this](const QString &version, const QByteArray &hash) {
                  return version == "1.3.0" && hash == digest ? notes
                                                              : QString{};
                },
            .observe =
                [this](UpdatesSettingsSection &section) {
                  ++observed;
                  QObject::connect(&notification, &QObject::objectNameChanged,
                                   &section, &UpdatesSettingsSection::refresh);
                }};
  }
};

struct View {
  SettingsPage page;
  UpdatesSettingsSection *section = nullptr;
  QCheckBox *startup = nullptr;
  QPushButton *save = nullptr, *discard = nullptr, *check = nullptr,
              *download = nullptr, *cancel = nullptr, *install = nullptr;
  QLabel *label(const char *name) { return page.findChild<QLabel *>(name); }
  QTextEdit *field(const char *name) {
    return page.findChild<QTextEdit *>(name);
  }
  bool open(SettingsPage::Page descriptor) {
    if (!page.registerPage(std::move(descriptor)) ||
        !page.selectPage("updates"))
      return false;
    page.resize(720, 480);
    page.show();
    section = page.findChild<UpdatesSettingsSection *>();
    startup = page.findChild<QCheckBox *>("checkLauncherUpdates");
    save = page.findChild<QPushButton *>("saveStartupCheck");
    discard = page.findChild<QPushButton *>("discardStartupCheck");
    check = page.findChild<QPushButton *>("checkUpdates");
    download = page.findChild<QPushButton *>("downloadLauncherUpdate");
    cancel = page.findChild<QPushButton *>("cancelLauncherUpdate");
    install = page.findChild<QPushButton *>("applyLauncherUpdate");
    return section && startup && save && discard && check && download &&
           cancel && install;
  }
  bool open(Fixture &f) {
    return open(makeUpdatesSettingsPage(f.context, &f.updater, f.bindings()));
  }
  QMessageBox *prompt() {
    for (auto *box : page.findChildren<QMessageBox *>())
      if (box->isVisible())
        return box;
    return nullptr;
  }
};
} // namespace

class UpdatesSettingsSectionTest final : public QObject {
  Q_OBJECT
private slots:
  void startupPreference() {
    Fixture f;
    QVERIFY(f.start());
    View view;
    QVERIFY(view.open(f));
    QVERIFY(!view.startup->isChecked());
    QSignalSpy toggles(view.startup, &QCheckBox::toggled);
    view.startup->click();
    QVERIFY(view.section->state().dirty);
    QVERIFY(!f.context.settings.checkLauncherUpdates);
    QCOMPARE(view.page.pendingPageKeys(), QStringList{"updates"});
    QVERIFY(!view.page.close());
    view.page.refreshCurrentPage();
    QVERIFY(view.startup->isChecked());
    const auto account = QUuid::createUuid().toString(QUuid::Id128);
    QVERIFY(f.context.saveDefaultAccount({}, account));
    view.save->click();
    QVERIFY(!view.section->state().dirty);
    QCOMPARE(view.section->state().error, Error::None);
    QCOMPARE(toggles.size(), 1);
    AppContext next(f.context.launcherProfileDir);
    QVERIFY(next.settings.checkLauncherUpdates);
    QVERIFY(next.settings.initialized && !next.requireInit);
    QCOMPARE(next.settings.defaultAccount, account);
    QVERIFY(f.api.requests.isEmpty());
    view.startup->click();
    view.discard->click();
    QVERIFY(view.startup->isChecked());
    QCOMPARE(toggles.size(), 2);
    QVERIFY(view.page.close());
  }

  void realSaveFailure() {
    Fixture f;
    QVERIFY(f.start());
    const auto original = readFile(f.context.launcherConfig);
    View view;
    QVERIFY(view.open(f));
    view.startup->click();
    // 默认目录已失效时，AppContext 会拒绝整次提交。
    f.context.settings.defaultDirectory = f.root.filePath("missing");
    view.save->click();
    QCOMPARE(view.section->state().error, Error::Save);
    QVERIFY(view.section->state().dirty && view.startup->isChecked());
    QVERIFY(!f.context.settings.checkLauncherUpdates);
    QCOMPARE(readFile(f.context.launcherConfig), original);
    f.context.settings.defaultDirectory.clear();
    view.save->click();
    QVERIFY(view.page.pendingPageKeys().isEmpty());
    QCOMPARE(view.section->state().error, Error::None);
    QVERIFY(f.context.settings.checkLauncherUpdates);
  }

  void permissionAndServiceLifetime() {
    Fixture f;
    QVERIFY(f.start());
    {
      View view;
      QVERIFY(view.open(makeUpdatesSettingsPage(f.context, &f.updater)));
      QVERIFY(!view.section->canWrite());
      QVERIFY(!view.startup->isEnabled() && !view.check->isEnabled());
      QVERIFY(view.label("launcherUpdatePermission")->isVisible());
      view.check->click();
      QCOMPARE(f.updater.state(), Phase::Idle);
      f.updater.check();
      QVERIFY(!view.cancel->isEnabled());
      QVERIFY(view.page.pendingPageKeys().isEmpty());
      f.updater.cancel();
    }
    for (bool early : {true, false}) {
      Downloads manager;
      auto source = std::make_unique<LauncherUpdater>(manager);
      auto descriptor =
          makeUpdatesSettingsPage(f.context, source.get(), f.bindings());
      if (early)
        source.reset();
      View view;
      QVERIFY(view.open(std::move(descriptor)));
      if (!early) {
        view.startup->click();
        QVERIFY(view.section->state().dirty);
        source.reset();
        QVERIFY(view.discard->isEnabled());
        view.discard->click();
      }
      QCOMPARE(view.section->state().error, Error::Load);
      QVERIFY(!view.section->canWrite() && !view.section->state().busy);
      QVERIFY(!view.check->isEnabled() && !view.startup->isEnabled());
      QVERIFY(
          view.label("launcherUpdatePermission")->text().contains("不可用"));
      QVERIFY(view.page.close());
    }
  }

  void onboardingAndSaveRetry() {
    Fixture f;
    QVERIFY(f.start(false));
    {
      View readonly;
      QVERIFY(readonly.open(f));
      QVERIFY(readonly.check->isEnabled());
      QVERIFY(!readonly.startup->isEnabled());
      QVERIFY(
          readonly.label("launcherStartupStatus")->text().contains("首次设置"));
      QVERIFY(!QFile::exists(f.context.launcherConfig));
    }
    View view;
    auto hooks = f.bindings();
    int attempts = 0;
    bool protectedWrite = false;
    hooks.saveStartupCheck = [&](bool expected,
                                 bool enabled) -> std::expected<void, QString> {
      const auto state = view.section->state();
      protectedWrite = state.dirty && state.busy && !view.save->isEnabled() &&
                       !view.discard->isEnabled() && !view.page.close();
      if (++attempts == 1)
        return std::unexpected(QString("secret error"));
      auto candidate = f.context.settings;
      if (candidate.checkLauncherUpdates != expected)
        return std::unexpected(QString("conflict"));
      candidate.checkLauncherUpdates = enabled;
      KVConfigManager manager(f.context.launcherConfig);
      candidate.bind(manager);
      if (auto result = manager.save(); !result)
        return result;
      f.context.settings = candidate;
      f.notification.setObjectName("written");
      return {};
    };
    QVERIFY(view.open(makeUpdatesSettingsPage(f.context, &f.updater, hooks)));
    QVERIFY(view.startup->isEnabled());
    view.startup->click();
    view.save->click();
    QVERIFY(protectedWrite);
    QVERIFY(!QFile::exists(f.context.launcherConfig));
    QCOMPARE(view.section->state().error, Error::Save);
    QVERIFY(view.section->state().dirty && !view.section->state().busy);
    QVERIFY(view.save->isEnabled() && view.discard->isEnabled());
    QVERIFY(!view.label("launcherStartupStatus")->text().contains("secret"));
    const auto account = QUuid::createUuid().toString(QUuid::Id128);
    QVERIFY(f.context.saveDefaultAccount({}, account));
    view.save->click();
    QCOMPARE(attempts, 2);
    QVERIFY(view.page.pendingPageKeys().isEmpty());
    QVERIFY(f.context.requireInit && !f.context.settings.initialized);
    AppContext next(f.context.launcherProfileDir);
    QVERIFY(next.requireInit && !next.settings.initialized);
    QVERIFY(next.settings.checkLauncherUpdates);
    QCOMPARE(next.settings.defaultAccount, account);
    QCOMPARE(QDir(next.launcherProfileDir).entryList(QDir::Files),
             QStringList{"launcher.json"});
  }

  void conflictAndRevocation() {
    Fixture f;
    QVERIFY(f.start());
    View view;
    QVERIFY(view.open(f));
    QSignalSpy toggles(view.startup, &QCheckBox::toggled);
    view.startup->click();
    auto external = f.context.settings;
    external.checkLauncherUpdates = true;
    external.autoUpdateJava = true;
    QVERIFY(f.context.saveLauncherSettings(external));
    const auto previous = readFile(f.context.launcherConfig);
    view.save->click();
    QCOMPARE(view.section->state().error, Error::Save);
    QVERIFY(view.section->state().dirty && view.startup->isChecked());
    QVERIFY(!view.save->isEnabled() && view.discard->isEnabled());
    QVERIFY(view.label("launcherStartupStatus")->text().contains("其他位置"));
    QCOMPARE(readFile(f.context.launcherConfig), previous);
    view.discard->click();
    QCOMPARE(view.section->state().error, Error::None);
    QVERIFY(!view.section->state().dirty && view.startup->isChecked());
    QCOMPARE(toggles.size(), 1);
    view.startup->click();
    const auto duringSubmit = connect(
        view.section, &SettingsSection::stateChanged, view.section, [&] {
          if (view.section->state().busy)
            f.authorized = false;
        });
    view.save->click();
    disconnect(duringSubmit);
    QVERIFY(view.section->state().dirty && !view.section->canWrite());
    QVERIFY(!view.save->isEnabled() && !view.startup->isEnabled() &&
            !view.check->isEnabled());
    QVERIFY(view.discard->isEnabled());
    view.discard->click();
    QVERIFY(view.startup->isChecked());
    QCOMPARE(readFile(f.context.launcherConfig), previous);
    f.authorized = true;
    f.notification.setObjectName("enabled");
    QVERIFY(view.startup->isEnabled());
    external.checkLauncherUpdates = false;
    QVERIFY(f.context.saveLauncherSettings(external));
    f.notification.setObjectName("elsewhere");
    QVERIFY(!view.startup->isChecked() && !view.section->state().dirty);
    QCOMPARE(toggles.size(), 2);
    f.authorized = false;
    view.check->click();
    QCOMPARE(f.updater.state(), Phase::Idle);
    QVERIFY(!view.section->canWrite());
  }

  void checkAndRetry_data() {
    QTest::addColumn<QString>("tag");
    QTest::addColumn<int>("response");
    QTest::addColumn<bool>("error");
    QTest::newRow("older") << QString("v1.1.9") << 200 << false;
    QTest::newRow("same") << QString("1.2.0") << 200 << false;
    QTest::newRow("unstable") << QString("v1.3.0-rc1") << 200 << true;
    QTest::newRow("unavailable") << QString("v1.3.0") << 404 << true;
    QTest::newRow("rate-limit") << QString("v1.3.0") << 429 << true;
  }

  void checkAndRetry() {
    QFETCH(QString, tag);
    QFETCH(int, response);
    QFETCH(bool, error);
    Fixture f;
    QVERIFY(f.start());
    f.httpCode = response;
    f.tag = tag;
    View view;
    QVERIFY(view.open(f));
    view.check->click();
    QVERIFY(view.section->state().busy && view.cancel->isEnabled());
    QTRY_COMPARE(f.updater.state(), error ? Phase::Error : Phase::Current);
    QCOMPARE(view.section->state().error,
             error ? Error::Operation : Error::None);
    QVERIFY(!view.section->state().busy && view.check->isEnabled());
    QVERIFY(!view.download->isVisible() && !view.install->isVisible());
    QVERIFY(
        !view.field("launcherUpdateStatus")->toPlainText().contains("secret"));
    f.httpCode = 200;
    f.tag = "v1.3.0";
    view.check->click();
    QTRY_COMPARE(f.updater.state(), Phase::Available);
    QCOMPARE(view.section->state().error, Error::None);
    QCOMPARE(f.api.requests.size(), 2);
    QVERIFY(!f.api.requests.last().headers.toLower().contains("authorization"));
    QVERIFY(view.download->isEnabled() && view.download->isVisible());
    QVERIFY(!view.install->isEnabled() && !view.install->isVisible());
    QVERIFY(!view.field("launcherReleaseNotes")->acceptRichText());
    QCOMPARE(view.field("launcherReleaseNotes")->toPlainText(), f.notes);
    QVERIFY(view.label("launcherReleaseVersion")->text().contains("1.3.0"));
    QVERIFY(view.label("launcherReleasePackage")
                ->text()
                .contains(LauncherUpdater::packageName()));
    QCOMPARE(view.field("launcherReleaseHash")->toPlainText(),
             QString::fromLatin1(f.digest.toHex()));
    QVERIFY(f.downloads.tasks().isEmpty());
    QCOMPARE(readFile(f.path), f.original);
  }

  void cancellationAndForwarding_data() {
    QTest::addColumn<bool>("accepted");
    QTest::newRow("manager-cancels") << true;
    QTest::newRow("late-completion") << false;
  }
  void cancellationAndForwarding() {
    QFETCH(bool, accepted);
    Fixture f;
    f.downloads.acceptCancel = accepted;
    QVERIFY(f.start());
    auto hooks = f.bindings();
    hooks.releaseNotes = {};
    View view;
    QVERIFY(view.open(makeUpdatesSettingsPage(f.context, &f.updater, hooks)));
    f.delay = 500;
    view.check->click();
    QTRY_COMPARE(f.api.requests.size(), 1);
    view.cancel->click();
    QCOMPARE(f.updater.state(), Phase::Idle);
    QVERIFY(view.page.pendingPageKeys().isEmpty());
    f.delay = 0;
    view.startup->click();
    view.check->click();
    QTRY_COMPARE(f.updater.state(), Phase::Available);
    QVERIFY(view.field("launcherReleaseNotes")->toPlainText().contains("暂无"));
    QSignalSpy toHome(&f.updater, &LauncherUpdater::taskAdded);
    QSignalSpy registered(&f.downloads, &DownloadManager::taskAdded);
    view.download->click();
    QCOMPARE(toHome.size(), 1);
    QCOMPARE(registered.size(), 1);
    const auto task = f.downloads.last;
    QVERIFY(task);
    QCOMPARE(qvariant_cast<DownloadTaskPtr>(toHome.first().first()), task);
    QCOMPARE(task->category(), DownloadTask::Category::LauncherUpdate);
    QCOMPARE(task->urls(), QStringList{f.updater.release().url.toString()});
    QCOMPARE(f.updater.state(), Phase::Downloading);
    QVERIFY(!view.page.close());
    QVERIFY(view.section->state().dirty && view.section->state().busy);
    QVERIFY(!view.save->isEnabled() && !view.discard->isEnabled());
    f.downloads.report(DownloadTask::State::Active, f.zip.size() / 2);
    auto *progress =
        view.page.findChild<QProgressBar *>("launcherUpdateProgress");
    QVERIFY(progress && progress->isVisible());
    QCOMPARE(progress->value(), f.updater.progress());
    QVERIFY(progress->value() >= 49 && progress->value() <= 50);
    f.authorized = false;
    f.notification.setObjectName("revoked");
    QVERIFY(view.cancel->isEnabled());
    view.cancel->click();
    QCOMPARE(f.updater.state(), Phase::Idle);
    QVERIFY(view.startup->isChecked() && view.section->state().dirty);
    QVERIFY(!view.section->state().busy && view.discard->isEnabled());
    QCOMPARE(view.field("launcherUpdateStatus")->toPlainText(),
             f.updater.message());
    QCOMPARE(f.downloads.cancellations, 1);
    if (accepted) {
      QCOMPARE(task->state(), DownloadTask::State::Removed);
    } else {
      QVERIFY(!task->isTerminal());
      QVERIFY(f.downloads.finish(f.zip));
    }
    QTRY_VERIFY_WITH_TIMEOUT(!QDir(task->directory()).exists(), 3500);
    QCOMPARE(f.updater.state(), Phase::Idle);
    QVERIFY(!view.install->isEnabled() && !view.prompt());
    view.discard->click();
    QVERIFY(view.page.pendingPageKeys().isEmpty());
    QCOMPARE(readFile(f.path), f.original);
  }

  void downloadFailures() {
    Fixture f;
    QVERIFY(f.start());
    View view;
    QVERIFY(view.open(f));
    f.downloads.reject = true;
    view.check->click();
    QTRY_COMPARE(f.updater.state(), Phase::Available);
    f.authorized = false;
    view.download->click();
    QVERIFY(f.downloads.tasks().isEmpty());
    QCOMPARE(f.updater.state(), Phase::Available);
    f.authorized = true;
    f.notification.setObjectName("allowed");
    view.download->click();
    QCOMPARE(f.updater.state(), Phase::Error);
    QCOMPARE(view.section->state().error, Error::Operation);
    QVERIFY(!view.section->state().busy && view.check->isEnabled());
    f.downloads.reject = false;
    view.check->click();
    QTRY_COMPARE(f.updater.state(), Phase::Available);
    view.download->click();
    f.downloads.report(DownloadTask::State::Failed);
    QCOMPARE(f.updater.state(), Phase::Error);
    QVERIFY(
        !view.field("launcherUpdateStatus")->toPlainText().contains("secret"));
    view.check->click();
    QTRY_COMPARE(f.updater.state(), Phase::Available);
    view.download->click();
    auto corrupted = f.zip;
    corrupted[0] ^= 1;
    QVERIFY(f.downloads.finish(corrupted));
    QCOMPARE(f.updater.state(), Phase::Verifying);
    QTRY_COMPARE(f.updater.state(), Phase::Error);
    QCOMPARE(view.section->state().error, Error::Operation);
    QVERIFY(
        view.field("launcherUpdateStatus")->toPlainText().contains("SHA-256"));
    QVERIFY(!view.install->isVisible() && !view.install->isEnabled());
    view.install->click();
    QVERIFY(!view.prompt());
    QCOMPARE(readFile(f.path), f.original);
    view.check->click();
    QTRY_COMPARE(f.updater.state(), Phase::Available);
    view.download->click();
    QVERIFY(f.downloads.finish(f.zip));
    QCOMPARE(f.updater.state(), Phase::Verifying);
    view.cancel->click();
    QTRY_COMPARE(f.updater.state(), Phase::Idle);
    QTRY_COMPARE(QThreadPool::globalInstance()->activeThreadCount(), 0);
    QCoreApplication::processEvents();
    QCOMPARE(f.updater.state(), Phase::Idle);
    QVERIFY(!view.install->isVisible());
    QCOMPARE(readFile(f.path), f.original);
  }

  void confirmation_data() {
    QTest::addColumn<bool>("replaceTarget");
    QTest::newRow("temporary-fixture-only") << false;
    QTest::newRow("changed-by-other-owner") << true;
  }

  void confirmation() {
    QFETCH(bool, replaceTarget);
    Fixture f;
    QVERIFY(f.start());
    View view;
    QVERIFY(view.open(f));
    view.check->click();
    QTRY_COMPARE(f.updater.state(), Phase::Available);
    view.download->click();
    QVERIFY(f.downloads.finish(f.zip));
    QTRY_COMPARE(f.updater.state(), Phase::Ready);
    QVERIFY(view.install->isVisible() && view.install->isEnabled());
    QVERIFY(!view.prompt());
    QCOMPARE(readFile(f.path), f.original);
    view.install->click();
    auto *box = view.prompt();
    QVERIFY(box);
    QVERIFY(view.section->state().busy);
    QCOMPARE(box->textFormat(), Qt::PlainText);
    QCOMPARE(box->defaultButton(), box->button(QMessageBox::No));
    QVERIFY(box->text().contains(LauncherUpdater::repository()));
    QVERIFY(box->text().contains("1.3.0"));
    QVERIFY(box->text().contains(QDir::toNativeSeparators(f.path)));
    QVERIFY(box->text().contains(QString::fromLatin1(f.digest.toHex())));
    box->button(QMessageBox::No)->click();
    QCOMPARE(f.updater.state(), Phase::Ready);
    QVERIFY(!view.section->state().busy);
    view.install->click();
    QVERIFY(view.prompt());
    f.authorized = false;
    view.prompt()->button(QMessageBox::Yes)->click();
    QCOMPARE(f.updater.state(), Phase::Ready);
    QVERIFY(!view.install->isEnabled());
    f.authorized = true;
    f.notification.setObjectName("restored");
    view.install->click();
    QVERIFY(view.prompt());
    f.authorized = false;
    f.notification.setObjectName("withdrawn");
    QVERIFY(!view.prompt());
    QVERIFY(!view.section->state().busy && !view.install->isEnabled());
    f.authorized = true;
    f.notification.setObjectName("authorized");
    view.install->click();
    QVERIFY(view.prompt());
    f.updater.useLoopback(f.api.serverPort(), f.root.filePath("different"));
    view.prompt()->button(QMessageBox::Yes)->click();
    QCOMPARE(f.updater.state(), Phase::Ready);
    QVERIFY(!QFile::exists(f.root.filePath("different")));
    QCOMPARE(view.section->state().error, Error::Operation);
    QVERIFY(!view.install->isEnabled() && view.cancel->isEnabled());
    QVERIFY(view.field("launcherUpdateStatus")->toPlainText().contains("失效"));
    view.cancel->click();
    f.updater.useLoopback(f.api.serverPort(), f.path);
    view.check->click();
    QTRY_COMPARE(f.updater.state(), Phase::Available);
    view.download->click();
    QVERIFY(f.downloads.finish(f.zip));
    QTRY_COMPARE(f.updater.state(), Phase::Ready);
    QCOMPARE(readFile(f.path), f.original);
    view.install->click();
    QVERIFY(view.prompt());
    if (replaceTarget)
      QVERIFY(writeFile(f.path, "external"));
    bool interrupted = false;
    const auto handoff = connect(view.section, &SettingsSection::stateChanged,
                                 view.section, [&] {
                                   if (view.page.pendingPageKeys().isEmpty())
                                     interrupted = true;
                                 });
    view.prompt()->button(QMessageBox::Yes)->click();
    disconnect(handoff);
    QVERIFY(!interrupted);
    QCOMPARE(f.updater.state(), Phase::Applying);
    QVERIFY(view.section->state().busy);
    QVERIFY(!view.cancel->isEnabled() && !view.install->isEnabled());
    QVERIFY(!view.page.close());
    QTRY_VERIFY(!view.section->state().busy);
    const auto backups =
        QDir(f.root.path()).entryList({"*.previous-*"}, QDir::Files);
    if (replaceTarget) {
      QCOMPARE(f.updater.state(), Phase::Error);
      QCOMPARE(view.section->state().error, Error::Operation);
      QCOMPARE(readFile(f.path), "external");
      QVERIFY(view.check->isEnabled() && backups.isEmpty());
    } else {
      QCOMPARE(f.updater.state(), Phase::Installed);
      QVERIFY(view.field("launcherUpdateStatus")
                  ->toPlainText()
                  .contains("重新打开"));
      QCOMPARE(readFile(f.path), readFile(ZML_UPDATE_FIXTURE));
      QCOMPARE(backups.size(), 1);
      QCOMPARE(readFile(f.root.filePath(backups.first())), f.original);
    }
    QVERIFY(view.page.close());
  }

  void hostAndLazyPage() {
    Fixture f;
    QVERIFY(f.start());
    const auto initial = QApplication::palette();
    const auto restore =
        qScopeGuard([&] { QApplication::setPalette(initial); });
    QApplication::setPalette(QApplication::style()->standardPalette());
    QPointer<UpdatesSettingsSection> section;
    {
      TabManager tabs;
      auto *home = new QWidget;
      auto *settings = new SettingsPage;
      tabs.createTab("首页", home);
      tabs.createTab("设置", settings);
      auto page = makeUpdatesSettingsPage(f.context, &f.updater, f.bindings());
      QCOMPARE(page.key, "updates");
      QCOMPARE(page.order, 80);
      QCOMPARE(page.title, "启动器更新");
      QVERIFY(!page.icon.isNull());
      QVERIFY(settings->registerPage(page));
      QVERIFY(!settings->registerPage(page));
      QVERIFY(settings->registerPage(
          {"general", "常规", {}, 10, [](QWidget *parent) {
             return new SettingsSection(SettingsSection::SaveMode::Managed,
                                        parent);
           }}));
      QCOMPARE(settings->pageKeys(), QStringList({"general", "updates"}));
      QVERIFY(settings->selectPage("updates"));
      connect(settings, &SettingsPage::closeBlocked, settings,
              [&] { tabs.selectTab(settings); });
      MainWindow window(tabs);
      window.resize(1200, 800);
      window.show();
      QVERIFY(QTest::qWaitForWindowExposed(&window));
      QCOMPARE(f.observed, 0);
      QVERIFY(!settings->findChild<UpdatesSettingsSection *>());
      // 模拟首页启动检查。惰性子页消费现有状态，不重复请求。
      f.updater.useLoopback(f.api.serverPort(),
                            f.root.filePath(QString(150, 'x') + "/zml"));
      f.updater.check();
      QTRY_COMPARE(f.updater.state(), Phase::Available);
      tabs.selectTab(settings);
      QTRY_VERIFY(settings->isVisible());
      section = settings->findChild<UpdatesSettingsSection *>();
      QVERIFY(section && section->isVisible());
      QCOMPARE(section->saveMode(), SettingsSection::SaveMode::Managed);
      QCOMPARE(f.observed, 1);
      QVERIFY(section->findChildren<QScrollArea *>().isEmpty());
      QVERIFY(section->findChildren<QTabBar *>().isEmpty());
      QVERIFY(
          !settings->findChild<QPushButton *>("settingsApply")->isVisible());
      QVERIFY(
          !settings->findChild<QPushButton *>("settingsDiscard")->isVisible());
      auto *startup = section->findChild<QCheckBox *>("checkLauncherUpdates");
      auto *stack = settings->findChild<QStackedWidget *>("settingsContent");
      QVERIFY(stack && startup);
      auto *area = qobject_cast<QScrollArea *>(stack->currentWidget());
      QVERIFY(area && area->widget() == section);
      auto *outer =
          qobject_cast<QScrollArea *>(window.layout()->itemAt(1)->widget());
      QVERIFY(outer);
      auto preview = [&](const QString &name) {
        QCoreApplication::processEvents();
        if (qEnvironmentVariableIsSet("ZML_SETTINGS_UPDATES_PREVIEW"))
          QVERIFY(window.grab().save(name + ".png"));
      };
      preview("updates-wide");
      const auto sheet = window.styleSheet();
      window.resize(720, 480);
      QTRY_VERIFY(settings->width() <= 720);
      preview("updates-narrow");
      QTRY_COMPARE(outer->horizontalScrollBar()->maximum(), 0);
      QTRY_COMPARE(area->horizontalScrollBar()->maximum(), 0);
      QVERIFY(area->verticalScrollBar()->maximum() > 0);
      auto *path = section->findChild<QTextEdit *>("launcherUpdateTarget");
      QVERIFY(path && path->isReadOnly());
      QCOMPARE(path->toPlainText(),
               QDir::toNativeSeparators(f.updater.targetPath()));
      QVERIFY(path->height() >= 3 * path->fontMetrics().lineSpacing());
      for (auto *field : section->findChildren<QTextEdit *>()) {
        QTRY_COMPARE(field->horizontalScrollBar()->maximum(), 0);
        QTRY_COMPARE(field->verticalScrollBar()->maximum(), 0);
      }
      QPalette dark = initial;
      for (auto role : {QPalette::Window, QPalette::Base, QPalette::Button})
        dark.setColor(role, QColor("#242629"));
      for (auto role :
           {QPalette::WindowText, QPalette::Text, QPalette::ButtonText})
        dark.setColor(role, QColor("#f1f3f7"));
      QApplication::setPalette(dark);
      QTRY_VERIFY(window.styleSheet() != sheet);
      QTRY_COMPARE(section->palette().windowText().color(),
                   dark.windowText().color());
      area->verticalScrollBar()->setValue(area->verticalScrollBar()->maximum());
      preview("updates-dark");
      auto *bar = window.findChild<TopBar *>();
      QVERIFY(bar);
      QToolButton *minimize = nullptr, *closeButton = nullptr;
      for (auto *button : bar->findChildren<QToolButton *>()) {
        if (button->accessibleName() == "最小化")
          minimize = button;
        if (button->accessibleName() == "关闭")
          closeButton = button;
      }
      QVERIFY(minimize && closeButton);
      if (QApplication::platformName() == "offscreen") {
        auto before = window.pos();
        auto at = bar->rect().center();
        QTest::mousePress(bar, Qt::LeftButton, Qt::NoModifier, at);
        QTest::mouseMove(bar, at + QPoint(18, 8));
        QTest::mouseRelease(bar, Qt::LeftButton, Qt::NoModifier, at);
        QVERIFY(window.pos() != before);
      }
      QTest::mouseClick(minimize, Qt::LeftButton);
      QTRY_VERIFY(window.isMinimized());
      window.showNormal();
      QTRY_VERIFY(!window.isMinimized());
      startup->click();
      preview("updates-draft");
      QVERIFY(settings->selectPage("general"));
      tabs.selectTab(home);
      QVERIFY(!settings->isVisible());
      QSignalSpy blocked(settings, &SettingsPage::closeBlocked);
      QTest::mouseClick(closeButton, Qt::LeftButton);
      QVERIFY(window.isVisible());
      QCOMPARE(blocked.size(), 1);
      QCOMPARE(settings->currentPageKey(), "updates");
      QVERIFY(settings->isVisible() && startup->isChecked());
      QVERIFY(!f.context.settings.checkLauncherUpdates);
      QCOMPARE(settings->findChild<UpdatesSettingsSection *>(), section.data());
      QCOMPARE(f.observed, 1);
      QCOMPARE(f.api.requests.size(), 1);
      section->findChild<QPushButton *>("discardStartupCheck")->click();
      QVERIFY(window.close());
    }
    QVERIFY(!section);
  }
};

int main(int argc, char **argv) {
  QTemporaryDir home;
  if (!home.isValid())
    return 1;
  const auto dir = QFile::encodeName(home.path());
  for (const auto *key :
       {"HOME", "XDG_CONFIG_HOME", "XDG_CACHE_HOME", "XDG_DATA_HOME",
        "XDG_RUNTIME_DIR", "XDG_STATE_HOME", "TMPDIR", "TMP", "TEMP"})
    qputenv(key, dir);
  qputenv("DBUS_SESSION_BUS_ADDRESS", "unix:path=" + dir + "/no-bus");
  QStandardPaths::setTestModeEnabled(true);
  QApplication app(argc, argv);
  QNetworkProxy::setApplicationProxy(QNetworkProxy::NoProxy);
  app.setQuitOnLastWindowClosed(false);
  UpdatesSettingsSectionTest test;
  return QTest::qExec(&test, argc, argv);
}

#include "UpdatesSettingsSectionTest.moc"
