#include "Gui/JavaSettingsSection.hpp"
#include "../java-runtime/RuntimeFixture.hpp"
#include "AppContext/JvmScanner.hpp"
#include "Download/DownloadManager.hpp"
#include "Gui/MainWindow.hpp"
#include "Gui/TabManager.hpp"
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

namespace {
using Error = SettingsSection::Error;
using namespace JavaFixture;

bool writeBytes(const QString &name, const QByteArray &bytes) {
  QFile file(name);
  return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

QByteArray readBytes(const QString &name) {
  QFile file(name);
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

jvmInfo localJava(const QString &path, const QByteArray &version = "17.0.1") {
  QDir home(path);
#ifdef Q_OS_WIN
  const auto program = home.filePath("bin/java.exe");
#else
  const auto program = home.filePath("bin/java");
#endif
  if (!home.mkpath("bin") || !writeBytes(program, "fixture") ||
      !QFile::setPermissions(program, QFile::ReadOwner | QFile::ExeOwner) ||
      !writeBytes(home.filePath("release"),
                  "JAVA_VERSION=\"" + version +
                      "\"\nOS_ARCH=\"x86_64\"\nIMPLEMENTOR=\"Test VM\"\n"))
    qFatal("Unable to create test runtime");
  return JvmScanner::inspect(home).value();
}

class LocalDownloads final : public DownloadManager {
public:
  QList<DownloadTaskPtr> requests;
  QHash<QString, QByteArray> responses;
  bool hold = false;
  bool reject = false;

  bool offer(const Target &target) {
    const auto bytes = archiveBytes(target, files(target));
    if (bytes.isEmpty())
      return false;
    const auto record = entry(target, bytes);
    responses.insert(target.manifestUrl(), manifest(record));
    responses.insert(url(record), bytes);
    return true;
  }

  DownloadTaskPtr download(QStringList urls, QString directory,
                           QString fileName) override {
    if (reject)
      return {};
    auto task = DownloadTaskPtr::create(urls, directory, fileName);
    requests.append(task);
    if (hold)
      updateTask(task, DownloadTask::State::Active, 3, 10);
    else
      finish(task);
    return task;
  }

  void finish(DownloadTaskPtr task) {
    const auto bytes = responses.value(task->urls().first());
    if (bytes.isEmpty() ||
        !writeBytes(QDir(task->directory()).filePath(task->fileName()), bytes))
      updateTask(task, DownloadTask::State::Failed, 0, 0,
                 "private backend error");
    else
      updateTask(task, DownloadTask::State::Complete, bytes.size(),
                 bytes.size());
  }
  void refreshTask(const DownloadTaskPtr &) override {}
};

template <typename T> T *control(QWidget &root, const char *name) {
  auto *found = root.findChild<T *>(name);
  if (!found)
    qFatal("Missing control %s", name);
  return found;
}

struct Fixture {
  QTemporaryDir tmp;
  AppContext ctx;
  LocalDownloads downloads;
  bool allowed = true;
  bool failSave = false;
  bool busyDuringCommit = false;
  int saves = 0;
  int wired = 0;
  QString choice;
  QPointer<JavaSettingsSection> section;
  SettingsPage page;

  Fixture() : ctx(configDirectory()) {
    page.resize(880, 630);
    ctx.osType = QSysInfo::kernelType();
    ctx.cpuArch = "x86_64";
  }

  QDir configDirectory() const {
    if (!tmp.isValid())
      qFatal("Cannot allocate isolated profile");
    return QDir(tmp.filePath("profile"));
  }

  JavaSettingsSection::Bindings bindings() {
    return {.writable = [this] { return allowed; },
            .saveJava = [this](LauncherSettings latest, QList<jvmInfo> runtimes)
                -> std::expected<void, QString> {
              ++saves;
              busyDuringCommit = section->state().dirty &&
                                 section->state().busy && !section->canWrite();
              if (failSave)
                return std::unexpected(QString("private callback error"));
              ConfigWriteBatch batch;
              KVConfigManager settings(ctx.launcherConfig);
              latest.bind(settings);
              ArrayConfigManager<jvmInfo> list(ctx.javaConfig, runtimes);
              if (auto result = list.stage(batch); !result)
                return result;
              if (auto result = settings.stage(batch); !result)
                return result;
              if (auto result = batch.commit(); !result)
                return result;
              ctx.settings = std::move(latest);
              ctx.jvmList = std::move(runtimes);
              ctx.requireInit = !ctx.settings.initialized;
              return {};
            },
            .connectSection =
                [this](JavaSettingsSection &created) {
                  ++wired;
                  section = &created;
                },
            .searchPaths = QStringList{tmp.filePath("scan")},
            .chooseHome = [this](QWidget *) { return choice; }};
  }

  bool open() {
    if (!page.registerPage(makeJavaSettingsPage(ctx, downloads, bindings())))
      return false;
    page.show();
    return section && section->isVisible();
  }

  QComboBox *preferred() {
    return control<QComboBox>(page, "defaultJavaSelector");
  }
  QListWidget *list() { return control<QListWidget>(page, "javaCandidates"); }
  QPushButton *button(const char *name) {
    return control<QPushButton>(page, name);
  }
  QCheckBox *option(const char *name) { return control<QCheckBox>(page, name); }
  QString status() {
    return control<QLabel>(page, "javaSettingsStatus")->text();
  }

  void install21() {
    auto *major = control<QComboBox>(page, "runtimeMajor");
    major->setCurrentIndex(major->findData(21));
    button("startRuntimeInstall")->click();
  }
};
} // namespace

class JavaSettingsSectionTest final : public QObject {
  Q_OBJECT
private slots:
  void factoryAndDraft();
  void permissionsAndServices();
  void scanAndAliases();
  void scanDuringChanges();
  void addRemoveAndValidate();
  void commitJavaSettings_data();
  void commitJavaSettings();
  void conflictAndRetry();
  void saveBoundary();
  void lifetimeDuringInstall();
  void installMergeAndReuse();
  void installFailureAndCancel();
  void retryKeepsSelectedMajor();
  void externalInstallAndConflict();
  void layoutAndHost();
};

void JavaSettingsSectionTest::factoryAndDraft() {
  Fixture f;
  auto descriptor = makeJavaSettingsPage(f.ctx, f.downloads, f.bindings());
  QCOMPARE(descriptor.key, "java");
  QCOMPARE(descriptor.order, 20);
  QCOMPARE(descriptor.title, "Java 运行时");
  QVERIFY(!descriptor.icon.isNull());
  QVERIFY(f.page.registerPage(std::move(descriptor)));
  QVERIFY(f.page.registerPage(
      {"other", "其他", {}, 10, [](QWidget *parent) {
         return new SettingsSection(SettingsSection::SaveMode::Managed, parent);
       }}));
  QCOMPARE(f.page.pageKeys(), QStringList({"other", "java"}));
  f.page.show();
  QVERIFY(!f.section);
  QVERIFY(f.page.selectPage("java"));
  QVERIFY(f.section && f.section->isVisible());
  QCOMPARE(f.section->saveMode(), SettingsSection::SaveMode::Explicit);
  QVERIFY(f.section->canWrite());
  QVERIFY(!f.section->findChild<QTabWidget *>());
  QVERIFY(!f.section->findChild<QScrollArea *>());
  QCOMPARE(f.wired, 1);
  QSignalSpy changed(f.section, &SettingsSection::stateChanged);
  f.ctx.settings.autoInstallJava = true;
  f.page.refreshCurrentPage();
  QVERIFY(f.option("autoInstallJava")->isChecked());
  QCOMPARE(changed.count(), 0);
  QVERIFY(!f.button("settingsApply")->isEnabled());
  f.option("scanJavaOnStartup")->click();
  QCOMPARE(changed.count(), 1);
  QVERIFY(f.section->state().dirty && f.button("settingsApply")->isEnabled());
  QCOMPARE(f.page.pendingPageKeys(), QStringList{"java"});
  QVERIFY(f.page.selectPage("other"));
  QVERIFY(!f.page.close());
  QCOMPARE(f.page.currentPageKey(), "java");
  QCOMPARE(f.wired, 1);
  f.page.refreshCurrentPage();
  emit f.section->refreshRequested();
  QVERIFY(!f.option("scanJavaOnStartup")->isChecked());
  QCOMPARE(f.saves, 0);
  f.button("settingsDiscard")->click();
  QVERIFY(f.option("scanJavaOnStartup")->isChecked());
  QVERIFY(f.page.pendingPageKeys().isEmpty());
  QVERIFY(!QFileInfo::exists(f.ctx.launcherConfig));
  QVERIFY(!QFileInfo::exists(f.ctx.javaConfig));
  QVERIFY(f.downloads.requests.isEmpty());
  QVERIFY(f.page.close());
}

void JavaSettingsSectionTest::permissionsAndServices() {
  Fixture f;
  f.allowed = false;
  QVERIFY(f.open());
  QVERIFY(!f.section->canWrite());
  QVERIFY(!control<QLabel>(f.page, "javaAccess")->text().isEmpty());
  for (auto *name :
       {"addRuntime", "removeRuntime", "rescanRuntimes", "startRuntimeInstall"})
    QVERIFY(!f.button(name)->isEnabled());
  for (auto *name :
       {"autoInstallJava", "autoUpdateJava", "scanJavaOnStartup"})
    QVERIFY(!f.option(name)->isEnabled());
  f.allowed = true;
  f.button("retryJavaAccess")->click();
  QVERIFY(f.section->canWrite());
  f.option("autoUpdateJava")->click();
  f.allowed = false; // 没有通知时，执行操作仍须重新检查权限。
  f.button("settingsApply")->click();
  QCOMPARE(f.saves, 0);
  QVERIFY(!f.section->canWrite());
  QVERIFY(f.button("settingsDiscard")->isEnabled());
  f.button("settingsDiscard")->click();
  QVERIFY(!f.option("autoUpdateJava")->isChecked());
  f.allowed = true;
  f.section->contextChanged();
  QVERIFY(f.section->canWrite());
  QVERIFY(!f.page.findChild<QCheckBox *>("useGraalVM"));
  QVERIFY(!QFileInfo::exists(f.ctx.launcherConfig));

  Fixture noSave;
  auto bindings = noSave.bindings();
  bindings.saveJava = {};
  QVERIFY(noSave.page.registerPage(
      makeJavaSettingsPage(noSave.ctx, noSave.downloads, bindings)));
  noSave.page.show();
  QVERIFY(!noSave.option("scanJavaOnStartup")->isEnabled());
  QVERIFY(!noSave.button("addRuntime")->isEnabled());
  QVERIFY(noSave.button("startRuntimeInstall")->isEnabled());
  QVERIFY(control<QLabel>(noSave.page, "javaAccess")->isVisible());

  Fixture noAccess;
  QVERIFY(noAccess.page.registerPage(
      makeJavaSettingsPage(noAccess.ctx, noAccess.downloads)));
  noAccess.page.show();
  QVERIFY(!noAccess.button("startRuntimeInstall")->isEnabled());

  Fixture missing;
  {
    LocalDownloads temporary;
    QVERIFY(missing.page.registerPage(
        makeJavaSettingsPage(missing.ctx, temporary, missing.bindings())));
  }
  missing.page.show();
  QVERIFY(!missing.button("startRuntimeInstall")->isEnabled());
  QVERIFY(!missing.option("autoInstallJava")->isEnabled());
  QVERIFY(control<QLabel>(missing.page, "javaDownloadHint")->isVisible());
  QVERIFY(missing.button("addRuntime")->isEnabled());

  Fixture unsupported;
  unsupported.ctx.cpuArch = "x86";
  QVERIFY(unsupported.open());
  QVERIFY(!unsupported.button("startRuntimeInstall")->isEnabled());
  QVERIFY(control<QLabel>(unsupported.page, "javaDownloadHint")->isVisible());
}

void JavaSettingsSectionTest::scanAndAliases() {
  Fixture f;
  const auto first = localJava(f.tmp.filePath("scan/jdk-17"));
  const auto second = localJava(f.tmp.filePath("scan/jdk-21"), "21.0.3");
  QVERIFY(QDir().mkpath(f.tmp.filePath("scan/invalid")));
  const jvmInfo stale{QDir(f.tmp.filePath("stale")), "8", "Gone"};
  QString alias = first.path.absolutePath();
#ifndef Q_OS_WIN
  alias = f.tmp.filePath("scan/default");
  QVERIFY(QFile::link(first.path.absolutePath(), alias));
#endif
  f.ctx.jvmList = {first, stale};
  f.ctx.settings.preferredJava = alias;
  QVERIFY(f.open());
  auto *scan = f.button("rescanRuntimes");
  scan->click();
  QVERIFY(f.section->state().busy);
  QVERIFY(!f.button("settingsApply")->isEnabled());
  scan->click();
  QVERIFY(!f.section->state().busy && !f.section->state().dirty);
  QCOMPARE(f.list()->count(), 2);
  scan->click();
  QTRY_VERIFY(!f.section->state().busy);
  QCOMPARE(f.list()->count(), 3);
  QCOMPARE(f.preferred()->currentData().toString(), alias);
  QCOMPARE(f.ctx.jvmList.size(), 2);
  QVERIFY(f.section->state().dirty);
  scan->click();
  QTRY_VERIFY(!f.section->state().busy);
  QCOMPARE(f.list()->count(), 3);
  QCOMPARE(f.saves, 0);
  f.choice = alias;
  f.button("addRuntime")->click();
  QCOMPARE(f.preferred()->currentData().toString(), alias);
  QCOMPARE(f.list()->count(), 3);
  f.list()->setCurrentRow(1);
  QVERIFY(control<QLabel>(f.page, "runtimeDetails")->text().contains("不可用"));
  f.button("removeRuntime")->click();
  QCOMPARE(f.preferred()->currentData().toString(), alias);
  QCOMPARE(f.list()->count(), 2);
  f.button("settingsApply")->click();
  QCOMPARE(f.saves, 1);
  QCOMPARE(f.ctx.jvmList.last().path, second.path);
  QCOMPARE(f.ctx.settings.preferredJava, alias);
  QCOMPARE(f.ctx.jvmList.first().path, first.path);
  QVERIFY(!f.section->state().dirty);
  scan->click();
  QTRY_VERIFY(!f.section->state().busy);
  QVERIFY(!f.section->state().dirty);
}

void JavaSettingsSectionTest::scanDuringChanges() {
  Fixture f;
  const auto extra = localJava(f.tmp.filePath("external"));
  localJava(f.tmp.filePath("scan/local"));
  QVERIFY(f.open());
  auto *scan = f.button("rescanRuntimes");
  scan->click();
  f.ctx.jvmList.append(extra);
  f.ctx.settings.autoInstallJava = true;
  f.section->contextChanged();
  QTRY_VERIFY(!f.section->state().busy);
  QCOMPARE(f.list()->count(), 2);
  QVERIFY(f.option("autoInstallJava")->isChecked());
  QVERIFY(f.section->state().dirty);
  f.button("settingsDiscard")->click();
  QCOMPARE(f.list()->count(), 1);
  f.option("autoUpdateJava")->click();
  scan->click();
  f.ctx.settings.scanJavaOnStartup = false;
  f.section->contextChanged();
  QTRY_VERIFY(!f.section->state().busy);
  QCOMPARE(f.section->state().error, Error::Save);
  QCOMPARE(f.list()->count(), 1);
  QVERIFY(f.option("autoUpdateJava")->isChecked());
  f.button("settingsDiscard")->click();
  QVERIFY(!f.option("scanJavaOnStartup")->isChecked());
  scan->click();
  f.allowed = false;
  f.section->contextChanged();
  QVERIFY(!f.section->state().busy && !f.section->canWrite());
  QCOMPARE(f.list()->count(), 1);
}

void JavaSettingsSectionTest::addRemoveAndValidate() {
  Fixture f;
  const auto first = localJava(f.tmp.filePath("java 17"));
  const auto second = localJava(f.tmp.filePath("java 21"), "21.0.1");
  QVERIFY(f.open());
  auto *add = f.button("addRuntime");
  add->click(); // 取消选择
  QVERIFY(!f.section->state().dirty);
  f.choice = f.tmp.path();
  add->click();
  QCOMPARE(f.section->state().error, Error::Operation);
  QVERIFY(!f.section->state().dirty);
  f.choice = first.path.absolutePath();
  add->click();
  QCOMPARE(f.section->state().error, Error::None);
  QCOMPARE(f.preferred()->currentData().toString(), f.choice);
  QVERIFY(f.ctx.jvmList.isEmpty());
  f.choice = second.path.absolutePath();
  add->click();
  add->click();
  QCOMPARE(f.list()->count(), 2);
  QCOMPARE(f.preferred()->currentData().toString(), f.choice);
  f.list()->setCurrentRow(0);
  f.button("removeRuntime")->click();
  QCOMPARE(f.list()->count(), 1);
  QCOMPARE(f.preferred()->currentData().toString(), f.choice);
  QVERIFY(JvmScanner::inspect(first.path));
  QVERIFY(QFile::rename(second.path.filePath("release"),
                        second.path.filePath("unavailable")));
  f.button("settingsApply")->click();
  QCOMPARE(f.saves, 0);
  QCOMPARE(f.section->state().error, Error::Validation);
  QVERIFY(!f.button("settingsApply")->isEnabled());
  QVERIFY(f.section->state().dirty);
  f.button("removeRuntime")->click();
  QCOMPARE(f.preferred()->currentIndex(), 0);
  QVERIFY(!f.section->state().dirty);
  QVERIFY(f.ctx.jvmList.isEmpty());
  QVERIFY(!QFileInfo::exists(f.ctx.javaConfig));

  // 原本独立存在的首选路径只供显示，不在应用其他选项时写入候选列表。
  f.ctx.settings.preferredJava = first.path.absolutePath();
  f.page.refreshCurrentPage();
  QCOMPARE(f.preferred()->currentData().toString(), first.path.absolutePath());
  QCOMPARE(f.list()->count(), 0);
  f.option("autoUpdateJava")->click();
  f.button("settingsApply")->click();
  QVERIFY(f.ctx.jvmList.isEmpty());
  QCOMPARE(f.ctx.settings.preferredJava, first.path.absolutePath());
}

void JavaSettingsSectionTest::commitJavaSettings_data() {
  QTest::addColumn<bool>("initialized");
  QTest::newRow("before setup") << false;
  QTest::newRow("after setup") << true;
}

void JavaSettingsSectionTest::commitJavaSettings() {
  QFETCH(bool, initialized);
  Fixture f;
  f.ctx.settings.initialized = initialized;
  f.ctx.requireInit = !initialized;
  const auto local = localJava(f.tmp.filePath("local"));
  f.ctx.jvmList = {local};
  QVERIFY(f.open());
  QSignalSpy committed(f.section, &JavaSettingsSection::javaChanged);
  f.option("autoInstallJava")->click();
  f.option("scanJavaOnStartup")->click();
  f.preferred()->setCurrentIndex(1);
  QCOMPARE(committed.count(), 0);
  QVERIFY(f.section->state().dirty);
  QVERIFY(!f.ctx.settings.autoInstallJava);
  QVERIFY(f.ctx.settings.preferredJava.isEmpty());
  QCOMPARE(f.ctx.requireInit, !initialized);
  QVERIFY(!QFileInfo::exists(f.ctx.launcherConfig));
  QVERIFY(!QFileInfo::exists(f.ctx.javaConfig));
  f.button("settingsDiscard")->click();
  QVERIFY(!f.section->state().dirty);

  f.option("autoInstallJava")->click();
  f.option("autoUpdateJava")->click();
  f.option("scanJavaOnStartup")->click();
  f.preferred()->setCurrentIndex(1);
  f.ctx.settings.defaultAccount = QUuid::createUuid().toString(QUuid::Id128);
  f.ctx.settings.defaultDirectory = f.tmp.path();
  f.ctx.settings.defaultLaunchMode = "jni";
  f.ctx.settings.checkLauncherUpdates = true;
  f.section->contextChanged();
  QVERIFY(f.section->state().dirty);
  f.button("settingsApply")->click();
  QVERIFY(f.busyDuringCommit);
  QCOMPARE(committed.count(), 1);
  QCOMPARE(f.saves, 1);
  QVERIFY(!f.section->state().dirty);
  AppContext reloaded(f.configDirectory());
  QCOMPARE(reloaded.settings.initialized, initialized);
  QCOMPARE(reloaded.requireInit, !initialized);
  QCOMPARE(reloaded.settings.defaultDirectory, f.tmp.path());
  QCOMPARE(reloaded.settings.defaultAccount, f.ctx.settings.defaultAccount);
  QVERIFY(!reloaded.settings.defaultAccount.isEmpty());
  QCOMPARE(reloaded.settings.defaultLaunchMode, "jni");
  QVERIFY(reloaded.settings.checkLauncherUpdates);
  QVERIFY(!QJsonDocument::fromJson(readBytes(f.ctx.launcherConfig)).object().contains("useGraalVM"));
  QCOMPARE(reloaded.settings.preferredJava, local.path.absolutePath());
  QVERIFY(reloaded.settings.autoInstallJava &&
          reloaded.settings.autoUpdateJava);
  QVERIFY(!reloaded.settings.scanJavaOnStartup);
  QCOMPARE(reloaded.jvmList.size(), 1);
  QVERIFY(!QFileInfo::exists(f.ctx.dotMinecraftConfig));
  QVERIFY(
      !QFileInfo::exists(f.configDirectory().filePath("onlineProfiles.json")));
  QVERIFY(
      !QFileInfo::exists(f.configDirectory().filePath("offlineProfiles.json")));
}

void JavaSettingsSectionTest::conflictAndRetry() {
  Fixture f;
  QVERIFY(f.open());
  f.option("autoUpdateJava")->click();
  f.ctx.settings.autoInstallJava = true;
  f.button("settingsApply")->click();
  QCOMPARE(f.saves, 0);
  QVERIFY(f.section->state().dirty);
  QCOMPARE(f.section->state().error, Error::Save);
  QVERIFY(f.status().contains("其他位置"));
  QVERIFY(f.option("autoUpdateJava")->isChecked());
  QVERIFY(f.ctx.settings.autoInstallJava && !f.ctx.settings.autoUpdateJava);
  QVERIFY(!QFileInfo::exists(f.ctx.launcherConfig));
  f.button("settingsDiscard")->click();
  QVERIFY(f.option("autoInstallJava")->isChecked());
  QVERIFY(!f.option("autoUpdateJava")->isChecked());

  f.option("scanJavaOnStartup")->click();
  f.ctx.jvmList.append(localJava(f.tmp.filePath("added-elsewhere")));
  f.section->contextChanged();
  QCOMPARE(f.section->state().error, Error::Save);
  f.button("settingsApply")->click();
  QCOMPARE(f.saves, 0);
  QCOMPARE(f.list()->count(), 0);
  f.button("settingsDiscard")->click();
  QCOMPARE(f.list()->count(), 1);

  f.failSave = true;
  f.option("autoUpdateJava")->click();
  f.button("settingsApply")->click();
  QCOMPARE(f.saves, 1);
  QVERIFY(f.busyDuringCommit);
  QVERIFY(!f.section->state().busy && f.section->state().dirty);
  QVERIFY(!f.status().contains("private"));
  QCOMPARE(control<QLabel>(f.page, "javaSettingsStatus")->textFormat(),
           Qt::PlainText);
  QVERIFY(!f.ctx.settings.autoUpdateJava);
  QVERIFY(f.button("settingsApply")->isEnabled());
  f.failSave = false;
  f.button("settingsApply")->click();
  QCOMPARE(f.saves, 2);
  QVERIFY(f.ctx.settings.autoUpdateJava);
  QVERIFY(!f.section->state().dirty);
  QCOMPARE(f.section->state().error, Error::None);
}

void JavaSettingsSectionTest::saveBoundary() {
  Fixture f;
  QVERIFY(f.open());
  f.option("autoUpdateJava")->click();
  const auto revoke =
      connect(f.section, &SettingsSection::stateChanged, &f.page, [&] {
        if (f.section->state().busy)
          f.allowed = false;
      });
  f.button("settingsApply")->click();
  QCOMPARE(f.saves, 0);
  QVERIFY(!f.section->state().busy && f.section->state().dirty &&
          !f.section->canWrite());
  disconnect(revoke);
  f.allowed = true;
  f.section->contextChanged();
  // 首次设置由常规页在本页编辑期间完成。这里必须保留最新状态。
  f.ctx.settings.initialized = true;
  f.ctx.requireInit = false;
  f.button("settingsApply")->click();
  QCOMPARE(f.saves, 1);
  QVERIFY(f.ctx.settings.initialized && !f.ctx.requireInit);
  const auto disk =
      QJsonDocument::fromJson(readBytes(f.ctx.launcherConfig)).object();
  QCOMPARE(disk.value("initialized"), QJsonValue(true));
  QCOMPARE(disk.value("autoUpdateJava"), QJsonValue(true));

  Fixture unconfirmed;
  auto bindings = unconfirmed.bindings();
  bindings.saveJava = [](LauncherSettings,
                         QList<jvmInfo>) -> std::expected<void, QString> {
    return {}; // 模拟回调错误地报告成功，但没有确认到同一上下文。
  };
  QVERIFY(unconfirmed.page.registerPage(
      makeJavaSettingsPage(unconfirmed.ctx, unconfirmed.downloads, bindings)));
  unconfirmed.page.show();
  unconfirmed.option("autoUpdateJava")->click();
  unconfirmed.button("settingsApply")->click();
  QCOMPARE(unconfirmed.section->state().error, Error::Save);
  QVERIFY(unconfirmed.section->state().dirty);
  QVERIFY(!unconfirmed.ctx.settings.autoUpdateJava);
}

void JavaSettingsSectionTest::lifetimeDuringInstall() {
  Fixture f;
  f.downloads.hold = true;
  QVERIFY(f.downloads.offer(zml::java::targetFor(f.ctx, 21).value()));
  {
    SettingsPage owner;
    QVERIFY(owner.registerPage(
        makeJavaSettingsPage(f.ctx, f.downloads, f.bindings())));
    owner.show();
    control<QPushButton>(owner, "startRuntimeInstall")->click();
    QTRY_COMPARE(f.downloads.requests.size(), 1);
    QVERIFY(f.section->state().busy);
    QCOMPARE(owner.pendingPageKeys(), QStringList{"java"});
    QVERIFY(!owner.close());
  }
  QVERIFY(f.section.isNull());
  const auto task = f.downloads.requests.first();
  const auto staging = task->directory();
  QVERIFY(QDir(staging).exists());
  f.downloads.finish(task);
  QTRY_VERIFY(!QDir(staging).exists());
  QVERIFY(f.ctx.jvmList.isEmpty());
  QVERIFY(!QFileInfo::exists(f.ctx.javaConfig));
  QVERIFY(!QFileInfo::exists(f.ctx.launcherConfig));
}

void JavaSettingsSectionTest::installMergeAndReuse() {
  Fixture f;
  const auto first = localJava(f.tmp.filePath("first"));
  const auto second = localJava(f.tmp.filePath("second"), "21.0.2");
  f.ctx.jvmList = {first, second};
  QVERIFY(f.downloads.offer(zml::java::targetFor(f.ctx, 21).value()));
  QVERIFY(f.open());
  QSignalSpy tasks(f.section, &JavaSettingsSection::taskAdded);
  QSignalSpy changed(f.section, &JavaSettingsSection::javaChanged);
  f.preferred()->setCurrentIndex(2);
  f.list()->setCurrentRow(0);
  f.button("removeRuntime")->click();
  f.option("autoUpdateJava")->click();
  f.install21();
  QVERIFY(f.section->state().dirty && f.section->state().busy);
  QVERIFY(!f.button("settingsApply")->isEnabled());
  QVERIFY(!f.button("settingsDiscard")->isEnabled());
  QVERIFY(!f.page.close());
  QTRY_VERIFY(!f.section->state().busy);
  QCOMPARE(f.section->state().error, Error::None);
  QCOMPARE(tasks.count(), 2);
  QCOMPARE(changed.count(), 1);
  QCOMPARE(f.downloads.tasks().size(), 2);
  for (const auto &task : f.downloads.tasks()) {
    QCOMPARE(task->category(), DownloadTask::Category::Java);
    QVERIFY(task->isManaged());
  }
  QCOMPARE(tasks.at(0).first().value<DownloadTaskPtr>(),
           f.downloads.requests.first());
  QCOMPARE(tasks.at(1).first().value<DownloadTaskPtr>(),
           f.downloads.requests.last());
  QCOMPARE(f.ctx.jvmList.size(), 3);
  QCOMPARE(f.list()->count(), 2);
  const auto managed = f.ctx.jvmList.first().path;
  QVERIFY(JvmScanner::inspect(managed));
  QCOMPARE(f.list()->item(0)->data(Qt::UserRole).toString(),
           managed.absolutePath());
  QCOMPARE(f.list()->item(1)->data(Qt::UserRole).toString(),
           second.path.absolutePath());
  QCOMPARE(f.preferred()->currentData().toString(), second.path.absolutePath());
  QVERIFY(f.option("autoUpdateJava")->isChecked());
  QVERIFY(f.ctx.settings.preferredJava.isEmpty() &&
          !f.ctx.settings.autoUpdateJava);
  QVERIFY(f.section->state().dirty);
  QVERIFY(!QFileInfo::exists(f.ctx.launcherConfig));
  QVERIFY(readBytes(f.ctx.javaConfig).contains("21.0.7"));
  f.button("settingsDiscard")->click();
  QVERIFY(!f.section->state().dirty);
  QCOMPARE(f.list()->count(), 3);
  QCOMPARE(f.preferred()->currentIndex(), 0);
  QVERIFY(!f.option("autoUpdateJava")->isChecked());
  QVERIFY(JvmScanner::inspect(managed));

  f.install21();
  QTRY_VERIFY(!f.section->state().busy);
  QCOMPARE(tasks.count(), 3); // 复用时只重新获取清单。
  QCOMPARE(changed.count(), 2);
  QCOMPARE(f.ctx.jvmList.first().path, managed);
  QCOMPARE(f.list()->count(), 3);
  QVERIFY(!f.section->state().dirty);

  f.list()->setCurrentRow(0);
  f.button("removeRuntime")->click();
  f.install21();
  QTRY_VERIFY(!f.section->state().busy);
  QCOMPARE(f.list()->count(), 2);
  QVERIFY(f.section->state().dirty);
  f.button("settingsDiscard")->click();
  QCOMPARE(f.list()->count(), 3);

  f.preferred()->setCurrentIndex(3);
  f.list()->setCurrentRow(1);
  f.button("removeRuntime")->click();
  f.option("autoUpdateJava")->click();
  f.install21();
  QTRY_VERIFY(!f.section->state().busy);
  f.button("settingsApply")->click();
  QCOMPARE(f.saves, 1);
  QCOMPARE(f.ctx.jvmList.size(), 2);
  QCOMPARE(f.ctx.jvmList.first().path, managed);
  QCOMPARE(f.ctx.jvmList.last().path, second.path);
  QCOMPARE(f.ctx.settings.preferredJava, second.path.absolutePath());
  QVERIFY(f.ctx.settings.autoUpdateJava);
  QVERIFY(!f.ctx.settings.initialized && f.ctx.requireInit);
  QVERIFY(JvmScanner::inspect(first.path));
  AppContext reloaded(f.configDirectory());
  QCOMPARE(reloaded.jvmList.first().path, managed);
  QCOMPARE(reloaded.jvmList.size(), 2);
}

void JavaSettingsSectionTest::installFailureAndCancel() {
  Fixture f;
  QVERIFY(f.open());
  f.option("autoInstallJava")->click();
  QSignalSpy saved(f.section, &JavaSettingsSection::javaChanged);
  f.downloads.reject = true;
  f.install21();
  QTRY_VERIFY(!f.section->state().busy);
  QCOMPARE(f.section->state().error, Error::Operation);
  QVERIFY(f.button("startRuntimeInstall")->isEnabled());
  QVERIFY(f.section->state().dirty);
  f.downloads.reject = false;
  f.install21(); // 无清单的后端，下载立即失败。
  QTRY_VERIFY(!f.section->state().busy);
  QCOMPARE(f.section->state().error, Error::Operation);
  auto *status = control<QLabel>(f.page, "runtimeInstallStatus");
  QCOMPARE(status->textFormat(), Qt::PlainText);
  QVERIFY(!status->text().contains("private"));
  QVERIFY(!QFileInfo::exists(f.ctx.javaConfig));

  f.downloads.hold = true;
  QVERIFY(f.downloads.offer(zml::java::targetFor(f.ctx, 21).value()));
  f.install21();
  QTRY_COMPARE(f.downloads.requests.size(), 2);
  QVERIFY(f.button("cancelRuntimeInstall")->isVisible());
  QVERIFY(f.section->state().busy);
  auto *progress = control<QProgressBar>(f.page, "runtimeProgress");
  QCOMPARE(progress->value(), 30);
  f.button("cancelRuntimeInstall")->click();
  QVERIFY(f.section->state().dirty && !f.section->state().busy);
  QVERIFY(f.option("autoInstallJava")->isChecked());
  auto late = f.downloads.requests.last();
  const auto path = late->directory();
  QVERIFY(QDir(path).exists());
  f.downloads.finish(late);
  QTRY_VERIFY(!QDir(path).exists());
  QCOMPARE(saved.count(), 0);
  QVERIFY(f.ctx.jvmList.isEmpty());

  f.install21();
  QTRY_COMPARE(f.downloads.requests.size(), 3);
  f.allowed = false;
  f.section->contextChanged();
  QVERIFY(!f.section->state().busy && !f.section->canWrite());
  f.downloads.finish(f.downloads.requests.last());
  QCOMPARE(saved.count(), 0);
  QVERIFY(f.button("settingsDiscard")->isEnabled());
  f.button("settingsDiscard")->click();
  f.allowed = true;
  f.section->contextChanged();
  f.downloads.hold = false;
  f.install21();
  QTRY_VERIFY(!f.section->state().busy);
  QCOMPARE(saved.count(), 1);
  QVERIFY(!f.section->state().dirty);
  QCOMPARE(f.ctx.jvmList.size(), 1);
  QVERIFY(!f.ctx.settings.autoInstallJava);
  QVERIFY(!QFileInfo::exists(f.ctx.launcherConfig));
}

void JavaSettingsSectionTest::retryKeepsSelectedMajor() {
  Fixture f;
  QVERIFY(f.open());
  auto *versions = control<QComboBox>(f.page, "runtimeMajor");
  auto *start = f.button("startRuntimeInstall");
  versions->setCurrentIndex(versions->findData(17));
  QVERIFY(!f.section->state().dirty);
  start->click();
  QTRY_COMPARE(f.section->state().error, Error::Operation);
  QVERIFY(start->text().contains("重试"));
  f.page.hide();
  f.page.show();
  QCOMPARE(versions->currentData().toInt(), 17);
  QCOMPARE(f.section->state().error, Error::Operation);
  const auto target = zml::java::targetFor(f.ctx, 17).value();
  QVERIFY(f.downloads.offer(target));
  start->click();
  QTRY_VERIFY(!f.section->state().busy);
  QCOMPARE(f.section->state().error, Error::None);
  QCOMPARE(f.downloads.requests.at(1)->urls().first(), target.manifestUrl());
  QCOMPARE(f.ctx.jvmList.first().version, "17.0.7");
  versions->setCurrentIndex(versions->findData(21));
  start->click();
  QTRY_COMPARE(f.section->state().error, Error::Operation);
  versions->setCurrentIndex(versions->findData(17));
  QVERIFY(!start->text().contains("重试"));
  QCOMPARE(f.section->state().error, Error::None);
  QVERIFY(control<QLabel>(f.page, "runtimeInstallStatus")->isHidden());
}

void JavaSettingsSectionTest::externalInstallAndConflict() {
  Fixture f;
  const auto first = localJava(f.tmp.filePath("first"));
  const auto installed = localJava(f.tmp.filePath("installed"));
  const auto unknown = localJava(f.tmp.filePath("extra"));
  f.ctx.jvmList = {first};
  QVERIFY(f.open());
  f.button("removeRuntime")->click();
  f.option("autoUpdateJava")->click();
  f.section->runtimeAdded(unknown.path.absolutePath());
  QCOMPARE(f.list()->count(), 0);
  f.ctx.jvmList.prepend(installed);
  f.section->runtimeAdded(installed.path.absolutePath());
  QCOMPARE(f.list()->count(), 1);
  QCOMPARE(f.list()->item(0)->data(Qt::UserRole).toString(),
           installed.path.absolutePath());
  QVERIFY(f.section->state().dirty);
  f.button("settingsApply")->click();
  QCOMPARE(f.saves, 1);
  QCOMPARE(f.ctx.jvmList.size(), 1);
  QCOMPARE(f.ctx.jvmList.first().path, installed.path);

  f.option("scanJavaOnStartup")->click();
  f.downloads.hold = true;
  QVERIFY(f.downloads.offer(zml::java::targetFor(f.ctx, 21).value()));
  f.install21();
  QTRY_COMPARE(f.downloads.requests.size(), 1);
  f.ctx.jvmList.append(unknown);
  f.ctx.settings.preferredJava = unknown.path.absolutePath();
  f.downloads.hold = false;
  f.downloads.finish(f.downloads.requests.first());
  QTRY_VERIFY(!f.section->state().busy);
  QCOMPARE(f.section->state().error, Error::Save);
  QVERIFY(f.status().contains("其他位置"));
  QCOMPARE(f.list()->count(), 2);
  QCOMPARE(f.ctx.jvmList.size(), 3);
  QVERIFY(f.section->state().dirty);
  f.button("settingsApply")->click();
  QCOMPARE(f.saves, 1);
  QCOMPARE(f.ctx.settings.preferredJava, unknown.path.absolutePath());
  f.button("settingsDiscard")->click();
  QCOMPARE(f.preferred()->currentData().toString(),
           unknown.path.absolutePath());
  QCOMPARE(f.list()->count(), 3);
  QVERIFY(!f.section->state().dirty);
}

void JavaSettingsSectionTest::layoutAndHost() {
  const auto palette = QApplication::palette();
  const auto restore = qScopeGuard([&] { QApplication::setPalette(palette); });
  Fixture f;
  f.ctx.jvmList = {localJava(f.tmp.filePath("JDK-" + QString(160, 'x'))),
                   localJava(f.tmp.filePath("jdk-21"), "21.0.4")};
  f.ctx.jvmList.first().name = QString(200, 'W');
  TabManager tabs;
  auto *other = new QWidget;
  auto *settings = new SettingsPage;
  QVERIFY(settings->registerPage(
      makeJavaSettingsPage(f.ctx, f.downloads, f.bindings())));
  tabs.createTab("首页", other);
  tabs.createTab("设置", settings);
  connect(settings, &SettingsPage::closeBlocked, settings,
          [&tabs, settings] { tabs.selectTab(settings); });
  MainWindow window(tabs);
  window.resize(1200, 800);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));
  QVERIFY(!f.section);
  QTest::keyClick(&window, Qt::Key_2, Qt::ControlModifier);
  QTRY_VERIFY(f.section && f.section->isVisible());
  auto *area = qobject_cast<QScrollArea *>(
      control<QStackedWidget>(window, "settingsContent")->currentWidget());
  QVERIFY(area && area->widget() == f.section);
  auto *outer =
      qobject_cast<QScrollArea *>(window.layout()->itemAt(1)->widget());
  QVERIFY(outer);
  auto *choice = control<QComboBox>(window, "defaultJavaSelector");
  choice->setCurrentIndex(1);
  QVERIFY(choice->currentText().startsWith("Java 17.0.1"));
  QVERIFY(choice->currentText().contains("JDK-"));
  auto *apply = control<QPushButton>(window, "settingsApply");
  QTRY_VERIFY(apply->isEnabled());
  QTRY_COMPARE(area->horizontalScrollBar()->maximum(), 0);
  const auto preview = [&](const QString &name) {
    QCoreApplication::processEvents();
    if (qEnvironmentVariableIsSet("ZML_JAVA_PREVIEW"))
      QVERIFY(window.grab().save(name + ".png"));
  };
  preview("java-wide");
  window.resize(720, 480);
  QTRY_COMPARE(outer->horizontalScrollBar()->maximum(), 0);
  QTRY_COMPARE(area->horizontalScrollBar()->maximum(), 0);
  QTRY_VERIFY(area->verticalScrollBar()->maximum() > 0);
  QVERIFY(
      window.rect().contains(apply->mapTo(&window, apply->rect().center())));
  preview("java-narrow");
  QPalette dark = palette;
  dark.setColor(QPalette::Window, QColor("#25272b"));
  dark.setColor(QPalette::Button, QColor("#25272b"));
  dark.setColor(QPalette::Base, QColor("#191b1e"));
  dark.setColor(QPalette::Text, QColor("#f1f3f7"));
  dark.setColor(QPalette::WindowText, QColor("#f1f3f7"));
  dark.setColor(QPalette::ButtonText, QColor("#f1f3f7"));
  const auto style = window.styleSheet();
  QApplication::setPalette(dark);
  QTRY_VERIFY(style != window.styleSheet());
  QTRY_COMPARE(area->horizontalScrollBar()->maximum(), 0);
  area->ensureWidgetVisible(control<QCheckBox>(window, "autoInstallJava"), 0,
                            70);
  preview("java-dark-options");
  area->verticalScrollBar()->setValue(area->verticalScrollBar()->maximum());
  QTRY_VERIFY(
      !control<QPushButton>(window, "startRuntimeInstall")->visibleRegion().isEmpty());
  preview("java-dark");
  auto *bar = control<TopBar>(window, "launcherBar");
  QToolButton *minimize = nullptr, *close = nullptr;
  for (auto *action : bar->findChildren<QToolButton *>()) {
    if (action->accessibleName() == "最小化")
      minimize = action;
    if (action->accessibleName() == "关闭")
      close = action;
  }
  QVERIFY(minimize && close);
  if (QApplication::platformName() == "offscreen") {
    const auto before = window.pos();
    const auto start = bar->rect().center();
    QTest::mousePress(bar, Qt::LeftButton, Qt::NoModifier, start);
    QTest::mouseMove(bar, start + QPoint(20, 8));
    QTest::mouseRelease(bar, Qt::LeftButton, Qt::NoModifier, start);
    QVERIFY(window.pos() != before);
  }
  QTest::mouseClick(minimize, Qt::LeftButton);
  QTRY_VERIFY(window.isMinimized());
  window.showNormal();
  QTRY_VERIFY(!window.isMinimized());
  tabs.selectTab(other);
  QTRY_VERIFY(!settings->isVisible());
  QTest::mouseClick(close, Qt::LeftButton);
  QTRY_VERIFY(window.isVisible() && settings->isVisible());
  QCOMPARE(choice->currentIndex(), 1);
  control<QPushButton>(window, "settingsDiscard")->click();
  QTest::mouseClick(close, Qt::LeftButton);
  QTRY_VERIFY(!window.isVisible());
}

int main(int argc, char **argv) {
  QTemporaryDir home;
  if (!home.isValid())
    return 1;
  for (auto name : {"HOME", "XDG_CONFIG_HOME", "XDG_CACHE_HOME",
                    "XDG_DATA_HOME", "XDG_RUNTIME_DIR"})
    qputenv(name, home.path().toUtf8());
  qputenv("DBUS_SESSION_BUS_ADDRESS", "disabled:");
  QStandardPaths::setTestModeEnabled(true);
  QApplication app(argc, argv);
  app.setQuitOnLastWindowClosed(false);
  JavaSettingsSectionTest test;
  return QTest::qExec(&test, argc, argv);
}

#include "JavaSettingsSectionTest.moc"
