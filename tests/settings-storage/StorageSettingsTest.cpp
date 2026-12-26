#include "AppContext/AppContext.hpp"
#include "File/HardLink.hpp"
#include "Gui/MainWindow.hpp"
#include "Gui/StorageSettingsSection.hpp"
#include "Gui/TabManager.hpp"
#include "Gui/TopBar.hpp"
#include <QCheckBox>
#include <QCryptographicHash>
#include <QLabel>
#include <QLineEdit>
#include <QLockFile>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSemaphore>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QTabBar>
#include <QTableView>
#include <QTemporaryDir>
#include <QThreadPool>
#include <QToolButton>
#include <QtTest>
#ifdef Q_OS_LINUX
#include <sys/stat.h>
#endif

namespace st = zml::storage;
using Section = StorageSettingsSection;
using Error = SettingsSection::Error;

namespace {
bool put(const QString &path, const QByteArray &data) {
  QFile file(path);
  return QDir().mkpath(QFileInfo(path).absolutePath()) && file.open(QIODevice::WriteOnly) &&
         file.write(data) == data.size() && file.flush();
}

QByteArray readFile(const QString &path) {
  QFile file(path);
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

QByteArray digest(const QByteArray &bytes) {
  return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
}

QString library(const QString &name) {
  return "/.modlib/modrinth--" + QString::fromLatin1(digest(name.toUtf8())) + "--" + name;
}

// 只在临时根上使用。闸门让测试可确定地在读引用或持锁重验时改变状态。
struct Registry {
  std::atomic_int reads = 0, reserves = 0;
  std::atomic_bool mainThread = false, held = false, refused = false, unavailable = false;
  std::atomic_bool retained = false, pause = false, wrongRoots = false;
  QSemaphore entered, resume;
};

struct Lease {
  explicit Lease(std::shared_ptr<Registry> owner) : owner(std::move(owner)) {}
  ~Lease() { owner->held = false; }
  std::shared_ptr<Registry> owner;
};

SettingsPage::Page otherPage() {
  return {"other", "其他", {}, 5, [](QWidget *p) {
            return new SettingsSection(SettingsSection::SaveMode::Managed, p);
          }};
}
} // namespace

class StorageSettingsTest final : public QObject {
  Q_OBJECT
  std::unique_ptr<QTemporaryDir> temp;
  QString root, second, freeFile, game;
  std::unique_ptr<AppContext> context;
  std::shared_ptr<Registry> registry;
  Section::Snapshot snapshot;
  Section::Services services;
  bool available = true;
  int provided = 0, notified = 0, observed = 0;
  bool noticeWhileHeld = false;
  QStringList affected;
  QPointer<Section> section;

  template <typename T> T *widget(const char *name) const {
    auto *value = section->findChild<T *>(name);
    if (!value)
      qFatal("Missing child: %s", name);
    return value;
  }
  QPushButton *action(const char *name) const { return widget<QPushButton>(name); }
  QCheckBox *box(const char *name = "storageSelectLibrary") const { return widget<QCheckBox>(name); }
  QString text(const char *name = "storageStatus") const { return widget<QLabel>(name)->text(); }
  QString details(const char *name = "storageWarnings") const {
    return widget<QPlainTextEdit>(name)->toPlainText();
  }
  QTableView *table() const { return widget<QTableView>("storageItems"); }

  void mount(SettingsPage &page) {
    QVERIFY(page.registerPage(makeStorageSettingsPage(*context, services)));
    page.resize(960, 720);
    page.show();
    QTRY_VERIFY(section);
    QTRY_VERIFY(!section->state().busy);
  }

  QMessageBox *review() const {
    action("storageReview")->click();
    return section->findChild<QMessageBox *>("storageConfirmation");
  }

  void approve() const {
    auto *dialog = review();
    QVERIFY(dialog);
    auto *button = dialog->findChild<QPushButton *>("storageConfirmDelete");
    QVERIFY(button);
    button->click();
  }

private slots:
  void init() {
    temp = std::make_unique<QTemporaryDir>();
    QVERIFY(temp->isValid());
    root = temp->filePath("游戏甲");
    second = temp->filePath("游戏乙");
    freeFile = root + library("unused.jar");
    game = root + "/instances/仅此实例";
    const auto config = temp->filePath("profile");
    QVERIFY(put(config + "/launcher.json", R"({"initialized":false,"scanJavaOnStartup":false})"));
    context = std::make_unique<AppContext>(QDir(config));
    for (const auto &path : {root, second}) {
      QVERIFY(QDir().mkpath(path + "/zml"));
      auto &entry = context->minecraftDirs.emplaceBack(*context);
      entry.dotMinecraftDirectory = QDir(path);
    }
    QVERIFY(put(freeFile, "free fixture"));
    registry = std::make_shared<Registry>();
    snapshot = {};
    snapshot.allowReclaim = true;
    snapshot.request.roots = {second, root, root};
    snapshot.request.readReferences = [r = registry, first = root,
                                       free = freeFile](const QString &path) -> st::Result<st::References> {
      if (QThread::isMainThread())
        r->mainThread = true;
      ++r->reads;
      if (r->pause.exchange(false)) {
        r->entered.release();
        if (!r->resume.tryAcquire(1, 10000))
          return std::unexpected("fixture timeout");
      }
      if (r->unavailable)
        return std::unexpected("<b>Private diagnostic</b>");
      st::References refs;
      if (r->retained && path == first)
        refs.retainedPaths << QDir(first).relativeFilePath(free);
      return refs;
    };
    snapshot.request.reserve = [r = registry, first = root,
                                other = second](const QStringList &roots) -> st::Result<st::Request::Lease> {
      if (QThread::isMainThread())
        r->mainThread = true;
      ++r->reserves;
      if (roots.count() != 2 || !roots.contains(first) || !roots.contains(other))
        r->wrongRoots = true;
      if (r->refused || r->held.exchange(true))
        return std::unexpected("Private diagnostic");
      return std::make_shared<Lease>(r);
    };
    available = true;
    provided = notified = observed = 0;
    noticeWhileHeld = false;
    affected.clear();
    services = {};
    services.snapshot = [this]() -> std::optional<Section::Snapshot> {
      ++provided;
      if (!available)
        return {};
      return snapshot;
    };
    services.afterReclaim = [this](const QStringList &roots) {
      ++notified;
      affected = roots;
      noticeWhileHeld = registry->held;
    };
    services.observe = [this](Section &s) {
      ++observed;
      section = &s;
    };
  }

  void cleanup() {
    if (!registry || !context)
      return;
    registry->resume.release();
    QVERIFY(QThreadPool::globalInstance()->waitForDone(10000));
    QVERIFY(!section);
    QVERIFY(!registry->mainThread);
    QVERIFY(!registry->held);
    QVERIFY(!registry->wrongRoots);
    QVERIFY(!noticeWhileHeld);
    QCOMPARE(readFile(context->launcherConfig), R"({"initialized":false,"scanJavaOnStartup":false})");
    QVERIFY(context->requireInit && !context->settings.initialized);
    QVERIFY(!QFileInfo::exists(context->dotMinecraftConfig));
    QVERIFY(!QFileInfo::exists(context->javaConfig));
    QVERIFY(!QFileInfo::exists(root + "/zml/instanceSelection.json"));
    context.reset();
    temp.reset();
  }

  void factoryAndUsage() {
    const auto shared = root + library("shared.jar");
    const auto twin = second + library("shared.jar");
    QVERIFY(put(shared, QByteArray(10240, 'a')));
    QVERIFY(QDir().mkpath(QFileInfo(twin).absolutePath()));
    QVERIFY(createHardLink(QFileInfo(shared).filesystemFilePath(), QFileInfo(twin).filesystemFilePath()));
    SettingsPage page;
    auto factory = makeStorageSettingsPage(*context, services);
    QCOMPARE(factory.key, "storage");
    QCOMPARE(factory.order, 70);
    QCOMPARE(factory.title, "存储与备份");
    QVERIFY(!factory.icon.isNull());
    QVERIFY(page.registerPage(factory));
    QVERIFY(!page.registerPage(factory));
    QVERIFY(page.registerPage(otherPage()));
    QCOMPARE(page.pageKeys(), QStringList({"other", "storage"}));
    page.show();
    QCOMPARE(observed, 0);
    QCOMPARE(provided, 0);
    QVERIFY(page.selectPage("storage"));
    QTRY_VERIFY(section && !section->state().busy);
    QCOMPARE(observed, 1);
    QCOMPARE(section->saveMode(), SettingsSection::SaveMode::Managed);
    QVERIFY(section->canWrite());
    QVERIFY(page.pendingPageKeys().isEmpty());
    QVERIFY(!page.findChild<QPushButton *>("settingsApply")->isVisible());
    QVERIFY(!page.findChild<QPushButton *>("settingsDiscard")->isVisible());
    QVERIFY(section->findChildren<QScrollArea *>().isEmpty());
    QVERIFY(section->findChildren<QTabBar *>().isEmpty());
    QCOMPARE(registry->reads.load(), 2);
    QCOMPARE(registry->reserves.load(), 0);
    QVERIFY(text("storageSummary").contains("2 个游戏目录"));
    QVERIFY(text("storageSummary").contains(QLocale().formattedDataSize(10240 + 12, 1)));
    QVERIFY(text("storageReuse").contains("3 个路径对应 2 个文件"));
    QVERIFY(text("storageReuse").contains(QLocale().formattedDataSize(20480 + 12, 1)));
    QVERIFY(text("storageReuse").contains("可共享的文件共 2 个"));
#ifdef Q_OS_LINUX
    struct stat linked{}, single{};
    QVERIFY(::stat(QFile::encodeName(shared).constData(), &linked) == 0);
    QVERIFY(::stat(QFile::encodeName(freeFile).constData(), &single) == 0);
    const auto allocated = QLocale().formattedDataSize((linked.st_blocks + single.st_blocks) * 512, 1);
    const auto saved = QLocale().formattedDataSize(linked.st_blocks * 512, 1);
    QVERIFY(text("storageSummary").contains("占用空间 " + allocated));
    QVERIFY(text("storageReuse").contains("硬链接预计节省 " + saved));
#endif
    auto *usageDetails = section->findChild<QLabel *>("storageReuse");
    QVERIFY(usageDetails && usageDetails->isHidden());
    box("storageByRoot")->click();
    QVERIFY(!usageDetails->isHidden());
    QVERIFY(details("storageRoots").contains(QDir::toNativeSeparators(second)));
    QVERIFY(details("storageRoots").contains(QDir::toNativeSeparators(root)));
    QCOMPARE(table()->model()->rowCount(), 3);
    QVERIFY(box()->isEnabled());
    QVERIFY(!box()->isChecked());
    QVERIFY(!action("storageReview")->isEnabled());
    QCOMPARE(table()->model()->index(1, 0).data().toString(), "仍需使用");
    box()->click();
    box("storageOnlySelected")->click();
    QCOMPARE(table()->model()->rowCount(), 1);
    QVERIFY(details("storageItemDetails").contains(QDir::toNativeSeparators(freeFile)));
    QVERIFY(text("storageEstimate").contains("已选 1 项"));
    QCOMPARE(page.pendingPageKeys(), QStringList{"storage"});
    const int before = provided;
    page.refreshCurrentPage();
    QVERIFY(page.selectPage("other"));
    QVERIFY(page.selectPage("storage"));
    QCOMPARE(provided, before);
    QVERIFY(box()->isChecked());
    QVERIFY(!page.close());
    action("storageDiscard")->click();
    QVERIFY(!box()->isChecked() && !box("storageOnlySelected")->isChecked());
    QCOMPARE(table()->model()->rowCount(), 3);
    QVERIFY(page.close());
    QVERIFY(QFileInfo::exists(freeFile));
    QVERIFY(isSameFile(QFileInfo(shared).filesystemFilePath(), QFileInfo(twin).filesystemFilePath()) == true);
  }

  void filesCountedWithoutCleanupCandidates() {
    QVERIFY(QFile::rename(freeFile, root + "/options.txt"));
    SettingsPage page;
    mount(page);
    QCOMPARE(table()->model()->rowCount(), 0);
    QVERIFY(text("storageSummary").contains(QLocale().formattedDataSize(12, 1)));
    QVERIFY(text().isEmpty());
    QVERIFY(text("storageEstimate").contains("未发现可清理的文件"));
    QVERIFY(!action("storageReview")->isEnabled());
  }

  void serviceUnavailableAndRetry() {
    SettingsPage page;
    available = false;
    mount(page);
    QCOMPARE(section->state().error, Error::Load);
    QVERIFY(!section->canWrite() && !box()->isEnabled());
    available = true;
    snapshot.request.roots = {root};
    action("storageRefresh")->click();
    QCOMPARE(section->state().error, Error::Load);
    QVERIFY(text().contains("部分游戏目录未纳入扫描"));
    QCOMPARE(registry->reads.load(), 0);
    const auto offline = temp->filePath("未挂载");
    context->settings.defaultDirectory = offline;
    snapshot.request.roots = {root, second};
    action("storageRefresh")->click();
    QCOMPARE(section->state().error, Error::Load);
    QVERIFY(text().contains("默认游戏目录"));
    QCOMPARE(registry->reads.load(), 0);
    snapshot.request.roots = {root, second, offline};
    action("storageRefresh")->click();
    QTRY_VERIFY(!section->state().busy);
    QCOMPARE(section->state().error, Error::Load);
    QVERIFY(!QFileInfo::exists(offline));
    QVERIFY(!details().isEmpty());
    context->settings.defaultDirectory.clear();
    snapshot.request.roots = {root, second};
    action("storageRefresh")->click();
    QTRY_VERIFY(section->canWrite());
    QCOMPARE(section->state().error, Error::None);
    QVERIFY(box()->isEnabled() && !box()->isChecked());
    QCOMPARE(registry->reads.load(), 2);
  }

  void noProvider() {
    services.snapshot = {};
    SettingsPage page;
    mount(page);
    QCOMPARE(section->state().error, Error::Load);
    QVERIFY(text().contains("存储服务不可用"));
    QVERIFY(!section->canWrite() && !box()->isEnabled());
    QVERIFY(!action("storageAutomation")->isEnabled());
    QVERIFY(!action("storageLifecycle")->isEnabled());
    QCOMPARE(registry->reads.load(), 0);
  }

  void reportOnly_data() {
    QTest::addColumn<int>("reason");
    QTest::newRow("no retention source") << 0;
    QTest::newRow("no lease service") << 1;
    QTest::newRow("permission revoked") << 2;
    QTest::newRow("incomplete references") << 3;
    QTest::newRow("installer busy") << 4;
    QTest::newRow("no refresh service") << 5;
  }

  void reportOnly() {
    QFETCH(int, reason);
    QLockFile lock(second + "/zml/install.lock");
    switch (reason) {
    case 0:
      snapshot.request.readReferences = {};
      break;
    case 1:
      snapshot.request.reserve = {};
      break;
    case 2:
      snapshot.allowReclaim = false;
      break;
    case 3:
      registry->unavailable = true;
      break;
    case 4:
      QVERIFY(lock.tryLock(0));
      break;
    case 5:
      services.afterReclaim = {};
      break;
    }
    SettingsPage page;
    mount(page);
    QVERIFY(!section->canWrite());
    QVERIFY(text().contains("不能删除文件"));
    QVERIFY(text("storageSummary").contains("占用空间"));
    QVERIFY(!details().contains("Private diagnostic"));
    if (reason == 3 || reason == 4)
      QVERIFY(!details().isEmpty());
    if (reason < 3 || reason == 5)
      QCOMPARE(table()->model()->index(0, 0).data().toString(), "仅供查看");
    box()->click();
    QVERIFY(!box()->isEnabled());
    QVERIFY(!review());
    QVERIFY(page.pendingPageKeys().isEmpty());
    QCOMPARE(notified, 0);
    QCOMPARE(registry->reserves.load(), 0);
    QVERIFY(QFileInfo::exists(freeFile));
  }

  void cancelThenConfirm() {
    const auto otherFile = second + library("free.zip");
    const auto retained = second + "/zml/cloud-sync/account.json";
    QVERIFY(put(otherFile, "zip"));
    QVERIFY(put(retained, "local history"));
    SettingsPage page;
    mount(page);
    box()->click();
    auto *dialog = review();
    QVERIFY(dialog);
    QCOMPARE(dialog->defaultButton(), dialog->button(QMessageBox::Cancel));
    QCOMPARE(dialog->escapeButton(), dialog->button(QMessageBox::Cancel));
    QCOMPARE(dialog->textFormat(), Qt::PlainText);
    QVERIFY(dialog->detailedText().contains(QDir::toNativeSeparators(freeFile)));
    QVERIFY(dialog->detailedText().contains(QDir::toNativeSeparators(otherFile)));
    QVERIFY(!dialog->detailedText().contains(QDir::toNativeSeparators(retained)));
    QVERIFY(!action("storageDiscard")->isEnabled());
    QTest::keyClick(dialog, Qt::Key_Escape);
    QTRY_VERIFY(!section->findChild<QMessageBox *>());
    QCOMPARE(registry->reserves.load(), 0);
    QVERIFY(section->state().dirty && !section->state().busy);
    QVERIFY(QFileInfo::exists(freeFile) && QFileInfo::exists(otherFile));
    QCOMPARE(notified, 0);
    approve();
    QTRY_VERIFY(!section->state().busy);
    QCOMPARE(notified, 1);
    QCOMPARE(registry->reserves.load(), 1);
    QCOMPARE(affected.size(), 2);
    QVERIFY(affected.contains(root) && affected.contains(second));
    QVERIFY(!QFileInfo::exists(freeFile) && !QFileInfo::exists(otherFile));
    QCOMPARE(readFile(retained), "local history");
    QVERIFY(!box()->isEnabled() && !box()->isChecked());
    QVERIFY(text().contains("已永久删除 2 个文件"));
    QCOMPARE(section->state().error, Error::None);
    QVERIFY(page.pendingPageKeys().isEmpty());
    QCOMPARE(table()->model()->rowCount(), 1);
    QCOMPARE(table()->model()->index(0, 0).data().toString(), "仅供查看");
  }

  void changedBeforeCommit_data() {
    QTest::addColumn<int>("change");
    QTest::newRow("retained after preview") << 0;
    QTest::newRow("new hard link") << 1;
    QTest::newRow("busy lease") << 2;
    QTest::newRow("live installer lock") << 3;
    QTest::newRow("new game root") << 4;
    QTest::newRow("revoked permission") << 5;
    QTest::newRow("replaced services") << 6;
    QTest::newRow("new workspaces") << 7;
    QTest::newRow("explicit invalidation") << 8;
    QTest::newRow("null lease") << 9;
    QTest::newRow("fresh lease callback refuses") << 10;
    QTest::newRow("fresh reader adds reference") << 11;
  }

  void changedBeforeCommit() {
    QFETCH(int, change);
    if (change == 9) {
      snapshot.request.reserve = [r = registry](const QStringList &) -> st::Result<st::Request::Lease> {
        ++r->reserves;
        return st::Request::Lease{};
      };
    }
    SettingsPage page;
    mount(page);
    box()->click();
    QPointer<QMessageBox> dialog = review();
    QVERIFY(dialog);
    QLockFile lock(second + "/zml/install.lock");
    switch (change) {
    case 0:
      registry->retained = true;
      break;
    case 1:
      QVERIFY(createHardLink(QFileInfo(freeFile).filesystemFilePath(),
                             QFileInfo(temp->filePath("new-link")).filesystemFilePath()));
      break;
    case 2:
      registry->refused = true;
      break;
    case 3:
      QVERIFY(lock.tryLock(0));
      break;
    case 4:
      snapshot.request.roots << temp->filePath("new-root");
      break;
    case 5:
      snapshot.allowReclaim = false;
      break;
    case 6:
      ++snapshot.revision;
      break;
    case 7:
      snapshot.request.installerWorkspaces.insert(temp->filePath("zml-install-ABC123"), root);
      break;
    case 8:
      section->invalidate();
      break;
    case 10:
      snapshot.request.reserve = [r = registry](const QStringList &) -> st::Result<st::Request::Lease> {
        ++r->reserves;
        return std::unexpected("Private diagnostic");
      };
      break;
    case 11:
      snapshot.request.readReferences = [first = root,
                                         file = freeFile](const QString &dir) -> st::Result<st::References> {
        st::References updated;
        if (dir == first)
          updated.retainedPaths << QDir(first).relativeFilePath(file);
        return updated;
      };
      break;
    }
    if (change != 8)
      dialog->findChild<QPushButton *>("storageConfirmDelete")->click();
    else
      QVERIFY(!dialog || !dialog->isVisible());
    QTRY_VERIFY(!section->state().busy);
    QCOMPARE(section->state().error, Error::Operation);
    const bool submitted = change < 4 || change >= 9;
    QCOMPARE(registry->reserves.load(), submitted ? 1 : 0);
    QCOMPARE(notified, submitted ? 1 : 0);
    QVERIFY(text("storageSummary").contains("已失效"));
    QVERIFY(!details().contains("Private diagnostic"));
    if (submitted)
      QVERIFY(!details().isEmpty());
    QVERIFY(!section->canWrite());
    QVERIFY(!action("storageReview")->isEnabled());
    QVERIFY(!action("storageRefresh")->isEnabled());
    QVERIFY(action("storageDiscard")->isEnabled());
    QVERIFY(section->state().dirty && box()->isChecked());
    QCOMPARE(readFile(freeFile), "free fixture");
    page.refreshCurrentPage();
    QVERIFY(section->state().dirty);
    QVERIFY(!page.close());
    action("storageDiscard")->click();
    QVERIFY(!section->state().dirty);
    QVERIFY(action("storageRefresh")->isEnabled());
    QVERIFY(!box()->isChecked());
    if (change == 0) {
      action("storageRefresh")->click();
      QTRY_VERIFY(!section->state().busy);
      QCOMPARE(table()->model()->index(0, 0).data().toString(), "仍需使用");
      QVERIFY(!box()->isEnabled() && !box()->isChecked());
    }
    if (change == 2) {
      registry->refused = false;
      action("storageRefresh")->click();
      QTRY_VERIFY(box()->isEnabled());
      QVERIFY(!box()->isChecked() && !action("storageReview")->isEnabled());
      box()->click();
      approve();
      QTRY_VERIFY(!section->state().busy);
      QCOMPARE(notified, 2);
      QVERIFY(!QFileInfo::exists(freeFile));
    }
  }

  void cancelledScanAndLateResult() {
    SettingsPage page;
    registry->pause = true;
    QVERIFY(page.registerPage(makeStorageSettingsPage(*context, services)));
    page.show();
    QTRY_VERIFY(registry->entered.available() > 0);
    registry->entered.acquire();
    QVERIFY(section && section->state().busy && !section->canWrite());
    QVERIFY(!box()->isEnabled() && !action("storageRefresh")->isEnabled());
    QCOMPARE(page.pendingPageKeys(), QStringList{"storage"});
    QVERIFY(!page.close());
    action("storageCancel")->click();
    QVERIFY(!action("storageCancel")->isEnabled());
    QVERIFY(section->state().busy);
    registry->resume.release();
    QTRY_VERIFY(!section->state().busy);
    QVERIFY(text().contains("已取消扫描"));
    QVERIFY(!section->state().dirty && !section->canWrite());
    registry->pause = true;
    action("storageRefresh")->click();
    QTRY_VERIFY(registry->entered.available() > 0);
    registry->entered.acquire();
    ++snapshot.revision;
    registry->resume.release();
    QTRY_VERIFY(!section->state().busy);
    QCOMPARE(section->state().error, Error::Operation);
    QVERIFY(text("storageSummary").contains("已失效"));
    QVERIFY(!box()->isEnabled());
    page.refreshCurrentPage();
    QTRY_VERIFY(section->canWrite());
    QVERIFY(!box()->isChecked());
    QVERIFY(QFileInfo::exists(freeFile));
    QCOMPARE(notified, 0);
  }

  void destroyWhileScanning() {
    registry->pause = true;
    {
      SettingsPage page;
      QVERIFY(page.registerPage(makeStorageSettingsPage(*context, services)));
      page.show();
      QTRY_VERIFY(registry->entered.available() > 0);
      registry->entered.acquire();
      QVERIFY(section && section->state().busy);
    }
    QVERIFY(!section);
    registry->resume.release();
    QVERIFY(QThreadPool::globalInstance()->waitForDone(10000));
    QCoreApplication::processEvents();
    QCOMPARE(notified, 0);
    QCOMPARE(registry->reserves.load(), 0);
    QVERIFY(QFileInfo::exists(freeFile));
  }

  void destroyWhileConfirming() {
    QPointer<QMessageBox> dialog;
    {
      SettingsPage page;
      mount(page);
      box()->click();
      dialog = review();
      QVERIFY(dialog);
    }
    QVERIFY(!section && !dialog);
    QCOMPARE(notified, 0);
    QCOMPARE(registry->reserves.load(), 0);
    QCOMPARE(readFile(freeFile), "free fixture");
  }

  void cancelWhileLocked() {
    SettingsPage page;
    QVERIFY(page.registerPage(otherPage()));
    QVERIFY(page.registerPage(makeStorageSettingsPage(*context, services)));
    QVERIFY(page.selectPage("storage"));
    page.show();
    QTRY_VERIFY(section && section->canWrite());
    box()->click();
    registry->pause = true;
    approve();
    QTRY_VERIFY(registry->entered.available() > 0);
    registry->entered.acquire();
    QVERIFY(registry->held);
    QVERIFY(section->state().busy && section->state().dirty && !section->canWrite());
    QVERIFY(!action("storageReview")->isEnabled() && !action("storageDiscard")->isEnabled());
    QVERIFY(page.selectPage("other"));
    QSignalSpy blocked(&page, &SettingsPage::closeBlocked);
    QVERIFY(!page.close());
    QCOMPARE(blocked.count(), 1);
    QCOMPARE(page.currentPageKey(), "storage");
    action("storageCancel")->click();
    QVERIFY(section->state().busy);
    QVERIFY(!action("storageCancel")->isEnabled());
    registry->resume.release();
    QTRY_VERIFY(!section->state().busy);
    QVERIFY(details().contains("取消"));
    QVERIFY(!registry->held);
    QCOMPARE(notified, 1);
    QCOMPARE(readFile(freeFile), "free fixture");
    QVERIFY(section->state().dirty);
    action("storageDiscard")->click();
    QVERIFY(page.close());
  }

  void changedDuringIsolation() {
    auto changed = std::make_shared<std::atomic_bool>(false);
    snapshot.request.readReferences = [r = registry, first = root, file = freeFile,
                                       changed](const QString &dir) -> st::Result<st::References> {
      st::References refs;
      if (dir == first && r->held && !QFileInfo::exists(file)) {
        *changed = true;
        refs.retainedPaths << QDir(first).relativeFilePath(file);
      }
      return refs;
    };
    SettingsPage page;
    mount(page);
    box()->click();
    approve();
    QTRY_VERIFY(!section->state().busy);
    QVERIFY(*changed);
    QCOMPARE(notified, 1);
    QCOMPARE(section->state().error, Error::Operation);
    QVERIFY(details().contains("保留策略"));
    QCOMPARE(readFile(freeFile), "free fixture");
    QVERIFY(QDir(root + "/.modlib").entryList({".zml-storage-*"}, QDir::Hidden | QDir::Dirs).isEmpty());
    QVERIFY(!action("storageReview")->isEnabled());
  }

  void categoriesAndProtectedHistory() {
    const auto version = root + "/versions/unused";
    QVERIFY(put(version + "/zml/version.json", R"({"managed":true,"minecraftVersion":"1.20.1"})"));
    QVERIFY(put(version + "/unused.json", R"({"id":"1.20.1","mainClass":"mock.Client"})"));
    const auto hash = QString::fromLatin1(digest("unused object"));
    const auto object = root + "/zml/snapshots/objects/" + hash.left(2) + "/" + hash;
    QVERIFY(put(object, "unused object"));
    const auto staging = root + "/zml/downloads/" + QString(32, 'a') + "/payload.part";
    QVERIFY(put(staging, "download"));
    const auto history = root + "/zml/cloud-sync/report";
    QVERIFY(put(history, "protected"));
    snapshot.request.readReferences = [first = root,
                                       staging](const QString &dir) -> st::Result<st::References> {
      st::References refs;
      if (first == dir)
        refs.releasedDownloads.insert(staging, digest("download"));
      return refs;
    };
    SettingsPage page;
    mount(page);
    for (const auto *id : {"storageSelectLibrary", "storageSelectVersions", "storageSelectSnapshots",
                           "storageSelectDownloads"}) {
      QVERIFY2(box(id)->isEnabled() && !box(id)->isChecked(), qPrintable(details()));
      QVERIFY(box(id)->text().contains("（1）"));
    }
    QCOMPARE(table()->model()->rowCount(), 5);
    box("storageSelectDownloads")->click();
    box("storageSelectSnapshots")->click();
    box("storageOnlySelected")->click();
    QCOMPARE(table()->model()->rowCount(), 2);
    auto *dialog = review();
    QVERIFY(dialog);
    const auto paths = dialog->detailedText();
    QVERIFY(paths.contains(QDir::toNativeSeparators(staging)));
    QVERIFY(paths.contains(QDir::toNativeSeparators(object)));
    QVERIFY(!paths.contains(QDir::toNativeSeparators(freeFile)));
    QVERIFY(!paths.contains(QDir::toNativeSeparators(version)));
    QVERIFY(!paths.contains(QDir::toNativeSeparators(history)));
    dialog->findChild<QPushButton *>("storageConfirmDelete")->click();
    QTRY_VERIFY(!section->state().busy);
    QCOMPARE(section->state().error, Error::None);
    QVERIFY(!QFileInfo::exists(staging));
    QVERIFY(!QFileInfo::exists(object));
    QCOMPARE(readFile(freeFile), "free fixture");
    QCOMPARE(readFile(history), "protected");
    QVERIFY(QFileInfo::exists(version + "/unused.json"));
    QCOMPARE(notified, 1);
  }

  void explicitInstanceRoutes() {
    QVERIFY(put(game + "/zml/config.json", R"({"minecraftVersion":"1.20.1"})"));
    auto &directory = context->minecraftDirs.first();
    context->initializeInstances(directory);
    directory.modHashIndex.ready().waitForFinished();
    QCOMPARE(directory.instances.size(), 1);
    directory.instances.first().mods.ready().waitForFinished();
    directory.selectedInstance = directory.instances.first().name();
    snapshot.allowLifecycle = snapshot.allowAutomation = true;
    int opened = 0, automated = 0;
    bool accept = false;
    Section::Target received{};
    services.openLifecycle = [&](const Section::Target &value, QWidget *parent) {
      ++opened;
      received = value;
      return accept && parent == section;
    };
    services.openAutomation = [&](const Section::Target &value, QWidget *parent) {
      ++automated;
      received = value;
      return parent == section;
    };
    SettingsPage page;
    mount(page);
    auto *backup = action("storageLifecycle");
    auto *policy = action("storageAutomation");
    QVERIFY(!backup->isEnabled() && !policy->isEnabled());
    snapshot.selectedGame = game;
    snapshot.allowAutomation = false;
    page.refreshCurrentPage();
    QTRY_VERIFY(backup->isEnabled());
    QVERIFY(!policy->isEnabled());
    QVERIFY(text("storageInstance").contains("仅此实例"));
    auto *path = widget<QLineEdit>("storageInstancePath");
    QVERIFY(path->isReadOnly() && !path->isHidden());
    QCOMPARE(path->text(), QDir::toNativeSeparators(game));
    backup->click();
    QTRY_VERIFY(!section->state().busy);
    QCOMPARE(opened, 1);
    QCOMPARE(section->state().error, Error::Operation);
    QCOMPARE(received.game, game);
    QCOMPARE(received.root, root);
    QVERIFY(directoryIdentity(QFileInfo(game).filesystemFilePath()) == received.identity);
    accept = true;
    backup->click();
    QTRY_VERIFY(!section->state().busy);
    QCOMPARE(opened, 2);
    QCOMPARE(section->state().error, Error::None);
    snapshot.allowAutomation = true;
    page.refreshCurrentPage();
    QTRY_VERIFY(policy->isEnabled());
    policy->click();
    QTRY_COMPARE(automated, 1);
    QCOMPARE(received.game, game);
    box()->click();
    QVERIFY(!backup->isEnabled() && !policy->isEnabled());
    action("storageDiscard")->click();
    snapshot.selectedGame.clear();
    backup->click();
    QCOMPARE(opened, 2);
    QVERIFY(!backup->isEnabled() && !policy->isEnabled());
    QCOMPARE(section->state().error, Error::Operation);
    snapshot.selectedGame = game;
    page.refreshCurrentPage();
    QTRY_VERIFY(policy->isEnabled());
    QVERIFY(QDir().rename(game, temp->filePath("former-instance")));
    QVERIFY(put(game + "/zml/config.json", R"({"minecraftVersion":"1.20.1"})"));
    policy->click();
    QTRY_VERIFY(!section->state().busy);
    QCOMPARE(automated, 1);
    QVERIFY(text().contains("目录被替换"));
    directory.instances.clear();
    page.refreshCurrentPage();
    QTRY_VERIFY(!section->state().busy);
    QVERIFY(!policy->isEnabled() && !backup->isEnabled());
    QVERIFY(text("storageInstance").contains("失效"));
    QVERIFY(path->isHidden() && path->text().isEmpty());
    QCOMPARE(registry->reserves.load(), 0);
    QCOMPARE(notified, 0);
  }

  void layoutAndHost() {
    const auto initial = QApplication::palette();
    const auto restore = qScopeGuard([&] { QApplication::setPalette(initial); });
    QApplication::setPalette(QApplication::style()->standardPalette());
    TabManager tabs;
    auto *settings = new SettingsPage;
    auto *home = new QWidget;
    tabs.createTab("首页", home);
    tabs.createTab("设置", settings);
    QVERIFY(settings->registerPage(makeStorageSettingsPage(*context, services)));
    connect(settings, &SettingsPage::closeBlocked, settings, [&tabs, settings] { tabs.selectTab(settings); });
    MainWindow host(tabs);
    host.resize(1200, 800);
    host.show();
    QVERIFY(QTest::qWaitForWindowExposed(&host));
    QCOMPARE(observed, 0);
    auto *nav = host.findChild<QTabBar *>("launcherTabs");
    auto *bar = host.findChild<TopBar *>();
    QVERIFY(bar && nav);
    QCOMPARE(nav->count(), 2);
    QTest::mouseClick(nav, Qt::LeftButton, Qt::NoModifier, nav->tabRect(1).center());
    QTRY_VERIFY(section && section->canWrite());
    auto *stack = settings->findChild<QStackedWidget *>("settingsContent");
    auto *area = qobject_cast<QScrollArea *>(stack->currentWidget());
    auto *outer = qobject_cast<QScrollArea *>(host.layout()->itemAt(1)->widget());
    QVERIFY(area && outer);
    QVERIFY(host.styleSheet().contains("QTableView"));
    QVERIFY(!table()->isColumnHidden(5));
    QTRY_COMPARE(area->horizontalScrollBar()->maximum(), 0);
    QTRY_COMPARE(outer->horizontalScrollBar()->maximum(), 0);
    auto capture = [&host](const QString &name) {
      QCoreApplication::processEvents();
      const auto image = host.grab();
      QVERIFY(!image.isNull());
      if (qEnvironmentVariableIsSet("ZML_STORAGE_PREVIEW"))
        QVERIFY(image.save("storage-" + name + ".png"));
    };
    box()->click();
    const auto *reviewButton = action("storageReview");
    const auto *viewport = area->viewport();
    QTRY_VERIFY(viewport->rect().contains(reviewButton->mapTo(viewport, reviewButton->rect().bottomRight())));
    capture("wide");
    host.resize(720, 480);
    QTRY_COMPARE(outer->horizontalScrollBar()->maximum(), 0);
    QTRY_COMPARE(area->horizontalScrollBar()->maximum(), 0);
    QTRY_VERIFY(table()->isColumnHidden(5));
    QVERIFY(area->verticalScrollBar()->maximum() > 0);
    capture("narrow");
    area->ensureWidgetVisible(table());
    QCoreApplication::processEvents();
    QVERIFY(viewport->rect().intersects(QRect(table()->mapTo(viewport, QPoint{}), table()->size())));
    QCOMPARE(table()->horizontalScrollBar()->maximum(), 0);
    capture("narrow-table");
    area->ensureWidgetVisible(action("storageAutomation"));
    QTRY_VERIFY(area->verticalScrollBar()->value() > 0);
    const auto light = host.styleSheet();
    QPalette dark = initial;
    for (auto role : {QPalette::Text, QPalette::WindowText, QPalette::ButtonText})
      dark.setColor(role, QColor("#f1f3f7"));
    dark.setColor(QPalette::Base, QColor("#191b1e"));
    dark.setColor(QPalette::AlternateBase, QColor("#242a2e"));
    dark.setColor(QPalette::Window, QColor("#25272b"));
    dark.setColor(QPalette::Button, QColor("#25272b"));
    QApplication::setPalette(dark);
    QTRY_VERIFY(host.styleSheet() != light);
    QTRY_COMPARE(table()->palette().base().color(), dark.base().color());
    QVERIFY(section->state().dirty && box()->isChecked());
    capture("dark");
    QTest::mouseClick(nav, Qt::LeftButton, Qt::NoModifier, nav->tabRect(0).center());
    QVERIFY(home->isVisible() && !section->isVisible());
    QToolButton *close = nullptr;
    QToolButton *minimize = nullptr;
    for (auto *button : bar->findChildren<QToolButton *>()) {
      if (button->accessibleName() == "关闭")
        close = button;
      if (button->accessibleName() == "最小化")
        minimize = button;
    }
    QVERIFY(close && minimize);
    if (QApplication::platformName() == "offscreen") {
      const auto previous = host.pos();
      const auto origin = bar->rect().center();
      QTest::mousePress(bar, Qt::LeftButton, Qt::NoModifier, origin);
      QTest::mouseMove(bar, origin + QPoint(20, 10));
      QTest::mouseRelease(bar, Qt::LeftButton, Qt::NoModifier, origin);
      QVERIFY(host.pos() != previous);
    }
    QSignalSpy blocked(settings, &SettingsPage::closeBlocked);
    QTest::mouseClick(close, Qt::LeftButton);
    QCOMPARE(blocked.count(), 1);
    QCOMPARE(blocked.first().first().toString(), "storage");
    QTRY_VERIFY(section->isVisible());
    QTest::mouseClick(minimize, Qt::LeftButton);
    QTRY_VERIFY(host.isMinimized());
    host.showNormal();
    QTRY_VERIFY(!host.isMinimized());
    QVERIFY(box()->isChecked());
    action("storageDiscard")->click();
    QTest::mouseClick(close, Qt::LeftButton);
    QVERIFY(!host.isVisible());
  }

  void invalidationProtectsDraft() {
    SettingsPage page;
    mount(page);
    box()->click();
    context->minecraftDirs.removeLast();
    QVERIFY(!review());
    QCOMPARE(section->state().error, Error::Operation);
    QVERIFY(section->state().dirty && box()->isChecked());
    QVERIFY(!section->canWrite() && !action("storageReview")->isEnabled());
    QVERIFY(action("storageDiscard")->isEnabled());
    QCOMPARE(registry->reserves.load(), 0);
    action("storageDiscard")->click();
    action("storageRefresh")->click();
    QTRY_VERIFY(section->canWrite());
    box()->click();
    snapshot.allowReclaim = false;
    section->invalidate();
    QVERIFY(!section->canWrite() && section->state().dirty);
    QVERIFY(!action("storageReview")->isEnabled());
    action("storageDiscard")->click();
    QVERIFY(page.pendingPageKeys().isEmpty());
    QCOMPARE(readFile(freeFile), "free fixture");
    QCOMPARE(notified, 0);
  }

  void invalidationWhileLocked() {
    SettingsPage page;
    mount(page);
    box()->click();
    registry->pause = true;
    approve();
    QTRY_VERIFY(registry->entered.available() > 0);
    QVERIFY(registry->held);
    snapshot.allowReclaim = false;
    section->invalidate();
    QVERIFY(!action("storageCancel")->isEnabled());
    QVERIFY(section->state().busy);
    registry->resume.release();
    QTRY_VERIFY(!section->state().busy);
    QVERIFY(!section->canWrite() && !registry->held);
    QCOMPARE(readFile(freeFile), "free fixture");
    QCOMPARE(notified, 1);
    QCOMPARE(section->state().error, Error::Operation);
    action("storageDiscard")->click();
    action("storageRefresh")->click();
    QTRY_VERIFY(!section->state().busy);
    QVERIFY(text().contains("不能删除文件"));
    QVERIFY(!box()->isEnabled());
  }

  void missingInstanceAndUnwiredActions() {
    const auto config = game + "/zml/config.json";
    QVERIFY(put(config, R"({"minecraftVersion":"1.20.1"})"));
    auto &mc = context->minecraftDirs.first();
    context->initializeInstances(mc);
    mc.modHashIndex.ready().waitForFinished();
    QCOMPARE(mc.instances.size(), 1);
    mc.instances.first().mods.ready().waitForFinished();
    snapshot.selectedGame = game;
    snapshot.allowAutomation = snapshot.allowLifecycle = true;
    int calls = 0;
    services.openLifecycle = [&](const Section::Target &, QWidget *) {
      ++calls;
      return true;
    };
    SettingsPage page;
    mount(page);
    QVERIFY(action("storageLifecycle")->isEnabled());
    QVERIFY(!action("storageAutomation")->isEnabled());
    QVERIFY(text("storageInstance").contains("暂时无法管理自动任务"));
    QVERIFY(QDir().rename(config, temp->filePath("former-config.json")));
    action("storageLifecycle")->click();
    QTRY_VERIFY(!section->state().busy);
    QCOMPARE(calls, 0);
    QCOMPARE(section->state().error, Error::Operation);
    QVERIFY(!action("storageLifecycle")->isEnabled());
  }
};

int main(int argc, char **argv) {
  QTemporaryDir home;
  if (!home.isValid())
    return 1;
  for (const auto *key : {"HOME", "XDG_CONFIG_HOME", "XDG_CACHE_HOME", "XDG_DATA_HOME", "XDG_STATE_HOME",
                          "XDG_RUNTIME_DIR", "TMPDIR", "TMP", "TEMP"})
    qputenv(key, home.path().toUtf8());
  qunsetenv("DBUS_SESSION_BUS_ADDRESS");
  QStandardPaths::setTestModeEnabled(true);
  QApplication app(argc, argv);
  app.setQuitOnLastWindowClosed(false);
  StorageSettingsTest test;
  return QTest::qExec(&test, argc, argv);
}

#include "StorageSettingsTest.moc"
