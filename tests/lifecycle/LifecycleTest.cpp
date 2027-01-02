#include "../FixtureAccount.hpp"
#include "AppContext/AppContext.hpp"
#include "GameInstance/InstanceLifecycle.hpp"
#include "Gui/InstanceLifecycleDialog.hpp"
#include <QComboBox>
#include <QCryptographicHash>
#include <QFile>
#include <QFileDialog>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QLockFile>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScopeGuard>
#include <QTabWidget>
#include <QTableView>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <QtTest>
#include <archive.h>
#include <archive_entry.h>
#ifdef Q_OS_LINUX
#include <fcntl.h>
#endif

AppContext::AppContext() {}

using namespace zml::lifecycle;

namespace {
bool put(const QString &path, const QByteArray &bytes) {
  QFile file(path);
  return QDir().mkpath(QFileInfo(path).absolutePath()) && file.open(QIODevice::WriteOnly) &&
         file.write(bytes) == bytes.size() && file.flush();
}

QByteArray read(const QString &path) {
  QFile file(path);
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

bool linked(const QString &a, const QString &b) {
  return isSameFile(QFileInfo(a).filesystemFilePath(), QFileInfo(b).filesystemFilePath()) == true;
}

bool makeLink(const QString &a, const QString &b) {
  return QDir().mkpath(QFileInfo(b).absolutePath()) &&
         createHardLink(QFileInfo(a).filesystemFilePath(), QFileInfo(b).filesystemFilePath()).has_value();
}

bool zip(const QString &path, const QList<QPair<QByteArray, QByteArray>> &files) {
  QByteArray bytes(1024 * 1024, Qt::Uninitialized);
  size_t size = 0;
  auto *writer = archive_write_new();
  bool ok = archive_write_set_format_zip(writer) == ARCHIVE_OK &&
            archive_write_open_memory(writer, bytes.data(), bytes.size(), &size) == ARCHIVE_OK;
  for (const auto &file : files) {
    auto *entry = archive_entry_new();
    archive_entry_set_pathname(entry, file.first.constData());
    if (file.second == "SYMLINK") {
      archive_entry_set_filetype(entry, AE_IFLNK);
      archive_entry_set_symlink(entry, "../outside");
      archive_entry_set_size(entry, 0);
    } else {
      archive_entry_set_filetype(entry, AE_IFREG);
      archive_entry_set_size(entry, file.second.size());
    }
    ok &= archive_write_header(writer, entry) == ARCHIVE_OK;
    if (file.second != "SYMLINK")
      ok &= archive_write_data(writer, file.second.constData(), file.second.size()) == file.second.size();
    archive_entry_free(entry);
  }
  ok &= archive_write_close(writer) == ARCHIVE_OK;
  archive_write_free(writer);
  return ok && put(path, bytes.first(size));
}
} // namespace

#define CHECK_OK(expression)                                                                                 \
  do {                                                                                                       \
    const auto &outcome = (expression);                                                                      \
    if (!outcome)                                                                                            \
      QFAIL(qPrintable(outcome.error()));                                                                    \
  } while (false)

class LifecycleTest final : public QObject {
  Q_OBJECT
  std::unique_ptr<QTemporaryDir> temp;
  QDir root;
  QDir game;
  QString library;

  QString path(const QString &relative) const { return game.filePath(relative); }
  QString blob(const QByteArray &bytes) const {
    const auto hash =
        QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
    return root.filePath("zml/snapshots/objects/" + hash.left(2) + "/" + hash);
  }
  QJsonObject manifestOf(const QString &snapshot) const {
    return QJsonDocument::fromJson(read(QDir(snapshot).filePath("zml-instance.json"))).object();
  }

private slots:
  void init() {
    temp = std::make_unique<QTemporaryDir>();
    QVERIFY(temp->isValid());
    root = QDir(temp->filePath("游戏根"));
    game = QDir(root.filePath("instances/原档"));
    QVERIFY(put(
        path("zml/config.json"),
        R"({"minecraftVersion":"1.21.1","fabricVersion":"0.16.0","selectedJvm":"synthetic-java","selectedOnlineAccount":"fixture-uuid","unknown":"keep"})"));
    QVERIFY(put(path("zml/mods.json"), "[]"));
    QVERIFY(put(path("zml/modpack.json"), R"({"release":"abc"})"));
    QVERIFY(put(path("zml/sync.json"), "ignored"));
    QVERIFY(put(path("zml/jvmArgs.json"), "[]"));
    QVERIFY(put(path("mods/local.jar"), "local"));
    QVERIFY(put(path("config/settings.toml"), "language=zh"));
    QVERIFY(put(path("saves/家/level.dat"), "world"));
    QVERIFY(put(path("saves/家/region/r.0.0.mca"), "region"));
    QVERIFY(put(path("saves/家/session.lock"), "ignored"));
    QVERIFY(put(path("screenshots/图.png"), "picture"));
    QVERIFY(put(path("options.txt"), "volume"));
    QVERIFY(put(path("logs/latest.log"), "ignored"));
    QVERIFY(put(path("launcher_accounts.json"), "ignored"));
    QVERIFY(put(path("config/credentials.json"), "ignored"));
    QVERIFY(put(root.filePath("assets/shared"), "asset"));
    QVERIFY(put(root.filePath("libraries/example.jar"), "lib"));
    library = root.filePath(".modlib/modrinth--" + QString(64, 'a') + "--demo.jar");
    QVERIFY(put(library, "content"));
    QVERIFY(makeLink(library, path("zml/disabled-mods/demo.jar")));
  }

  void cleanup() { temp.reset(); }

  void dialogWorkflow() {
    InstanceLifecycleDialog dialog(root, game);
    dialog.show();
    QTRY_VERIFY(dialog.isVisible());
    auto *tabs = dialog.findChild<QTabWidget *>("lifecycleTabs");
    auto *history = dialog.findChild<QTreeWidget *>("lifecycleHistory");
    auto *make = dialog.findChild<QPushButton *>("lifecycleSnapshot");
    auto *restoreButton = dialog.findChild<QPushButton *>("lifecycleRollback");
    QVERIFY(tabs && history && make && restoreButton);
    const auto screenshot = qEnvironmentVariable("ZML_LIFECYCLE_PREVIEW_DIR");
    if (!screenshot.isEmpty())
      QVERIFY(dialog.grab().save(QDir(screenshot).filePath("lifecycle.png")));
    QTimer modals;
    QString name = "回滚点";
    connect(&modals, &QTimer::timeout, this, [&] {
      auto *modal = QApplication::activeModalWidget();
      if (auto *input = qobject_cast<QInputDialog *>(modal)) {
        input->setTextValue(name);
        input->accept();
      } else if (modal && modal->objectName() == "lifecyclePreview") {
        if (!screenshot.isEmpty())
          modal->grab().save(QDir(screenshot).filePath("confirm.png"));
        modal->findChild<QPushButton *>("lifecycleApply")->click();
      } else if (auto *box = qobject_cast<QMessageBox *>(modal)) {
        box->button(QMessageBox::Yes)->click();
      }
    });
    modals.start(10);
    QTest::mouseClick(make, Qt::LeftButton);
    QTRY_COMPARE(history->topLevelItemCount(), 1);
    QCOMPARE(tabs->currentIndex(), 1);
    QCOMPARE(history->topLevelItem(0)->text(2), name);
    QVERIFY(put(path("config/settings.toml"), "change"));
    history->setCurrentItem(history->topLevelItem(0));
    QVERIFY(restoreButton->isEnabled());
    QSignalSpy accepted(&dialog, &QDialog::accepted);
    QTest::mouseClick(restoreButton, Qt::LeftButton);
    QTRY_COMPARE(accepted.size(), 1);
    QCOMPARE(read(path("config/settings.toml")), "language=zh");
    QCOMPARE(dialog.publishedInstance(), "原档");

    InstanceLifecycleDialog saves(root, game);
    saves.show();
    auto *saveTabs = saves.findChild<QTabWidget *>("lifecycleTabs");
    auto *list = saves.findChild<QTreeWidget *>("lifecycleWorlds");
    auto *copy = saves.findChild<QPushButton *>("worldCopy");
    auto *rename = saves.findChild<QPushButton *>("worldRename");
    auto *archive = saves.findChild<QPushButton *>("worldArchive");
    QVERIFY(saveTabs && list && copy && rename && archive);
    saveTabs->setCurrentIndex(2);
    QTRY_COMPARE(list->topLevelItemCount(), 1);
    list->setCurrentItem(list->topLevelItem(0));
    if (!screenshot.isEmpty())
      QVERIFY(saves.grab().save(QDir(screenshot).filePath("worlds.png")));
    name = "新世界";
    QTest::mouseClick(copy, Qt::LeftButton);
    QTRY_COMPARE(list->topLevelItemCount(), 2);
    list->setCurrentItem(list->findItems(name, Qt::MatchExactly).value(0));
    name = "旧世界";
    QTest::mouseClick(rename, Qt::LeftButton);
    QTRY_COMPARE(list->findItems(name, Qt::MatchExactly).size(), 1);
    list->setCurrentItem(list->findItems(name, Qt::MatchExactly).value(0));
    QTest::mouseClick(archive, Qt::LeftButton);
    QTRY_COMPARE(list->topLevelItemCount(), 1);
    QCOMPARE(list->topLevelItem(0)->text(0), "家");
    saveTabs->setCurrentIndex(1);
    auto *log = saves.findChild<QTreeWidget *>("lifecycleHistory");
    QTRY_COMPARE(log->topLevelItemCount(), 3);
  }

  void dialogVersionAndDiskDiff() {
    InstanceLifecycleDialog dialog(root, game);
    dialog.show();
    auto button = [&](const char *id) { return dialog.findChild<QPushButton *>(id); };
    const auto screenshots = qEnvironmentVariable("ZML_LIFECYCLE_PREVIEW_DIR");
    auto *tabs = dialog.findChild<QTabWidget *>("lifecycleTabs");
    auto *versions = dialog.findChild<QTreeWidget *>("lifecycleVersions");
    auto *history = dialog.findChild<QTreeWidget *>("lifecycleHistory");
    auto *target = dialog.findChild<QComboBox *>("lifecycleCompareTarget");
    auto *status = dialog.findChild<QLabel *>("lifecycleStatus");
    QVERIFY(tabs && versions && history && target && status);
    QTimer timer;
    QString label = "初始配置";
    int previews = 0;
    connect(&timer, &QTimer::timeout, this, [&] {
      auto *modal = QApplication::activeModalWidget();
      if (auto *input = qobject_cast<QInputDialog *>(modal)) {
        input->setTextValue(label);
        input->accept();
      } else if (modal && modal->objectName() == "lifecyclePreview") {
        if (!screenshots.isEmpty())
          modal->grab().save(QDir(screenshots).filePath("version-confirm.png"));
        if (++previews == 1)
          qobject_cast<QDialog *>(modal)->reject();
        else
          modal->findChild<QPushButton *>("lifecycleApply")->click();
      }
    });
    timer.start(10);
    QTest::mouseClick(button("lifecycleCaptureVersion"), Qt::LeftButton);
    QTRY_COMPARE(versions->topLevelItemCount(), 1);
    QCOMPARE(tabs->currentIndex(), 3);
    QVERIFY(versions->topLevelItem(0)->text(0).contains("完整记录"));
    QVERIFY(versions->topLevelItem(0)->toolTip(0).contains("不依赖"));
    QCOMPARE(target->itemText(0), "当前配置");
    QVERIFY(put(path("config/settings.toml"), "new-value"));
    QVERIFY(put(path("zml/jvmArgs.json"), R"([{"arguments":["-Xmx2G"]}])"));
    QVERIFY(put(path("mods/extra.jar"), "test"));
    label = "添加新模组";
    QTest::mouseClick(button("lifecycleNewVersion"), Qt::LeftButton);
    QTRY_COMPARE(versions->topLevelItemCount(), 2);
    versions->setCurrentItem(versions->topLevelItem(1));
    target->setCurrentIndex(1);
    QVERIFY(target->currentText().contains("V2"));
    QVERIFY(button("lifecycleCompareVersion")->isEnabled());
    if (!screenshots.isEmpty())
      QVERIFY(dialog.grab().save(QDir(screenshots).filePath("versions.png")));
    QTest::mouseClick(button("lifecycleCompareVersion"), Qt::LeftButton);
    QTRY_VERIFY(dialog.findChild<QDialog *>("lifecycleDifference"));
    QPointer<QDialog> diff = dialog.findChild<QDialog *>("lifecycleDifference");
    auto *table = diff->findChild<QTableView *>("lifecycleDifferenceTable");
    auto *details = diff->findChild<QPlainTextEdit *>("lifecycleDifferenceDetail");
    QVERIFY(table && details);
    QCOMPARE(table->model()->rowCount(), 3);
    table->setCurrentIndex(table->model()->index(1, 0));
    QVERIFY(details->toPlainText().contains("SHA-256"));
    QVERIFY(details->toPlainText().contains("− 1    language=zh"));
    QVERIFY(details->toPlainText().contains("+ 1    new-value"));
    if (!screenshots.isEmpty())
      QVERIFY(diff->grab().save(QDir(screenshots).filePath("difference.png")));
    diff->findChild<QLineEdit *>()->setText("extra.jar");
    QCOMPARE(table->model()->rowCount(), 1);
    QTest::mouseClick(diff->findChild<QPushButton *>("lifecycleDifferencePreview"), Qt::LeftButton);
    QTRY_VERIFY(status->text().contains("已取消"));
    QTRY_VERIFY(!diff);
    QCOMPARE(read(path("config/settings.toml")), "new-value");
    QCOMPARE(configurationVersions(game)->size(), 2);

    label = "全量恢复点";
    tabs->setCurrentIndex(1);
    QTRY_VERIFY(button("lifecycleNewFull")->isEnabled());
    QTest::mouseClick(button("lifecycleNewFull"), Qt::LeftButton);
    QTRY_COMPARE(history->topLevelItemCount(), 1);
    history->setCurrentItem(history->topLevelItem(0));
    if (!screenshots.isEmpty())
      QVERIFY(dialog.grab().save(QDir(screenshots).filePath("full.png")));
    QVERIFY(put(path("saves/家/level.dat"), "external"));
    QTest::mouseClick(button("lifecycleCompareDisk"), Qt::LeftButton);
    QTRY_VERIFY(dialog.findChild<QDialog *>("lifecycleDifference"));
    diff = dialog.findChild<QDialog *>("lifecycleDifference");
    table = diff->findChild<QTableView *>("lifecycleDifferenceTable");
    QCOMPARE(table->model()->rowCount(), 1);
    QCOMPARE(table->model()->index(0, 2).data().toString(), "saves/家/level.dat");
    diff->reject();
    QTRY_VERIFY(!diff);

    tabs->setCurrentIndex(3);
    QTRY_COMPARE(versions->topLevelItemCount(), 2);
    versions->setCurrentItem(versions->topLevelItem(1));
    QSignalSpy accepted(&dialog, &QDialog::accepted);
    QTest::mouseClick(button("lifecycleRollbackVersion"), Qt::LeftButton);
    QTRY_COMPARE(accepted.size(), 1);
    QCOMPARE(previews, 2);
    QCOMPARE(read(path("config/settings.toml")), "language=zh");
    QCOMPARE(read(path("saves/家/level.dat")), "external");
    QVERIFY(!game.exists("mods/extra.jar"));
    QCOMPARE(configurationVersions(game)->size(), 3);
    QCOMPARE(snapshots(game)->size(), 1);
  }

  void dialogZipImport() {
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    const auto file = temp->filePath("ui.zip");
    QTimer modals;
    QElapsedTimer elapsed;
    elapsed.start();
    connect(&modals, &QTimer::timeout, this, [&] {
      auto *modal = QApplication::activeModalWidget();
      if (elapsed.elapsed() > 5000 && modal) {
        qWarning() << "未能完成导入对话框" << modal->metaObject()->className() << modal->objectName();
        modal->close();
      } else if (auto *picker = qobject_cast<QFileDialog *>(modal)) {
        // 文件名输入框已获得焦点时 selectFile() 可能保留原来的编辑文本。
        picker->setDirectory(QFileInfo(file).absolutePath());
        auto *edit = picker->findChild<QLineEdit *>("fileNameEdit");
        if (edit)
          edit->setText(QFileInfo(file).fileName());
        else
          picker->selectFile(file);
        static_cast<QDialog *>(picker)->accept();
      } else if (auto *input = qobject_cast<QInputDialog *>(modal)) {
        input->setTextValue("FromArchive");
        input->accept();
      } else if (modal && modal->objectName() == "lifecyclePreview") {
        modal->findChild<QPushButton *>("lifecycleApply")->click();
      }
    });
    modals.start(10);
    InstanceLifecycleDialog source(root, game);
    source.show();
    auto *save = source.findChild<QPushButton *>("lifecycleBackup");
    auto *status = source.findChild<QLabel *>("lifecycleStatus");
    QVERIFY(save && status && save->isEnabled());
    QTest::mouseClick(save, Qt::LeftButton);
    QTRY_VERIFY(status->text().contains(file));
    QVERIFY(QFileInfo(file).isFile());
    source.close();

    InstanceLifecycleDialog dialog(root, std::nullopt);
    dialog.show();
    QVERIFY(!dialog.findChild<QPushButton *>("lifecycleCopy")->isEnabled());
    QSignalSpy accepted(&dialog, &QDialog::accepted);
    QVERIFY(isInstanceImport(file).value_or(false));
    dialog.importInstance(file);
    QTRY_COMPARE(accepted.size(), 1);
    QCOMPARE(dialog.publishedInstance(), "FromArchive");
    QCOMPARE(read(root.filePath("instances/FromArchive/saves/家/level.dat")), "world");
  }

  void independentCopy() {
    const auto preview = previewCopy(game, "测试");
    CHECK_OK(preview);
    QVERIFY(preview->createsTarget());
    QCOMPARE(preview->versions().value("minecraftVersion").toString(), "1.21.1");
    QVERIFY(!preview->versions().contains("selectedOnlineAccount"));
    const QDir dest(root.filePath("instances/测试"));
    QVERIFY(!dest.exists());
    CHECK_OK(restore(*preview));
    QVERIFY(linked(library, dest.filePath("zml/disabled-mods/demo.jar")));
    for (const auto *relative :
         {"saves/家/level.dat", "saves/家/region/r.0.0.mca", "mods/local.jar", "config/settings.toml",
          "options.txt", "zml/mods.json", "zml/modpack.json"}) {
      QCOMPARE(read(dest.filePath(relative)), read(path(relative)));
      QVERIFY(!linked(path(relative), dest.filePath(relative)));
    }
    for (const auto *relative :
         {"assets", "libraries", "logs", "launcher_accounts.json", "config/credentials.json", "zml/sync.json",
          "zml/jvmArgs.json", "saves/家/session.lock"})
      QVERIFY(!dest.exists(relative));
    QVERIFY(!read(dest.filePath("zml/config.json")).contains("fixture-uuid"));
    QVERIFY(put(dest.filePath("saves/家/level.dat"), "another-world"));
    QCOMPARE(read(path("saves/家/level.dat")), "world");
    QVERIFY(!restore(*preview));
    QVERIFY(!previewCopy(game, "测试"));
  }

  void conflictsAndLocks() {
    QVERIFY(root.mkpath("versions/Existing"));
    QVERIFY(put(root.filePath("zml/instanceNodes.json"), R"([{"parent":"group","child":"existing-item"}])"));
    for (const auto &name : {"", "..", "../test", ".hidden", "A/B", "CON", "foo.", "existing", "Group"})
      QVERIFY(!previewCopy(game, name));
    QVERIFY(previewCopy(game, "[Managed]1.21"));
    const auto plan = previewCopy(game, "copy");
    CHECK_OK(plan);
    QVERIFY(put(path("options.txt"), "new"));
    QVERIFY(!restore(*plan));
    QVERIFY(!root.exists("instances/copy"));
    const auto lock = InstanceModLock::acquire(game);
    CHECK_OK(lock);
    QVERIFY(!createSnapshot(game, "blocked"));
    CHECK_OK(createSnapshot(game, "更新前", *lock));
    QVERIFY(!previewCopy(game, "copy"));
    const auto hold = previewCopy(game, "copy", *lock);
    CHECK_OK(hold);
    CHECK_OK(restore(*hold, *lock));
    QVERIFY(!createSnapshot(QDir(root.filePath("instances/copy")), "wrong", *lock));
  }

  void publicationConflict() {
    const auto full = createSnapshot(game, "本机");
    CHECK_OK(full);
    QVERIFY(put(path("config/settings.toml"), "modified"));
    const auto plan = previewRestore(game, *full);
    CHECK_OK(plan);
    QLockFile held(root.filePath("zml/.lifecycle-" + QFileInfo(*full).dir().dirName() + ".lock"));
    QVERIFY(held.tryLock(0));
    QVERIFY(!restore(*plan));
    QVERIFY(!renameWorld(game, "家", "其他"));
    QVERIFY(!archiveWorld(game, "家"));
    QVERIFY(!createWorldSnapshot(game, "家", "占用"));
    QVERIFY(!createConfigurationVersion(game, "占用"));
    QCOMPARE(snapshots(game)->size(), 1);
    QCOMPARE(read(path("config/settings.toml")), "modified");
    QCOMPARE(read(path("saves/家/level.dat")), "world");
    held.unlock();
    CHECK_OK(restore(*plan));
    QCOMPARE(read(path("config/settings.toml")), "language=zh");
    const auto copy = previewCopy(game, "Copy");
    CHECK_OK(copy);
    QLockFile nameLock(root.filePath("zml/.instance-create.lock"));
    QVERIFY(nameLock.tryLock(0));
    QVERIFY(!restore(*copy));
    QVERIFY(!root.exists("instances/Copy"));
    nameLock.unlock();
    CHECK_OK(restore(*copy));
  }

  void runningWorld() {
#if defined(Q_OS_LINUX) && defined(F_OFD_SETLK)
    const auto config = createConfigurationVersion(game, "关闭时");
    CHECK_OK(config);
    QFile marker(path("saves/家/session.lock"));
    QVERIFY(marker.open(QIODevice::ReadWrite));
    struct flock lock{};
    lock.l_type = F_WRLCK;
    lock.l_whence = SEEK_SET;
    QCOMPARE(::fcntl(marker.handle(), F_OFD_SETLK, &lock), 0);
    QVERIFY(!createSnapshot(game, "blocked"));
    QVERIFY(!createConfigurationVersion(game, "blocked"));
    QVERIFY(!compareSnapshots(game, *config));
    QVERIFY(!previewRestore(game, *config));
    QVERIFY(!renameWorld(game, "家", "busy"));
    const auto id = regularFileIdentity(QFileInfo(path("saves/家/level.dat")).filesystemFilePath());
    QVERIFY(id && !backupDisabledWorld(game, "家", true, *id));
    QVERIFY(!archiveWorld(game, "家"));
    QVERIFY(!exportWorld(game, "家", temp->filePath("world.zip")));
    marker.close();
    CHECK_OK(createSnapshot(game, "released"));
#else
    QSKIP("Linux open file description lock fixture");
#endif
  }

  void sharedResources() {
    const auto zipEntry = root.filePath(".modlib/local--" + QString(64, 'd') + "--example.zip");
    QVERIFY(put(zipEntry, "immutable"));
    for (const auto *name : {"zml/disabled-resources/resourcepacks/example.zip", "shaderpacks/example.zip",
                             "zml/map-archives/家/example.zip"})
      QVERIFY(makeLink(zipEntry, path(name)));
    QVERIFY(put(path("zml/disabled-resources/saves/未启用/level.dat"), "save"));
    QVERIFY(put(path("saves/家/region/other.zip"), "immutable"));
    QVERIFY(!renameWorld(game, "家", "未启用"));
    const auto plan = previewCopy(game, "Shared");
    CHECK_OK(plan);
    CHECK_OK(restore(*plan));
    const QDir dest(root.filePath("instances/Shared"));
    for (const auto *name : {"zml/disabled-resources/resourcepacks/example.zip", "shaderpacks/example.zip",
                             "zml/map-archives/家/example.zip"})
      QVERIFY(linked(zipEntry, dest.filePath(name)));
    QVERIFY(!linked(zipEntry, dest.filePath("saves/家/region/other.zip")));
    QVERIFY(!linked(path("zml/disabled-resources/saves/未启用/level.dat"),
                    dest.filePath("zml/disabled-resources/saves/未启用/level.dat")));
    CHECK_OK(renameWorld(game, "家", "新家"));
    QVERIFY(linked(zipEntry, path("zml/map-archives/新家/example.zip")));
    QVERIFY(!game.exists("zml/map-archives/家"));
    const auto file = temp->filePath("res.zip");
    CHECK_OK(writeArchive(game, file, ArchiveKind::Export));
    const auto load = previewImport(root, file, "import");
    CHECK_OK(load);
    QVERIFY(load->added().contains("zml/disabled-resources/resourcepacks/example.zip"));
    QVERIFY(!load->added().contains("zml/disabled-resources/saves/未启用/level.dat"));
    QVERIFY(!load->added().contains("zml/map-archives/新家/example.zip"));
    QVERIFY(put(path("zml/map-archives/新家/notes.txt"), "keep"));
    QVERIFY(!archiveWorld(game, "新家"));
    QVERIFY(game.exists("saves/新家/level.dat"));
    QVERIFY(QFile::remove(path("zml/map-archives/新家/notes.txt")));
    const auto saved = archiveWorld(game, "新家");
    CHECK_OK(saved);
    QVERIFY(!game.exists("zml/map-archives/新家"));
    QVERIFY(linked(zipEntry, QDir(*saved).filePath("map-archive/example.zip")));
    const auto back = previewWorldRestore(game, "新家", *saved);
    CHECK_OK(back);
    CHECK_OK(restore(*back));
    QCOMPARE(read(path("saves/新家/level.dat")), "world");
    QVERIFY(!game.exists("saves/新家/map-archive"));
  }

  void rollbackAndReuse() {
    const auto saved = createSnapshot(game, "安装前");
    CHECK_OK(saved);
    QCOMPARE(read(blob("content")), "content");
    QVERIFY(!linked(library, blob("content")));
    QVERIFY(!linked(path("saves/家/level.dat"), blob("world")));
    QVERIFY(put(path("saves/家/level.dat"), "new-world"));
    QVERIFY(put(path("config/new.txt"), "new-file"));
    QVERIFY(QFile::remove(path("options.txt")));
    QVERIFY(put(
        path("zml/config.json"),
        R"({"minecraftVersion":"1.20.1","forgeVersion":"47","selectedJvm":"new-java","unknown":"kept"})"));
    const auto preview = previewRestore(game, *saved);
    CHECK_OK(preview);
    QVERIFY(preview->added().contains("options.txt"));
    QVERIFY(preview->removed().contains("config/new.txt"));
    QVERIFY(preview->changed().contains("saves/家/level.dat"));
    QVERIFY(preview->changed().contains("zml/config.json"));
    QCOMPARE(read(path("saves/家/level.dat")), "new-world");
    const auto previous = restore(*preview);
    CHECK_OK(previous);
    QVERIFY(!previous->isEmpty());
    QCOMPARE(read(path("saves/家/level.dat")), "world");
    QVERIFY(!game.exists("config/new.txt"));
    QCOMPARE(read(path("options.txt")), "volume");
    const auto config = QJsonDocument::fromJson(read(path("zml/config.json"))).object();
    QCOMPARE(config["minecraftVersion"].toString(), "1.21.1");
    QCOMPARE(config["selectedJvm"].toString(), "synthetic-java");
    QCOMPARE(config["unknown"].toString(), "kept");
    QVERIFY(!config.contains("forgeVersion"));
    QCOMPARE(read(path("config/credentials.json")), "ignored");
    const auto undo = previewRestore(game, *previous);
    CHECK_OK(undo);
    CHECK_OK(restore(*undo));
    QCOMPARE(read(path("saves/家/level.dat")), "new-world");
    QCOMPARE(read(path("config/new.txt")), "new-file");
    QVERIFY(!game.exists("options.txt"));
    const auto history = snapshots(game);
    CHECK_OK(history);
    QCOMPARE(history->size(), 3);
    const auto stale = previewRestore(game, *saved);
    CHECK_OK(stale);
    QVERIFY(put(path("saves/家/level.dat"), "race"));
    QVERIFY(!restore(*stale));
    QCOMPARE(read(path("saves/家/level.dat")), "race");
    QVERIFY(put(blob("volume"), "damage"));
    QVERIFY(!previewRestore(game, *saved));
  }

  void restoredModIndex() {
    InstanceModIndex index;
    index.initialize(game);
    QCOMPARE(index.records().size(), 1);
    auto record = index.records().first();
    record.sourceId = "modrinth";
    record.projectId = "old";
    record.releaseId = "original";
    CHECK_OK(index.upsert(record));
    const auto saved = createSnapshot(game, "安装其他版本前");
    CHECK_OK(saved);
    QVERIFY(put(path("mods/local.jar"), "other release"));
    index.rebuild();
    auto newer = index.records().first();
    newer.sourceId = "modrinth";
    newer.projectId = "new";
    newer.releaseId = "changed";
    CHECK_OK(index.upsert(newer));
    const auto plan = previewRestore(game, *saved);
    CHECK_OK(plan);
    const auto previous = restore(*plan);
    CHECK_OK(previous);
    QCOMPARE(index.records().first().releaseId, "original");
    InstanceModIndex reopened;
    reopened.initialize(game);
    QCOMPARE(reopened.findByProject("modrinth", "old").size(), 1);
    const auto undo = previewRestore(game, *previous);
    CHECK_OK(undo);
    CHECK_OK(restore(*undo));
    QCOMPARE(index.records().first().releaseId, "changed");
    QCOMPARE(reopened.findByProject("modrinth", "new").size(), 1);
  }

  void configurationHistory() {
    const auto jar = path("mods/local.jar");
    const auto disabled = path("zml/disabled-mods/local.jar");
    QVERIFY(zip(jar, {{"fabric.mod.json", R"({"id":"example","version":"1.0","name":"Example"})"}}));
    const auto original = read(jar);
    QVERIFY(put(path("zml/jvmArgs.json"), R"([{"arguments":["-Xmx1G","-Dlang=zh"]}])"));
    InstanceModIndex index;
    index.initialize(game);
    auto installed = index.records().first();
    installed.sourceId = "modrinth";
    installed.projectId = "example";
    installed.releaseId = "r1";
    CHECK_OK(index.upsert(installed));
    const auto v1 = createConfigurationVersion(game, "出发点");
    CHECK_OK(v1);
    const auto first = manifestOf(*v1);
    QVERIFY(first["baseline"].toBool());
    const auto state = first["state"].toObject();
    const auto files = state["files"].toObject();
    QVERIFY(!files.contains("saves/家/level.dat"));
    QVERIFY(!files.contains("screenshots/图.png"));
    QVERIFY(!files.contains("zml/config.json"));
    QVERIFY(!files.contains("zml/sync.json"));
    const auto mod = files["mods/local.jar"].toObject();
    QCOMPARE(mod["sha256"].toString().size(), 64);
    QCOMPARE(mod["mod"].toObject()["releaseId"].toString(), "r1");
    QCOMPARE(mod["mod"].toObject()["version"].toString(), "1.0");
    QVERIFY(mod["mod"].toObject()["enabled"].toBool());
    QCOMPARE(read(blob(original)), original);
    QVERIFY(!linked(blob(original), jar));
    QVERIFY(!read(QDir(*v1).filePath("zml-instance.json")).contains("fixture-uuid"));

    QVERIFY(QFile::rename(jar, disabled));
    QVERIFY(put(path("mods/extra.jar"), "extra"));
    QVERIFY(put(path("config/settings.toml"), "language=en"));
    QVERIFY(put(path("config/added.json"), "{}"));
    QVERIFY(put(path("saves/家/level.dat"), "player-progress"));
    QVERIFY(put(
        path("zml/config.json"),
        R"({"minecraftVersion":"1.21.2","quiltVersion":"0.26","selectedJvm":"next-java","useGraalVM":true,"selectedOnlineAccount":"current-player"})"));
    QVERIFY(put(path("zml/jvmArgs.json"), R"([{"arguments":["-Xmx2G"]}])"));
    index.rebuild();
    index.ready().waitForFinished();
    const auto v2 = createConfigurationVersion(game, "禁用并升级", SnapshotSource::Update);
    CHECK_OK(v2);
    const auto second = manifestOf(*v2);
    QVERIFY(!second["baseline"].toBool());
    QVERIFY(!second.contains("state"));
    QCOMPARE(second["parent"].toString(), QFileInfo(*v1).fileName());
    QVERIFY(!second["patch"].toArray().isEmpty());
    const auto diff = compareSnapshots(game, *v1, *v2);
    CHECK_OK(diff);
    QVERIFY(diff->counts.added && diff->counts.removed && diff->counts.modified);
    QSet<QString> rows;
    for (const auto &change : diff->entries) {
      rows.insert(change.key);
      if (change.key == "zml/disabled-mods/local.jar") {
        QCOMPARE(change.area, ChangeArea::Mod);
        QVERIFY(!change.after.toObject()["mod"].toObject()["enabled"].toBool(true));
        QCOMPARE(change.after.toObject()["sha256"], mod["sha256"]);
      }
    }
    for (const auto *key : {"minecraftVersion", "fabricVersion", "quiltVersion", "selectedJvm", "useGraalVM",
                            "jvmArguments", "config/settings.toml", "config/added.json", "mods/local.jar",
                            "zml/disabled-mods/local.jar", "mods/extra.jar"})
      QVERIFY2(rows.contains(key), key);
    QVERIFY(!rows.contains("saves/家/level.dat"));

    QVERIFY(QFile::remove(disabled));
    QVERIFY(QFile::remove(path("mods/extra.jar")));
    QVERIFY(zip(jar, {{"fabric.mod.json", R"({"id":"example","version":"3.0","name":"Third"})"}}));
    const auto newest = read(jar);
    QVERIFY(newest != original);
    QVERIFY(QFile::remove(path("config/settings.toml")));
    QVERIFY(QFile::remove(path("zml/jvmArgs.json")));
    QVERIFY(put(path("config/added.json"), R"({"value":3})"));
    index.rebuild();
    auto updated = index.records().first();
    updated.sourceId = "modrinth";
    updated.projectId = "example";
    updated.releaseId = "r3";
    CHECK_OK(index.upsert(updated));
    const auto v3 = createConfigurationVersion(game, "第三版");
    CHECK_OK(v3);
    const auto versions = configurationVersions(game);
    CHECK_OK(versions);
    QCOMPARE(versions->size(), 3);
    QCOMPARE(versions->front().sequence, 3);
    QCOMPARE(versions->at(1).source, SnapshotSource::Update);
    QCOMPARE(versions->back().baseline, true);
    QCOMPARE(snapshots(game)->size(), 0);
    const auto revert = previewRestore(game, *v1);
    CHECK_OK(revert);
    QVERIFY(revert->configurationOnly());
    QVERIFY(revert->added().contains("zml/jvmArgs.json"));
    QVERIFY(revert->removed().contains("config/added.json"));
    QCOMPARE(read(jar), newest);
    const auto undo = restore(*revert);
    CHECK_OK(undo);
    QCOMPARE(configurationVersions(game)->front().source, SnapshotSource::BeforeRestore);
    QCOMPARE(read(jar), original);
    QCOMPARE(read(path("config/settings.toml")), "language=zh");
    QVERIFY(!game.exists("config/added.json"));
    QVERIFY(read(path("zml/jvmArgs.json")).contains("-Xmx1G"));
    const auto oldConfig = QJsonDocument::fromJson(read(path("zml/config.json"))).object();
    QCOMPARE(oldConfig["minecraftVersion"].toString(), "1.21.1");
    QCOMPARE(oldConfig["fabricVersion"].toString(), "0.16.0");
    QCOMPARE(oldConfig["selectedJvm"].toString(), "synthetic-java");
    QVERIFY(!oldConfig.contains("useGraalVM"));
    QCOMPARE(oldConfig["selectedOnlineAccount"].toString(), "current-player");
    QCOMPARE(index.records().first().releaseId, "r1");
    QCOMPARE(read(path("saves/家/level.dat")), "player-progress");
    const auto same = compareSnapshots(game, *v1);
    CHECK_OK(same);
    QCOMPARE(same->entries.size(), 0);
    const auto forward = previewRestore(game, *v3);
    CHECK_OK(forward);
    CHECK_OK(restore(*forward));
    QVERIFY(QJsonDocument::fromJson(read(path("zml/config.json"))).object()["useGraalVM"].toBool());
    QCOMPARE(read(jar), newest);
    QVERIFY(!game.exists("config/settings.toml"));
    QVERIFY(!game.exists("zml/jvmArgs.json"));
    QCOMPARE(read(path("config/added.json")), R"({"value":3})");
    QCOMPARE(index.records().first().releaseId, "r3");
    QCOMPARE(read(path("saves/家/level.dat")), "player-progress");
    QCOMPARE(compareSnapshots(game, *v3)->entries.size(), 0);
    QCOMPARE(compareSnapshots(game, *undo, *v3)->entries.size(), 0);
  }

  void externalDiskComparison() {
    QVERIFY(put(path("journeymap/data/one.bin"), "world"));
    QVERIFY(put(path("another-file.dat"), "data"));
    const auto config = createConfigurationVersion(game, "配置");
    const auto full = createSnapshot(game, "全量");
    CHECK_OK(config);
    CHECK_OK(full);
    const auto files = manifestOf(*full)["state"].toObject()["files"].toObject();
    QVERIFY(files.contains("journeymap/data/one.bin"));
    QVERIFY(files.contains("saves/家/level.dat"));
    QVERIFY(!files.contains("logs/latest.log"));
    QCOMPARE(files["journeymap/data/one.bin"].toObject()["sha256"],
             files["saves/家/level.dat"].toObject()["sha256"]);
    QCOMPARE(hardLinkCount(QFileInfo(blob("world")).filesystemFilePath()).value(), 1u);
    QVERIFY(!linked(blob("world"), path("journeymap/data/one.bin")));
    QVERIFY(!compareSnapshots(game, *full, *config));
    const auto first = read(QDir(*config).filePath("zml-instance.json"));
    const auto fullHash = files["mods/local.jar"].toObject()["sha256"].toString();
    QVERIFY(first.contains(fullHash.toLatin1()));
    QCOMPARE(read(blob("local")), "local");
    QVERIFY(!linked(path("mods/local.jar"), blob("local")));
    const auto region = path("saves/家/region/r.0.0.mca");
    const auto before = QFileInfo(region).lastModified();
    QVERIFY(put(region, "edited"));
    QFile file(region);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QVERIFY(file.setFileTime(before, QFileDevice::FileModificationTime));
    file.close();
    QVERIFY(put(path("saves/家/level.dat"), "other"));
    QVERIFY(put(path("journeymap/data/two.bin"), "added"));
    QVERIFY(put(path("logs/latest.log"), "chatter"));
    QVERIFY(QFile::remove(path("another-file.dat")));
    const auto difference = compareSnapshots(game, *full);
    CHECK_OK(difference);
    QCOMPARE(difference->counts.added, 1);
    QCOMPARE(difference->counts.modified, 2);
    QCOMPARE(difference->counts.removed, 1);
    const auto declarative = compareSnapshots(game, *config);
    CHECK_OK(declarative);
    QVERIFY(declarative->entries.isEmpty());
    const auto full2 = createSnapshot(game, "外部修改后");
    CHECK_OK(full2);
    QCOMPARE(compareSnapshots(game, *full, *full2)->entries.size(), 4);
    QCOMPARE(read(blob("world")), "world");
    const auto plan = previewRestore(game, *full);
    CHECK_OK(plan);
    QVERIFY(!plan->configurationOnly());
    QVERIFY(plan->changed().contains("saves/家/region/r.0.0.mca"));
    QVERIFY(plan->removed().contains("journeymap/data/two.bin"));
    QVERIFY(plan->added().contains("another-file.dat"));
    CHECK_OK(restore(*plan));
    QCOMPARE(read(region), "region");
    QCOMPARE(read(path("saves/家/level.dat")), "world");
    QCOMPARE(read(path("another-file.dat")), "data");
    QCOMPARE(read(path("logs/latest.log")), "chatter");
    QVERIFY(!game.exists("journeymap/data/two.bin"));
    QVERIFY(!linked(blob("world"), path("saves/家/level.dat")));
    QVERIFY(put(path("saves/家/level.dat"), "third"));
    QCOMPARE(read(blob("world")), "world");
    QVERIFY(put(QDir(*full).filePath("zml-instance.json"), "{}"));
    QVERIFY(!previewRestore(game, *full));
    CHECK_OK(previewRestore(game, *full2));
    const auto history = snapshots(game);
    CHECK_OK(history);
    QCOMPARE(history->size(), 3);
    QCOMPARE(std::ranges::count_if(*history, [](const Snapshot &row) { return !row.error.isEmpty(); }), 1);
    InstanceLifecycleDialog dialog(root, game);
    dialog.show();
    dialog.findChild<QTabWidget *>("lifecycleTabs")->setCurrentIndex(1);
    auto *list = dialog.findChild<QTreeWidget *>("lifecycleHistory");
    QTRY_COMPARE(list->topLevelItemCount(), 3);
    QVERIFY(list->findItems("不可用", Qt::MatchExactly).first()->isDisabled());
    QVERIFY(list->currentItem() && !list->currentItem()->isDisabled());
  }

  void versionCheckpointsAndConflicts() {
    QStringList versions;
    for (int i = 1; i <= 18; ++i) {
      QVERIFY(put(path("config/settings.toml"), QByteArray::number(i)));
      const auto version = createConfigurationVersion(game, QString::number(i));
      CHECK_OK(version);
      versions << *version;
      QCOMPARE(manifestOf(*version)["baseline"].toBool(), i == 1 || i == 17);
    }
    QCOMPARE(configurationVersions(game)->size(), 18);
    const auto stale = previewRestore(game, versions[0]);
    CHECK_OK(stale);
    QVERIFY(put(path("config/settings.toml"), "outside"));
    QVERIFY(!restore(*stale));
    QCOMPARE(read(path("config/settings.toml")), "outside");
    QCOMPARE(configurationVersions(game)->size(), 18);
    {
      const auto lock = InstanceModLock::acquire(game);
      CHECK_OK(lock);
      QVERIFY(!createConfigurationVersion(game, "busy"));
      QVERIFY(!compareSnapshots(game, versions.front()));
      QVERIFY(!previewRestore(game, versions.front()));
      CHECK_OK(compareSnapshots(game, versions.front(), versions.back(), *lock));
    }
    QVERIFY(put(QDir(versions[1]).filePath("zml-instance.json"), "{}"));
    const auto surviving = configurationVersions(game);
    CHECK_OK(surviving);
    QCOMPARE(surviving->size(), 18);
    QVERIFY(surviving->first().error.isEmpty());
    QVERIFY(!surviving->at(2).error.isEmpty());
    QVERIFY(surviving->last().error.isEmpty());
    QVERIFY(!previewRestore(game, versions[2]));
    CHECK_OK(previewRestore(game, versions[16]));
    const auto latest = previewRestore(game, versions.last());
    CHECK_OK(latest);
    CHECK_OK(restore(*latest));
    QCOMPARE(read(path("config/settings.toml")), "18");
    const auto plan = previewRestore(game, versions.first());
    CHECK_OK(plan);
    QVERIFY(put(blob("1"), "tampered"));
    QVERIFY(!restore(*plan));
    QCOMPARE(read(path("config/settings.toml")), "18");
  }

  void snapshotPrivacy() {
    QVERIFY(put(path("config/my-mod.toml"), "api_key=\"synthetic-private-value\""));
    QVERIFY(put(path("config/.env.local"), "private-env"));
    QVERIFY(put(path("config/my-plugin.yaml"), QByteArray(65533, ' ') + "accessToken: synthetic"));
    QVERIFY(put(path("config/chat.xml"), "<password>test</password>"));
    QVERIFY(put(path("config/OAuth.yaml"), "private-oauth"));
    QVERIFY(put(path("config/test.keyring"), "private-keyring"));
    QVERIFY(put(path("config/nested/cookies.sqlite"), "private-db"));
    QVERIFY(put(path("zml/cloud-sync.json"), "private-binding"));
    QVERIFY(put(path("config/example.key"), "private-key"));
    const auto config = createConfigurationVersion(game, "安全配置");
    const auto full = createSnapshot(game, "安全全量");
    CHECK_OK(config);
    CHECK_OK(full);
    for (const auto &snapshot : {*config, *full}) {
      const auto files = manifestOf(snapshot)["state"].toObject()["files"].toObject();
      for (const auto *name :
           {"zml/config.json", "zml/cloud-sync.json", "config/.env.local", "config/my-plugin.yaml",
            "config/chat.xml", "config/OAuth.yaml", "config/test.keyring", "config/nested/cookies.sqlite",
            "config/example.key", "config/my-mod.toml", "config/credentials.json", "launcher_accounts.json",
            "zml/sync.json", "logs/latest.log"})
        QVERIFY(!files.contains(name));
      QVERIFY(!read(QDir(snapshot).filePath("zml-instance.json")).contains("fixture-uuid"));
    }
    for (const auto *name : {"config/my-mod.toml", "config/.env.local", "zml/cloud-sync.json",
                             "config/example.key", "zml/config.json"})
      QVERIFY(!QFileInfo::exists(blob(read(path(name)))));
    const auto copy = previewCopy(game, "clean");
    CHECK_OK(copy);
    QVERIFY(!copy->added().contains("config/my-mod.toml"));
    for (const auto kind : {ArchiveKind::Backup, ArchiveKind::Export, ArchiveKind::Prism}) {
      const auto output = temp->filePath(QString::number(int(kind)) + ".zip");
      CHECK_OK(writeArchive(game, output, kind));
      const auto import = previewImport(root, output, "clean");
      CHECK_OK(import);
      for (const auto *name : {"config/my-mod.toml", "config/my-plugin.yaml", "config/chat.xml",
                               "config/OAuth.yaml", "config/test.keyring", "config/nested/cookies.sqlite"})
        QVERIFY(!import->added().contains(name));
      QVERIFY(import->added().contains("config/settings.toml"));
    }
    QVERIFY(put(path("saves/家/mod/settings.ini"), "api_key=private"));
    QVERIFY(!archiveWorld(game, "家"));
    QVERIFY(game.exists("saves/家/level.dat"));
    const auto world = createWorldSnapshot(game, "家", "保护配置");
    CHECK_OK(world);
    QVERIFY(!QFileInfo::exists(QDir(*world).filePath("game/mod/settings.ini")));
    QVERIFY(put(path("saves/家/mod/settings.ini"), "safe=true"));
    const auto recoverWorld = previewWorldRestore(game, "家", *world);
    CHECK_OK(recoverWorld);
    QVERIFY(!recoverWorld->removed().contains("mod/settings.ini"));
    QVERIFY(put(path("config/my-mod.toml"), "now public"));
    const auto plan = previewRestore(game, *config);
    CHECK_OK(plan);
    QVERIFY(!plan->removed().contains("config/my-mod.toml"));
    QVERIFY(put(path("zml/jvmArgs.json"), R"([{"arguments":["-DapiKey=synthetic-private-value"]}])"));
    QVERIFY(!createSnapshot(game, "风险参数"));
    QVERIFY(!createConfigurationVersion(game, "风险参数"));
    QVERIFY(put(path("zml/jvmArgs.json"), "[]"));
    QVERIFY(put(path("config/settings.toml"), "token = 'sensitive'"));
    const auto blocked = previewRestore(game, *full);
    QVERIFY(!blocked);
    QVERIFY(blocked.error().contains("凭据"));
    QVERIFY(!previewRestore(game, temp->filePath(QString::number(int(ArchiveKind::Backup)) + ".zip")));
    QCOMPARE(read(path("config/settings.toml")), "token = 'sensitive'");
  }

  void resumeHistoryAfterDamage() {
    const auto first = createConfigurationVersion(game, "V1");
    CHECK_OK(first);
    QVERIFY(put(path("config/settings.toml"), "v2"));
    const auto second = createConfigurationVersion(game, "V2");
    CHECK_OK(second);
    const auto broken = QDir(*second).filePath("zml-instance.json");
    QVERIFY(put(broken, "incomplete"));
    QVERIFY(put(path("config/settings.toml"), "unsaved"));
    QVERIFY(!previewRestore(game, *second));
    const auto recover = previewRestore(game, *first);
    CHECK_OK(recover);
    const auto undo = restore(*recover);
    CHECK_OK(undo);
    QCOMPARE(read(path("config/settings.toml")), "language=zh");
    QCOMPARE(read(broken), "incomplete");
    const auto rows = configurationVersions(game);
    CHECK_OK(rows);
    QCOMPARE(rows->size(), 3);
    QVERIFY(rows->first().restarted);
    QVERIFY(rows->first().baseline);
    QVERIFY(!rows->at(1).error.isEmpty());
    QCOMPARE(rows->first().path, *undo);
    QCOMPARE(manifestOf(*undo)["parent"].toString(), QFileInfo(*second).fileName());
    const auto back = previewRestore(game, *undo);
    CHECK_OK(back);
    CHECK_OK(restore(*back));
    QCOMPARE(read(path("config/settings.toml")), "unsaved");
    const auto more = createConfigurationVersion(game, "继续");
    CHECK_OK(more);
    QVERIFY(!manifestOf(*more)["baseline"].toBool());
    QCOMPARE(compareSnapshots(game, *undo, *more)->entries.size(), 0);
  }

  void independentObjectStore() {
    const auto snapshot = createSnapshot(game, "完整");
    CHECK_OK(snapshot);
    QVERIFY(put(path("saves/家/level.dat"), "new-progress"));
    const auto original = previewRestore(game, *snapshot);
    CHECK_OK(original);
    const auto outside = temp->filePath("other.bin");
    QVERIFY(makeLink(blob("world"), outside));
    QVERIFY(!previewRestore(game, *snapshot));
    QVERIFY(!restore(*original));
    QCOMPARE(read(path("saves/家/level.dat")), "new-progress");
    QVERIFY(QFile::remove(outside));
    CHECK_OK(previewRestore(game, *snapshot));
#ifndef Q_OS_WIN
    const auto moved = temp->filePath("outside-objects");
    const auto store = root.filePath("zml/snapshots/objects");
    QVERIFY(QDir().rename(store, moved));
    QVERIFY(QFile::link(moved, store));
    QVERIFY(!previewRestore(game, *snapshot));
    QVERIFY(!createConfigurationVersion(game, "禁止越界"));
    QVERIFY(!createSnapshot(game, "禁止越界"));
    QCOMPARE(read(path("saves/家/level.dat")), "new-progress");
#endif
  }

  void legacyFullSnapshot() {
    const auto current = createSnapshot(game, "现状");
    CHECK_OK(current);
    const QDir legacy(QFileInfo(*current).dir().filePath("legacy"));
    const QByteArray content = "legacy-volume";
    const QJsonObject entry{
        {"path", "options.txt"}, {"size", content.size()}, {"sha256", QFileInfo(blob(content)).fileName()}};
    const QJsonObject metadata{
        {"format", "zml-instance"},
        {"version", 1},
        {"kind", "snapshot"},
        {"instance", game.dirName()},
        {"world", ""},
        {"label", "旧版"},
        {"created", "2025-03-01T04:05:06.700Z"},
        {"versions", QJsonObject{{"minecraftVersion", "1.21.1"}, {"fabricVersion", "0.16.0"}}},
        {"files", QJsonArray{entry}}};
    QVERIFY(put(legacy.filePath("game/options.txt"), content));
    QVERIFY(put(legacy.filePath("zml-instance.json"), QJsonDocument(metadata).toJson()));
    const auto list = snapshots(game);
    CHECK_OK(list);
    QCOMPARE(list->size(), 2);
    const auto plan = previewRestore(game, legacy.absolutePath());
    CHECK_OK(plan);
    QVERIFY(plan->changed().contains("options.txt"));
    const auto undo = restore(*plan);
    CHECK_OK(undo);
    QCOMPARE(read(path("options.txt")), content);
    QCOMPARE(read(path("zml/jvmArgs.json")), "[]");
    QVERIFY(read(path("zml/config.json")).contains("fixture-uuid"));
    const auto revert = previewRestore(game, *undo);
    CHECK_OK(revert);
    CHECK_OK(restore(*revert));
    QCOMPARE(read(path("saves/家/level.dat")), "world");
    QCOMPARE(read(path("options.txt")), "volume");
  }

  void textDifferences() {
    const auto config = path("config/settings.toml");
    QVERIFY(put(config, "fixed=true\nwidth=600\naudio=1\nremove=1\n"));
    const auto first = createConfigurationVersion(game, "初始");
    CHECK_OK(first);
    QVERIFY(put(config, "fixed=true\nwidth=800\naudio=1\n"));
    QVERIFY(put(path("config/new.ini"), "enabled=true\n"));
    QVERIFY(put(path("config/binary.json"), QByteArray("a\0b", 3)));
    QVERIFY(put(path("config/large.toml"), QByteArray(20000, 'a')));
    QVERIFY(put(path("config/lines.properties"), QByteArray(300, '\n')));
    QVERIFY(put(path("config/injected.json"), R"({"accessToken":"synthetic"})"));
    const auto next = createConfigurationVersion(game, "修改");
    CHECK_OK(next);
    const auto diff = compareSnapshots(game, *first, *next);
    CHECK_OK(diff);
    QCOMPARE(diff->entries.size(), 5);
    for (const auto &entry : diff->entries) {
      if (entry.key == "config/settings.toml") {
        QCOMPARE(entry.lines.size(), 3);
        QCOMPARE(entry.lines[0].kind, ChangeKind::Removed);
        QCOMPARE(entry.lines[0].line, 2);
        QCOMPARE(entry.lines[0].text, "width=600");
        QCOMPARE(entry.lines[1].kind, ChangeKind::Added);
        QCOMPARE(entry.lines[1].line, 2);
        QCOMPARE(entry.lines[1].text, "width=800");
        QCOMPARE(entry.lines[2].line, 4);
        QCOMPARE(entry.lines[2].text, "remove=1");
      } else if (entry.key == "config/new.ini") {
        QCOMPARE(entry.lines.size(), 1);
        QCOMPARE(entry.lines.first().text, "enabled=true");
      } else {
        QVERIFY(entry.lines.isEmpty());
      }
      QVERIFY(entry.key != "config/injected.json");
    }
    const auto disk = compareSnapshots(game, *first);
    CHECK_OK(disk);
    QCOMPARE(disk->entries.size(), 5);
    QVERIFY(!read(QDir(*next).filePath("zml-instance.json")).contains("width=800"));
  }

  void externalModReplacement() {
    const auto jar = path("mods/local.jar");
    const auto touch = [&](const QDateTime &time) {
      QFile file(jar);
      return file.open(QIODevice::ReadWrite | QIODevice::ExistingOnly) &&
             file.setFileTime(time, QFileDevice::FileModificationTime);
    };
    const auto noIndex = createConfigurationVersion(game, "未录入索引");
    CHECK_OK(noIndex);
    QVERIFY(touch(QDateTime::currentDateTime().addDays(-1)));
    const auto unchanged = compareSnapshots(game, *noIndex);
    CHECK_OK(unchanged);
    QVERIFY(unchanged->entries.isEmpty());

    QVERIFY(zip(jar, {{"fabric.mod.json", R"({"id":"example","version":"1.0","name":"Example"})"}}));
    const auto previous = QFileInfo(jar).lastModified();
    const auto size = QFileInfo(jar).size();
    InstanceModIndex index;
    index.initialize(game);
    auto record = index.records().first();
    record.sourceId = "modrinth";
    record.projectId = "example";
    record.releaseId = "first";
    CHECK_OK(index.upsert(record));
    const auto known = createConfigurationVersion(game, "已安装");
    CHECK_OK(known);
    QVERIFY(zip(jar, {{"fabric.mod.json", R"({"id":"example","version":"2.0","name":"Example"})"}}));
    QCOMPARE(QFileInfo(jar).size(), size);
    QVERIFY(touch(previous));
    const auto changed = compareSnapshots(game, *known);
    CHECK_OK(changed);
    QCOMPARE(changed->entries.size(), 1);
    const auto &row = changed->entries.front();
    QCOMPARE(row.area, ChangeArea::Mod);
    QCOMPARE(row.before.toObject()["mod"].toObject()["releaseId"].toString(), "first");
    const auto now = row.after.toObject()["mod"].toObject();
    QCOMPARE(now["version"].toString(), "2.0");
    QCOMPARE(now["sourceId"].toString(), "local");
    QVERIFY(!now.contains("releaseId"));
    QVERIFY(row.before.toObject()["sha256"] != row.after.toObject()["sha256"]);
  }

  void compactVersionsAndSharedBlobs() {
    auto totals = [&] {
      QPair<qsizetype, qint64> result{};
      const QDir store(root.filePath("zml/snapshots/objects"));
      for (const auto &bucket : store.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        for (const auto &file : QDir(bucket.absoluteFilePath()).entryInfoList(QDir::Files)) {
          ++result.first;
          result.second += file.size();
        }
      }
      return result;
    };
    for (int i = 0; i < 48; ++i)
      QVERIFY(put(path("config/fixture/" + QString::number(i) + ".toml"), "shared=true"));
    const auto jar = path("mods/demo-extra.jar");
    QVERIFY(zip(jar, {{"fabric.mod.json", R"({"id":"sample","version":"1.0"})"},
                      {"assets/content", QByteArray(512 * 1024, 't')}}));
    const auto v1 = createConfigurationVersion(game, "完整配置");
    CHECK_OK(v1);
    const auto first = totals();
    QVERIFY(first.first < 16);
    QCOMPARE(read(blob(read(jar))), read(jar));
    QVERIFY(!linked(blob(read(jar)), jar));
    const QByteArray update = "shared=false";
    QVERIFY(put(path("config/fixture/36.toml"), update));
    const auto v2 = createConfigurationVersion(game, "只改变一个文件");
    CHECK_OK(v2);
    const auto second = totals();
    QCOMPARE(second.first - first.first, 1);
    QCOMPARE(second.second - first.second, update.size());
    const auto patch = manifestOf(*v2)["patch"].toArray();
    QCOMPARE(patch.size(), 1);
    QCOMPARE(patch.first().toArray().at(0).toString(), "~");
    QCOMPARE(patch.first().toArray().at(2).toString(), "config/fixture/36.toml");
    const auto bytes = [&](const QString &version) {
      return QFileInfo(QDir(version).filePath("zml-instance.json")).size();
    };
    QVERIFY(bytes(*v2) * 4 < bytes(*v1));
    const auto v3 = createConfigurationVersion(game, "没有改变");
    CHECK_OK(v3);
    QVERIFY(manifestOf(*v3)["patch"].toArray().isEmpty());
    QCOMPARE(totals(), second);
    CHECK_OK(createSnapshot(game, "全量"));
    const auto whole = totals();
    const auto plan = previewCopy(game, "副本");
    CHECK_OK(plan);
    CHECK_OK(restore(*plan));
    const QDir copy(root.filePath("instances/副本"));
    CHECK_OK(createConfigurationVersion(copy, "副本配置"));
    CHECK_OK(createSnapshot(copy, "副本全量"));
    QCOMPARE(totals(), whole);
    QVERIFY(!linked(path("config/fixture/36.toml"), copy.filePath("config/fixture/36.toml")));
    QVERIFY(put(copy.filePath("config/fixture/36.toml"), "different"));
    QCOMPARE(read(path("config/fixture/36.toml")), update);
    QCOMPARE(read(blob(update)), update);
  }

  void zipRoundTrip() {
    const auto backup = temp->filePath("完整备份.zip");
    const auto portable = temp->filePath("导出.zip");
    CHECK_OK(writeArchive(game, backup, ArchiveKind::Backup));
    CHECK_OK(writeArchive(game, portable, ArchiveKind::Export));
    QVERIFY(!writeArchive(game, backup, ArchiveKind::Backup));
    QVERIFY(!writeArchive(game, path("archive.zip"), ArchiveKind::Backup));
    const auto whole = previewImport(root, backup, "备份副本");
    CHECK_OK(whole);
    QVERIFY(whole->added().contains("saves/家/level.dat"));
    QVERIFY(whole->added().contains("screenshots/图.png"));
    QVERIFY(!whole->added().contains("zml/mods.json"));
    QVERIFY(!whole->added().contains("zml/modpack.json"));
    QVERIFY(!whole->added().contains("zml/sync.json"));
    QVERIFY(!whole->added().contains("config/credentials.json"));
    CHECK_OK(restore(*whole));
    const QDir clone(root.filePath("instances/备份副本"));
    QVERIFY(linked(library, clone.filePath("zml/disabled-mods/demo.jar")));
    QVERIFY(!linked(path("saves/家/level.dat"), clone.filePath("saves/家/level.dat")));
    QCOMPARE(read(clone.filePath("saves/家/level.dat")), "world");
    const auto small = previewImport(root, portable, "便携");
    CHECK_OK(small);
    QVERIFY(!small->added().contains("saves/家/level.dat"));
    QVERIFY(!small->added().contains("screenshots/图.png"));
    QVERIFY(!small->added().contains("options.txt"));
    QVERIFY(small->added().contains("mods/local.jar"));
    QVERIFY(!previewRestore(game, portable));
    QVERIFY(!previewRestore(clone, backup));
    QVERIFY(put(path("saves/家/level.dat"), "independent"));
    const auto restoreZip = previewRestore(game, backup);
    CHECK_OK(restoreZip);
    CHECK_OK(restore(*restoreZip));
    QCOMPARE(read(path("saves/家/level.dat")), "world");
    QVERIFY(read(path("zml/config.json")).contains("fixture-uuid"));
    QVERIFY(put(portable, "changed"));
    QVERIFY(!restore(*small));
    QVERIFY(!root.exists("instances/便携"));
  }

  void completePrismLibraryDenyList() {
    const QDir profile(temp->filePath("CompletePack"));
    const QByteArray pack = R"({"formatVersion":1,"components":[{"uid":"net.minecraft","version":"1.21"},{"uid":"demo.replace"}]})";
    const auto download = [](const QByteArray &bytes) {
      return QJsonObject{{"url", "https://libraries.minecraft.net/demo.jar"}, {"size", bytes.size()},
                         {"sha1", QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha1).toHex())}};
    };
    const auto library = [&](const QString &name) {
      return QJsonObject{{"name", name}, {"downloads", QJsonObject{{"artifact", download("lib")}}}};
    };
    const QByteArray index = R"({"objects":{}})";
    auto assets = download(index);
    assets.insert("id", "demo");
    const QJsonObject base{{"uid", "net.minecraft"}, {"version", "1.21"}, {"mainClass", "demo.Main"},
                           {"minecraftArguments", "--demo"}, {"assetIndex", assets},
                           {"mainJar", QJsonObject{{"downloads", QJsonObject{{"artifact", download("client")}}}}},
                           {"libraries", QJsonArray{library("demo:core:1")}}};
    const QJsonObject patch{{"uid", "demo.replace"}, {"order", 1}, {"+libraries", QJsonArray{library("demo:core:2")}}};
    QVERIFY(put(profile.filePath("mmc-pack.json"), pack));
    QVERIFY(put(profile.filePath("patches/net.minecraft.json"), QJsonDocument(base).toJson()));
    QVERIFY(put(profile.filePath("patches/demo.replace.json"), QJsonDocument(patch).toJson()));
    QVERIFY(put(profile.filePath(".minecraft/config/demo.cfg"), "ok"));
    const auto imported = previewImport(root, profile.path(), "Complete");
    CHECK_OK(imported);
    CHECK_OK(restore(*imported));
    const QDir runtime(root.filePath("versions/[MMC]" + imported->versions()["mmcPatchHash"].toString()));
    const auto deny = runtime.filePath("zml/denyLibraries.json");
    QCOMPARE(QJsonDocument::fromJson(read(deny)).array(), QJsonArray{"demo:core:1"});
    AppContext app;
    Version version(app);
    version.directory = runtime;
    QVERIFY(version.loadJson());
    QVERIFY(put(runtime.filePath(runtime.dirName() + ".jar"), "client"));
    QVERIFY(put(root.filePath("assets/indexes/demo.json"), index));
    QVERIFY(put(root.filePath("libraries/demo/core/2/core-2.jar"), "lib"));
    LaunchContext launch;
    launch.target = LaunchTarget::NativeImage;
    launch.account = FixtureAccount::make("fixture");
    launch.minecraftDirectory = root;
    launch.gameDirectory = QDir(root.filePath("instances/Complete"));
    launch.instanceJvmArguments.addArg(JvmArg(QStringList{"-p", "${library_directory}/demo/core/1/core-1.jar"}));
    const auto plan = version.prepareLaunch(launch);
    QVERIFY2(plan, plan ? "" : qPrintable(plan.error().message));
    QVERIFY(!plan->jvmArguments.contains("-p"));
    QVERIFY(plan->jvmArguments.join(' ').contains("core-2.jar"));
    QVERIFY(put(deny, "[]"));
    QVERIFY(!version.loadJson());
    const auto reuse = previewImport(root, profile.path(), "Tampered");
    CHECK_OK(reuse);
    QVERIFY(!restore(*reuse));
    QVERIFY(!root.exists("instances/Tampered"));
  }

  void sharedPrismRuntime() {
    const QDir profile(temp->filePath("SharedPack"));
    const QDir base(root.filePath("versions/Vanilla"));
    QVERIFY(put(base.filePath("zml/version.json"), R"({"minecraftVersion":"1.21","managed":true})"));
    QVERIFY(put(base.filePath("Vanilla.json"), R"({"id":"1.21","mainClass":"original.Main"})"));
    QVERIFY(zip(base.filePath("Vanilla.jar"), {{"info.txt","original"}}));
    const QByteArray pack = R"({"formatVersion":1,"components":[{"uid":"net.minecraft","version":"1.21"},{"uid":"demo.extra"}]})";
    const QByteArray patch = R"({"uid":"demo.extra","version":"1","order":3,"mainClass":"demo.Main",
        "+jvmArgs":["-Dfile.encoding=UTF-8"],"compatibleJavaMajors":[17,21],"libraries":[{"name":"demo:local:1","MMC-hint":"local"}]})";
    const auto jar = profile.filePath("libraries/local-1.jar");
    QVERIFY(zip(jar, {{"info","data"}}));
    const auto original = read(jar);
    QVERIFY(put(profile.filePath("mmc-pack.json"), pack));
    QVERIFY(put(profile.filePath("patches/demo.extra.json"), patch));
    QVERIFY(put(profile.filePath(".minecraft/config/demo.cfg"), "one"));
    QVERIFY(put(profile.filePath("instance.cfg"), "OverrideMemory=true\nMaxMemAlloc=8192\n"));
    const auto first = previewImport(root, profile.path(), "First");
    CHECK_OK(first);
    QVERIFY(!first->createsVersion());
    const auto hash = first->versions()["mmcPatchHash"].toString();
    QCOMPARE(hash.size(), 64);
    CHECK_OK(restore(*first));
    const QDir runtime(root.filePath("versions/[MMC]" + hash));
    QVERIFY(!runtime.exists("zml/jvmArgs.json"));
    QVERIFY(read(root.filePath("instances/First/zml/jvmArgs.json")).contains("-Xmx8192m"));
    AppContext app;
    Version version(app);
    version.directory = runtime;
    QVERIFY(version.loadJson());
    QVERIFY(version.canUseForIndependentInstance());
    QCOMPARE(version.spec.mmcPatchHash, hash);
    QCOMPARE(version.jvmArgsOverride(), QStringList{"-Dfile.encoding=UTF-8"});
    const auto configPath = runtime.filePath("zml/version.json");
    const auto settings = read(configPath);
    QVERIFY(settings.contains("jvmArgsOverride"));
    const auto gameJson = QJsonDocument::fromJson(read(runtime.filePath(runtime.dirName() + ".json"))).object();
    QVERIFY(!gameJson["arguments"].toObject().contains("jvm"));
    QVERIFY(put(configPath, QByteArray(settings).replace("UTF-8", "UTF-16")));
    QVERIFY(!version.loadJson());
    QVERIFY(put(configPath, settings));
    QVERIFY(version.loadJson());
    auto ordinary = version.spec;
    ordinary.mmcPatchHash.clear();
    QVERIFY(ordinary != version.spec);
    QCOMPARE(QSet<VersionSpec>({ordinary, version.spec}).size(), 2);
    const auto archive = temp->filePath("Second.zip");
    QVERIFY(zip(archive, {{"renamed/.minecraft/config/demo.cfg","two"}, {"renamed/.minecraft/mods/extra.jar","data"},
      {"renamed/patches/demo.extra.json",patch}, {"renamed/libraries/local-1.jar",original},
      {"renamed/mmc-pack.json",pack}}));
    auto second = previewImport(root, archive, "Second");
    CHECK_OK(second);
    QCOMPARE(second->versions(), first->versions());
    CHECK_OK(restore(*second));
    QVERIFY(!root.exists("instances/Second/zml/jvmArgs.json"));
    QCOMPARE(read(root.filePath("instances/First/config/demo.cfg")), "one");
    QCOMPARE(read(root.filePath("instances/Second/config/demo.cfg")), "two");
    const QDir instance(root.filePath("instances/Second"));
    const auto copy = previewCopy(instance, "Copy");
    CHECK_OK(copy);
    QCOMPARE(copy->versions(), first->versions());
    const auto portable = temp->filePath("portable-mmc.zip");
    CHECK_OK(writeArchive(instance, portable, ArchiveKind::Export));
    auto restored = previewImport(root, portable, "Restored");
    CHECK_OK(restored);
    QCOMPARE(restored->versions(), first->versions());
    QVERIFY(!writeArchive(instance, temp->filePath("bad.zip"), ArchiveKind::Prism));
    QVERIFY(put(profile.filePath("patches/demo.extra.json"), QByteArray(patch).replace("demo.Main","demo.Other")));
    const auto changed = previewImport(root, profile.path(), "Changed");
    CHECK_OK(changed);
    QVERIFY(changed->versions() != first->versions());
    QVERIFY(put(profile.filePath("patches/demo.extra.json"), patch));
    QVERIFY(zip(jar, {{"info","other"}}));
    const auto different = previewImport(root, profile.path(), "Different");
    CHECK_OK(different);
    QVERIFY(different->versions() != first->versions());
    const auto local = runtime.filePath("libraries/demo/local/1/local-1.jar");
    QVERIFY(put(local, "corrupt"));
    QVERIFY(!version.loadJson());
    const auto damaged = previewImport(root, archive, "Damaged");
    CHECK_OK(damaged);
    QVERIFY(!restore(*damaged));
    QVERIFY(!root.exists("instances/Damaged"));
    QVERIFY(put(local, original));
    QVERIFY(version.loadJson());
    const auto json = runtime.filePath(runtime.dirName() + ".json");
    QVERIFY(put(json, read(json).replace("demo.Main","other.Main")));
    QVERIFY(!version.loadJson());
  }

  void customPrism() {
    const QDir profile(temp->filePath("Custom"));
    const QDir base(root.filePath("versions/Shared"));
    const QString lib = "libraries/demo/local/1/local-1.jar";
    const auto archive = temp->filePath("custom.zip");
    QVERIFY(put(base.filePath("zml/version.json"), R"({"minecraftVersion":"1.21","managed":true})"));
    QVERIFY(put(base.filePath("Shared.json"), R"({"id":"1.21","mainClass":"original.Main","arguments":{"game":["--demo"]}})"));
    QVERIFY(zip(base.filePath("Shared.jar"), {{"original.txt","base"},{"replace.txt","old"},{"META-INF/signature","old"}}));
    QVERIFY(zip(profile.filePath("libraries/local.jar"), {{"data.txt","inert"}}));
    QVERIFY(zip(profile.filePath("jarmods/mod.jar"), {{"replace.txt","new"}}));
    QVERIFY(zip(profile.filePath("jarmods/early.jar"), {{"replace.txt","early"}}));
    QVERIFY(put(root.filePath(lib), "global"));
    const QByteArray pack = R"({"formatVersion":1,"components":[{"uid":"net.minecraft","version":"1.21"},{"uid":"demo.custom","custom":true}]})";
    const QByteArray patch = R"({"formatVersion":1,"uid":"demo.custom","mainClass":"demo.Main",
        "+jvmArgs":["-Dfile.encoding=UTF-8"],"+tweakers":["demo.Tweak"],"libraries":[{"name":"demo:local:1","MMC-hint":"local","MMC-filename":"local.jar"}],
        "jarMods":[{"name":"custom.jarmods:early:1","MMC-hint":"local","MMC-filename":"early.jar"},
                   {"name":"custom.jarmods:mod:1","MMC-hint":"local","MMC-filename":"mod.jar"}]})";
    QList<QPair<QByteArray,QByteArray>> files{{"mmc-pack.json",pack},{"patches/demo.custom.json",patch},
      {"libraries/local.jar",read(profile.filePath("libraries/local.jar"))},
      {"jarmods/mod.jar",read(profile.filePath("jarmods/mod.jar"))},
      {"jarmods/early.jar",read(profile.filePath("jarmods/early.jar"))},
      {"instance.cfg", "[General]\n"
        "ConfigVersion=1.3\n"
        "PreLaunchCommand=ignored\n"
        "OverrideJavaArgs=true\n"
        "JvmArgs=\"-Dname=\\\"A B\\\" -Xmx1G --add-opens java.base/java.lang=ALL-UNNAMED\"\n"
        "OverrideMemory=true\n"
        "MinMemAlloc=8192\n"
        "MaxMemAlloc=2048\n"},{"minecraft/options.txt","demo"},
      {"minecraft/config/credentials.json","private"},{"minecraft/mods/demo.jar","content"}};
    for (const auto &[key, bytes] : files) QVERIFY(put(profile.filePath(QString::fromUtf8(key)), bytes));
    QVERIFY(zip(archive, files));
    for (const QString name : {"Directory", "Archive"}) {
      const auto source = name == "Archive" ? archive : profile.path();
      const QDir dest(root.filePath("versions/" + name));
      const auto preview = previewImport(root, source, name);
      CHECK_OK(preview);
      QVERIFY(preview->createsVersion());
      QVERIFY(preview->added().contains(lib));
      QVERIFY(!dest.exists());
      {
        QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
        InstanceLifecycleDialog dialog(root, std::nullopt);
        dialog.show();
        QTimer modals;
        connect(&modals, &QTimer::timeout, this, [&] {
          auto *modal = QApplication::activeModalWidget();
          if (auto *input = qobject_cast<QInputDialog *>(modal)) {
            input->setTextValue(name);
            input->accept();
          } else if (modal && modal->objectName() == "lifecyclePreview") {
            modal->findChild<QPushButton *>("lifecycleApply")->click();
          }
        });
        modals.start(10);
        QVERIFY(isInstanceImport(source).value_or(false));
        dialog.importInstance(source);
        QTRY_COMPARE(dialog.publishedInstance(), name);
      }
      QVERIFY(!root.exists("instances/" + name));
      QVERIFY(!dest.exists("instance.cfg") && !dest.exists("config/credentials.json"));
      QCOMPARE(read(dest.filePath("options.txt")), "demo");
      QVERIFY(linked(library, dest.filePath("mods/demo.jar")));
      QCOMPARE(read(dest.filePath(lib)), files.at(2).second);
      QCOMPARE(read(root.filePath(lib)), "global");
      AppContext app;
      Instance instance(app);
      instance.versionAsInstance = true;
      instance.directory = dest;
      instance.readJvmArgsConfig();
      instance.minecraftDirectory = root;
      QVERIFY(instance.associateVersion(dest));
      QVERIFY(!instance.usingVersion->IsManaged && instance.usingVersion->enableLibOverride);
      instance.selectedJvm = temp->filePath("fake-jdk");
#ifdef Q_OS_WIN
      const auto java = instance.selectedJvm + "/bin/java.exe";
#else
      const auto java = instance.selectedJvm + "/bin/java";
#endif
      QVERIFY(put(java, "never run"));
      QVERIFY(QFile::setPermissions(java, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
      QVERIFY(put(instance.selectedJvm + "/release", "JAVA_VERSION=\"21\"\n"));
      const auto plan = instance.generateBootArg(FixtureAccount::make("fixture"));
      QVERIFY2(plan, plan ? "" : qPrintable(plan.error().message));
      QCOMPARE(plan->mainClass, "demo.Main");
      QCOMPARE(plan->jvmArguments.count("-Dfile.encoding=UTF-8"), 1);
      QVERIFY(plan->jvmArguments.contains("-Dname=A B"));
      QVERIFY(plan->jvmArguments.contains("-Xms2048m"));
      QVERIFY(plan->jvmArguments.contains("-Xmx8192m"));
      QVERIFY(!plan->jvmArguments.contains("-Xmx1G"));
      QVERIFY(plan->jvmArguments.contains("java.base/java.lang=ALL-UNNAMED"));
      QVERIFY(plan->jvmArguments.join(' ').contains(dest.filePath(lib)));
      QVERIFY(plan->jvmArguments.join(' ').contains(dest.filePath(name + ".jar")));
      QVERIFY(plan->gameArguments.contains("demo.Tweak"));
      const auto bytes = read(dest.filePath(name + ".jar"));
      auto *reader = archive_read_new();
      auto cleanup = qScopeGuard([&]{ archive_read_free(reader); });
      archive_read_support_format_zip(reader);
      QCOMPARE(archive_read_open_memory(reader, bytes.data(), bytes.size()), ARCHIVE_OK);
      archive_entry *header;
      QMap<QString,QByteArray> contents;
      while (archive_read_next_header(reader, &header) == ARCHIVE_OK) {
        QByteArray data(archive_entry_size(header), Qt::Uninitialized);
        QCOMPARE(archive_read_data(reader, data.data(), data.size()), data.size());
        contents.insert(QString::fromUtf8(archive_entry_pathname_utf8(header)), data);
      }
      QCOMPARE(contents.size(), 2);
      QCOMPARE(contents["replace.txt"], "new");
      QCOMPARE(contents["original.txt"], "base");
    }
    const auto stale = previewImport(root, profile.path(), "Stale");
    CHECK_OK(stale);
    const auto original = read(base.filePath("Shared.jar"));
    QVERIFY(put(base.filePath("Shared.jar"), "changed"));
    QVERIFY(!restore(*stale));
    QVERIFY(!root.exists("versions/Stale"));
    QVERIFY(put(base.filePath("Shared.jar"), original));
    const auto changed = previewImport(root, profile.path(), "Changed");
    CHECK_OK(changed);
    QVERIFY(put(profile.filePath("minecraft/options.txt"), "after preview"));
    QVERIFY(!restore(*changed));
    QVERIFY(!root.exists("versions/Changed"));
    for (const QByteArray bad : {QByteArray("not zip"), QByteArray{}}) {
      files[3].second = bad;
      QVERIFY(zip(archive, files));
      QVERIFY(!previewImport(root, archive, "Broken"));
    }
    QVERIFY(put(profile.filePath("patches/demo.custom.json"), R"({"uid":"demo.custom","+jvmArgs":["-agentlib:test"]})"));
    QVERIFY(!previewImport(root, profile.path(), "Unsafe"));
    for (const auto &bad : {QByteArray(patch).replace("local.jar", "../outside.jar"),
                            QByteArray(patch).replace("\"demo:local:1\"", "\"demo:local:1\",\"size\":1"),
                            QByteArray(patch).replace("demo.custom", "other")}) {
      QVERIFY(put(profile.filePath("patches/demo.custom.json"), bad));
      QVERIFY(!previewImport(root, profile.path(), "Bad"));
    }
    files.removeAt(4);
    files.removeAt(3);
    files[1].second = R"({"uid":"demo.custom","mainJar":{"name":"demo:local:1","MMC-hint":"local","MMC-filename":"local.jar"}})";
    QVERIFY(zip(archive, files));
    const auto replacement = previewImport(root, archive, "Replacement");
    CHECK_OK(replacement);
    CHECK_OK(restore(*replacement));
    QCOMPARE(read(root.filePath("versions/Replacement/Replacement.jar")), files.at(2).second);
    QVERIFY(!QJsonDocument::fromJson(read(root.filePath("versions/Replacement/zml/version.json")))
                 .object()["enableLibOverride"].toBool());
    files.removeAt(2);
    files[1].second = R"({"uid":"demo.custom","mainClass":"fixture.Main"})";
    QVERIFY(zip(archive, files));
    const auto inherited = previewImport(root, archive, "Inherited");
    CHECK_OK(inherited);
    CHECK_OK(restore(*inherited));
    QVERIFY(!root.exists("versions/Inherited/Inherited.jar"));
    QVERIFY(!root.exists("versions/Inherited/libraries"));
    QVERIFY(put(base.filePath("zml/version.json"), R"({"managed":true})"));
    CHECK_OK(previewImport(root, archive, "OldManaged"));
    QVERIFY(QFile::remove(base.filePath("zml/version.json")));
    QVERIFY(!previewImport(root, archive, "NoBase"));
  }

  void prismSettings() {
    const QDir profile(temp->filePath("Settings"));
    QVERIFY(put(profile.filePath("mmc-pack.json"),
                R"({"formatVersion":1,"components":[{"uid":"net.minecraft","version":"1.21"}]})"));
    QVERIFY(put(profile.filePath("minecraft/options.txt"), "demo"));
    const auto config = profile.filePath("instance.cfg");
    QVERIFY(put(config, "OverrideMemory=false\nMaxMemAlloc=bad\nOverrideJavaArgs=false\nJvmArgs=-Dold=true"));
    const auto disabled = previewImport(root, profile.path(), "Disabled");
    CHECK_OK(disabled);
    QVERIFY(!disabled->added().contains("zml/jvmArgs.json"));
    QVERIFY(put(config, "OverrideJavaArgs=true\nJvmArgs=-Dname='A B' -XX:+UseG1GC\nOverrideMemory=false\nMaxMemAlloc=512"));
    QVERIFY(!restore(*disabled));
    const auto enabled = previewImport(root, profile.path(), "Enabled");
    CHECK_OK(enabled);
    CHECK_OK(restore(*enabled));
    const auto data = read(root.filePath("instances/Enabled/zml/jvmArgs.json"));
    QVERIFY(data.contains("-Dname=A B") && data.contains("-XX:+UseG1GC") && !data.contains("-Xmx"));
    for (const auto bad : {"OverrideMemory=true\nMinMemAlloc=-1", "OverrideJavaArgs=true\nJvmArgs=--add-opens",
                           "OverrideJavaArgs=true\nJvmArgs=-Dname='missing", "OverrideJavaArgs=true\nJvmArgs=-Dpassword=hidden"}) {
      QVERIFY(put(config, bad));
      QVERIFY(!previewImport(root, profile.path(), "Invalid"));
    }
  }

  void migration() {
    const QDir profile(temp->filePath("Prism"));
    QVERIFY(put(
        profile.filePath("mmc-pack.json"),
        R"({"formatVersion":1,"components":[{"uid":"net.minecraft","version":"1.20.1"},{"uid":"org.lwjgl3"},{"uid":"net.minecraftforge","version":"1.20.1-47.2.0"}]})"));
    QVERIFY(put(profile.filePath("instance.cfg"), "PreLaunchCommand=not-inherited"));
    QVERIFY(put(profile.filePath(".minecraft/mods/a.jar.disabled"), "jar"));
    QVERIFY(put(profile.filePath(".minecraft/mods/demo.jar"), "content"));
    QVERIFY(put(profile.filePath(".minecraft/saves/old/level.dat"), "save"));
    QVERIFY(put(profile.filePath(".minecraft/zml/config.json"), "ignored"));
    const auto import = previewImport(root, profile.path(), "迁移");
    CHECK_OK(import);
    QVERIFY(!import->createsVersion());
    QCOMPARE(import->versions().value("forgeVersion").toString(), "47.2.0");
    CHECK_OK(restore(*import));
    QCOMPARE(read(root.filePath("instances/迁移/zml/disabled-mods/a.jar")), "jar");
    QVERIFY(linked(library, root.filePath("instances/迁移/mods/demo.jar")));
    QVERIFY(!linked(library, profile.filePath(".minecraft/mods/demo.jar")));
    QCOMPARE(read(root.filePath("instances/迁移/saves/old/level.dat")), "save");
    QVERIFY(!root.exists("instances/迁移/instance.cfg"));
    QVERIFY(put(profile.filePath("mmc-pack.json"),
                R"({"formatVersion":1,"components":[{"uid":"net.minecraft","version":"1.21"}]})"));
    CHECK_OK(previewImport(root, profile.path(), "原版"));
    QVERIFY(put(
        profile.filePath("mmc-pack.json"),
        R"({"formatVersion":1,"components":[{"uid":"net.minecraft","version":"1.21"},{"uid":"org.quiltmc.quilt-loader","version":"0.25.0"}]})"));
    const auto quilt = previewImport(root, profile.path(), "Quilt");
    CHECK_OK(quilt);
    QCOMPARE(quilt->versions().value("quiltVersion").toString(), "0.25.0");
    QVERIFY(put(profile.filePath("patches/unknown.json"), "{}"));
    QVERIFY(!previewImport(root, profile.path(), "补丁"));
    QVERIFY(QFile::remove(profile.filePath("patches/unknown.json")));
    QVERIFY(put(
        profile.filePath("mmc-pack.json"),
        R"({"formatVersion":1,"components":[{"uid":"net.minecraft","version":"1.21"},{"uid":"net.fabricmc.fabric-loader","version":"1"},{"uid":"net.minecraftforge","version":"2"}]})"));
    QVERIFY(!previewImport(root, profile.path(), "冲突"));
  }

  void importFormats() {
    const auto path = temp->filePath("pack.zip");
    for (const QByteArray name : {"manifest.json", "modrinth.index.json"}) {
      QVERIFY(zip(path, {{name, "{}"}}));
      QVERIFY(!isInstanceImport(path).value_or(true));
      QVERIFY(zip(path, {{name, "{}"}, {"Instance/mmc-pack.json", "{}"}}));
      QVERIFY(!isInstanceImport(path));
    }
    QVERIFY(zip(path, {{"other.json", "{}"}}));
    QVERIFY(!isInstanceImport(path));
    QVERIFY(zip(path, {{"mmc-pack.json", "{}"}}));
    QVERIFY(isInstanceImport(path).value_or(false));
  }

  void prismZip() {
    const auto archive = temp->filePath("Prism.zip");
    CHECK_OK(writeArchive(game, archive, ArchiveKind::Prism));
    const auto roundTrip = previewImport(root, archive, "PrismClone");
    CHECK_OK(roundTrip);
    QVERIFY(roundTrip->format().contains("Prism"));
    QCOMPARE(roundTrip->versions().value("fabricVersion").toString(), "0.16.0");
    QVERIFY(!roundTrip->added().contains("saves/家/level.dat"));
    QVERIFY(!roundTrip->added().contains("screenshots/图.png"));
    QVERIFY(roundTrip->added().contains("zml/disabled-mods/demo.jar"));
    CHECK_OK(restore(*roundTrip));
    QVERIFY(linked(library, root.filePath("instances/PrismClone/zml/disabled-mods/demo.jar")));
    QVERIFY(!previewRestore(game, archive));
    const auto nested = temp->filePath("MultiMC.zip");
    const QByteArray manifest =
        R"({"formatVersion":1,"components":[{"uid":"net.minecraft","version":"1.20.1"},{"uid":"net.neoforged","version":"20.1.0"}]})";
    QVERIFY(zip(nested, {{"Profile/minecraft/saves/map/level.dat", "ok"},
                         {"Profile/minecraft/launcher_accounts.json", "ignored"},
                         {"Profile/instance.cfg", "OverrideMemory=true\nMaxMemAlloc=4096\nPreLaunchCommand=ignored"},
                         {"Profile/mmc-pack.json", manifest},
                         {"Profile/minecraft/zml/disabled-mods/ignored.jar", "ignored"},
                         {"Profile/minecraft/mods/m.jar.disabled", "ok"}}));
    const auto other = previewImport(root, nested, "MultiMC");
    CHECK_OK(other);
    QCOMPARE(other->versions().value("neoforgeVersion").toString(), "20.1.0");
    QCOMPARE(other->added().size(), 4);
    QVERIFY(other->added().contains("zml/jvmArgs.json"));
    QVERIFY(other->added().contains("saves/map/level.dat"));
    QVERIFY(other->added().contains("zml/disabled-mods/m.jar"));
    QVERIFY(zip(nested, {{"mmc-pack.json", manifest}, {"patches/custom.json", "{}"}}));
    QVERIFY(!previewImport(root, nested, "patched"));
    QVERIFY(zip(nested, {{"mmc-pack.json", manifest}, {"other/mmc-pack.json", manifest}}));
    QVERIFY(!previewImport(root, nested, "ambiguous"));
    QVERIFY(
        zip(nested,
            {{"mmc-pack.json", manifest}, {"minecraft/mods/a.jar", "a"}, {".minecraft/mods/b.jar", "b"}}));
    QVERIFY(!previewImport(root, nested, "two-roots"));
    QVERIFY(zip(nested, {{"mmc-pack.json", manifest}, {".minecraft/../escape", "unsafe"}}));
    QVERIFY(!previewImport(root, nested, "unsafe"));
  }

  void disabledWorldBackup() {
    const auto level = path("saves/家/level.dat");
    const auto id = regularFileIdentity(QFileInfo(level).filesystemFilePath());
    QVERIFY(id);
    QVERIFY(!backupDisabledWorld(game, "../家", true, *id));
    QVERIFY(!backupDisabledWorld(game, "家", true, FileIdentity{}));
    const auto first = backupDisabledWorld(game, "家", true, *id);
    CHECK_OK(first);
    QVERIFY(QDateTime::fromString(first->sliced(2), "yyyy-MM-dd_HH-mm-ss").isValid());
    const QDir disabled(path("zml/disabled-resources/saves"));
    const QDir copy(disabled.filePath(*first));
    QVERIFY(!game.exists("saves/" + *first));
    QVERIFY(!copy.exists("session.lock"));
    QCOMPARE(read(copy.filePath("region/r.0.0.mca")), "region");
    QVERIFY(!linked(level, copy.filePath("level.dat")));
    QVERIFY(put(copy.filePath("level.dat"), "changed"));
    QCOMPARE(read(level), "world");
    const auto next = backupDisabledWorld(game, "家", true, *id);
    CHECK_OK(next);
    QVERIFY(*first != *next);
    QCOMPARE(read(copy.filePath("level.dat")), "changed");
    const auto copyId = regularFileIdentity(QFileInfo(copy, "level.dat").filesystemFilePath());
    QVERIFY(copyId);
    const auto third = backupDisabledWorld(game, *first, false, *copyId);
    CHECK_OK(third);
    QCOMPARE(read(disabled.filePath(*third + "/level.dat")), "changed");
    QCOMPARE(disabled.entryList(QDir::Dirs | QDir::NoDotAndDotDot).size(), 3);
  }

  void worldOperations() {
    const auto listed = worlds(game);
    CHECK_OK(listed);
    QCOMPARE(listed->size(), 1);
    QCOMPARE(listed->front().name, "家");
    QCOMPARE(listed->front().bytes, 11);
    const auto copy = previewWorldRestore(game, "副本", path("saves/家"));
    CHECK_OK(copy);
    CHECK_OK(restore(*copy));
    QVERIFY(!linked(path("saves/家/level.dat"), path("saves/副本/level.dat")));
    QVERIFY(!game.exists("saves/副本/session.lock"));
    QVERIFY(!renameWorld(game, "副本", "家"));
    CHECK_OK(renameWorld(game, "副本", "收藏"));
    const auto zipPath = temp->filePath("世界.zip");
    CHECK_OK(exportWorld(game, "收藏", zipPath));
    const auto worldPlan = previewWorldRestore(game, "导入", zipPath);
    CHECK_OK(worldPlan);
    CHECK_OK(restore(*worldPlan));
    QCOMPARE(read(path("saves/导入/region/r.0.0.mca")), "region");
    const auto checkpoint = createWorldSnapshot(game, "收藏", "建造前");
    CHECK_OK(checkpoint);
    QVERIFY(!previewRestore(game, *checkpoint));
    QVERIFY(put(path("saves/收藏/level.dat"), "new save"));
    const auto restoreWorld = previewWorldRestore(game, "收藏", *checkpoint);
    CHECK_OK(restoreWorld);
    const auto before = restore(*restoreWorld);
    CHECK_OK(before);
    QVERIFY(!before->isEmpty());
    QCOMPARE(read(path("saves/收藏/level.dat")), "world");
    const auto undo = previewWorldRestore(game, "收藏", *before);
    CHECK_OK(undo);
    CHECK_OK(restore(*undo));
    QCOMPARE(read(path("saves/收藏/level.dat")), "new save");
    const auto archived = archiveWorld(game, "收藏");
    CHECK_OK(archived);
    QVERIFY(!game.exists("saves/收藏"));
    const auto bringBack = previewWorldRestore(game, "收藏", *archived);
    CHECK_OK(bringBack);
    CHECK_OK(restore(*bringBack));
    QCOMPARE(read(path("saves/收藏/level.dat")), "new save");
    QVERIFY(put(path("saves/收藏/credentials.json"), "ignored"));
    QVERIFY(!archiveWorld(game, "收藏"));
    QVERIFY(game.exists("saves/收藏/credentials.json"));
    const auto nested = temp->filePath("wrapper.zip");
    QVERIFY(zip(nested, {{"World/level.dat", "s"},
                         {"World/region/0.mca", "r"},
                         {"World/session.lock", "stale"},
                         {"World/mod/credentials.json", "ignored"}}));
    const auto wrapped = previewWorldRestore(game, "包装", nested);
    CHECK_OK(wrapped);
    QCOMPARE(wrapped->added().size(), 2);
    CHECK_OK(restore(*wrapped));
    QCOMPARE(read(path("saves/包装/level.dat")), "s");
    QVERIFY(!game.exists("saves/包装/session.lock"));
    QVERIFY(!game.exists("saves/包装/mod/credentials.json"));
  }

  void unavailableWorld() {
    QVERIFY(put(path("saves/Damaged/level.dat"), {}));
    const auto entries = worlds(game);
    CHECK_OK(entries);
    QCOMPARE(entries->size(), 2);
    for (const auto &world : *entries)
      QCOMPARE(world.error.isEmpty(), world.name == "家");
    QVERIFY(!createWorldSnapshot(game, "Damaged", "bad"));
    CHECK_OK(createWorldSnapshot(game, "家", "other"));
    InstanceLifecycleDialog dialog(root, game);
    dialog.show();
    dialog.findChild<QTabWidget *>("lifecycleTabs")->setCurrentIndex(2);
    auto *list = dialog.findChild<QTreeWidget *>("lifecycleWorlds");
    QTRY_COMPARE(list->topLevelItemCount(), 2);
    QVERIFY(list->findItems("Damaged", Qt::MatchExactly).first()->isDisabled());
    QVERIFY(!list->findItems("家", Qt::MatchExactly).first()->isDisabled());
  }

  void damagedArchivesAndLinks() {
    const auto broken = temp->filePath("broken.zip");
    for (const auto &path : {"../outside", "/tmp/name", "dir/../outside", "C:/outside", "dir//map", ".//bad",
                             "world/CON", "map.", "map:meta", "level.DAT"}) {
      QVERIFY(zip(broken, {{"level.dat", "example"}, {path, "bad"}}));
      QVERIFY2(!previewWorldRestore(game, "unsafe", broken), path);
    }
    QVERIFY(zip(broken, {{"level.dat", "example"}, {"file", "SYMLINK"}}));
    QVERIFY(!previewWorldRestore(game, "unsafe", broken));
    QVERIFY(zip(broken, {{"level.dat", "example"}, {"foo", "data"}, {"foo/file", "duplicate"}}));
    QVERIFY(!previewWorldRestore(game, "unsafe", broken));
    QVERIFY(zip(broken, {{"zml-instance.json", "{}"}, {"game/zml/config.json", "bad"}}));
    QVERIFY(!previewImport(root, broken, "malformed"));
    QVERIFY(zip(
        broken,
        {{"zml-instance.json",
          R"({"format":"zml-instance","version":1,"instance":"old","created":"2025-01-01T12:00:00.000Z","kind":"backup","versions":{"minecraftVersion":"1.20.1"},"files":[{"path":"mods/file.jar","size":3,"sha256":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"}]})"},
         {"game/mods/file.jar", "bad"}}));
    QVERIFY(!previewImport(root, broken, "bad-hash"));
    QVERIFY(!game.exists("saves/unsafe"));
    QVERIFY(!root.exists("instances/malformed"));
    QVERIFY(!root.exists("outside"));
#ifdef Q_OS_LINUX
    QVERIFY(QFile::link(path("saves/家"), path("config/l")));
    QVERIFY(!previewCopy(game, "bad-link"));
    QVERIFY(!createSnapshot(game, "bad"));
    QVERIFY(QFile::remove(path("config/l")));
    QVERIFY(QFile::link(path("saves/家"), root.filePath("instances/dangling")));
    QVERIFY(!previewCopy(game, "dangling"));
    QVERIFY(root.mkpath("zml"));
    QVERIFY(QFile::link(path("saves"), root.filePath("zml/snapshots")));
    QVERIFY(!createSnapshot(game, "redirect"));
#endif
  }

  void versionProtection() {
    // 独立实例根目录中的同名文件是普通数据，只有版本实例才具有受保护的客户端。
    QVERIFY(put(path("原档.json"), R"({"external":true})"));
    const auto independent = createSnapshot(game, "独立实例");
    CHECK_OK(independent);
    QVERIFY(QFile::remove(path("原档.json")));
    const auto restoreData = previewRestore(game, *independent);
    CHECK_OK(restoreData);
    CHECK_OK(restore(*restoreData));
    QCOMPARE(read(path("原档.json")), R"({"external":true})");
    const QDir version(root.filePath("versions/private"));
    QVERIFY(put(version.filePath("private.json"), R"({"id":"private","inheritsFrom":"1.20.2"})"));
    QVERIFY(put(version.filePath("private.jar"), "custom"));
    QVERIFY(put(version.filePath("options.txt"), "one"));
    const auto original = createSnapshot(version, "version");
    CHECK_OK(original);
    QVERIFY(put(version.filePath("options.txt"), "two"));
    const auto plan = previewRestore(version, *original);
    CHECK_OK(plan);
    CHECK_OK(restore(*plan));
    QCOMPARE(read(version.filePath("options.txt")), "one");
    QCOMPARE(read(version.filePath("private.jar")), "custom");
    QVERIFY(!version.exists("zml/config.json"));
    QVERIFY(put(version.filePath("zml/version.json"), R"({"minecraftVersion":"1.21"})"));
    QVERIFY(!previewRestore(version, *original));
    QVERIFY(put(version.filePath("zml/version.json"), R"({"managed":true,"minecraftVersion":"1.21"})"));
    QVERIFY(!createSnapshot(version, "managed"));
    const QDir named(root.filePath("versions/[Managed]my-version"));
    QVERIFY(put(named.filePath("[Managed]my-version.json"), R"({"id":"1.21"})"));
    QVERIFY(put(named.filePath("zml/version.json"), R"({"managed":false,"minecraftVersion":"1.21"})"));
    CHECK_OK(createSnapshot(named, "普通版本实例"));
    const QDir child(root.filePath("versions/child"));
    QVERIFY(put(child.filePath("child.json"), R"({"id":"child","inheritsFrom":"[Managed]my-version"})"));
    const auto inherited = previewCopy(child, "base");
    CHECK_OK(inherited);
    QCOMPARE(inherited->versions().value("minecraftVersion").toString(), "1.21");
    QVERIFY(put(named.filePath("[Managed]my-version.json"), R"({"id":"1.21","type":"release"})"));
    QVERIFY(!restore(*inherited));
    QVERIFY(put(named.filePath("[Managed]my-version.json"), R"({"id":"1.21","inheritsFrom":"child"})"));
    QVERIFY(!previewCopy(child, "cycle"));
    QVERIFY(put(child.filePath("child.json"), R"({"id":"child","inheritsFrom":"../outside"})"));
    QVERIFY(!previewCopy(child, "escape"));
  }

  void rollbackNewDirectories() {
#ifdef Q_OS_LINUX
    const auto nested = path("config/a/new/first.txt");
    const auto last = path("config/z/second.txt");
    QVERIFY(put(nested, "one"));
    QVERIFY(put(last, "two"));
    const auto full = createSnapshot(game, "directory-test");
    CHECK_OK(full);
    QVERIFY(QFile::remove(nested));
    QVERIFY(QDir().rmdir(path("config/a/new")));
    QVERIFY(QDir().rmdir(path("config/a")));
    QVERIFY(QFile::remove(last));
    const auto plan = previewRestore(game, *full);
    CHECK_OK(plan);
    const auto dir = path("config/z");
    const auto permissions = QFile::permissions(dir);
    const auto reset = qScopeGuard([&] { QFile::setPermissions(dir, permissions); });
    QVERIFY(QFile::setPermissions(dir, QFile::ReadOwner | QFile::ExeOwner));
    if (QFileInfo(dir).isWritable())
      QSKIP("Current account can write read-only directories");
    const auto result = restore(*plan);
    QVERIFY(!result);
    QVERIFY2(result.error().contains("已放回"), qPrintable(result.error()));
    QVERIFY(!game.exists("config/a"));
    QVERIFY(game.exists("config/z"));
    QVERIFY(!QFileInfo::exists(last));
    QCOMPARE(read(path("config/settings.toml")), "language=zh");
#else
    QSKIP("Linux directory permissions fixture");
#endif
  }

  void rollbackOnWriteError_data() {
    QTest::addColumn<bool>("configuration");
    QTest::newRow("full") << false;
    QTest::newRow("configuration") << true;
  }

  void rollbackOnWriteError() {
#ifdef Q_OS_LINUX
    QFETCH(bool, configuration);
    const auto dir = path("config/sub");
    QVERIFY(put(path("config/sub/z.txt"), "a"));
    const auto baseline =
        configuration ? createConfigurationVersion(game, "baseline") : createSnapshot(game, "baseline");
    CHECK_OK(baseline);
    QVERIFY(put(path("config/settings.toml"), "first"));
    QVERIFY(put(path("config/sub/z.txt"), "second"));
    const auto plan = previewRestore(game, *baseline);
    CHECK_OK(plan);
    const auto permissions = QFile::permissions(dir);
    const auto reset = qScopeGuard([&] { QFile::setPermissions(dir, permissions); });
    QVERIFY(QFile::setPermissions(dir, QFile::ReadOwner | QFile::ExeOwner));
    if (QFileInfo(dir).isWritable())
      QSKIP("Current account can write read-only directories");
    const auto result = restore(*plan);
    QVERIFY(!result);
    QVERIFY2(result.error().contains("已放回"), qPrintable(result.error()));
    QCOMPARE(read(path("config/settings.toml")), "first");
    QCOMPARE(read(path("config/sub/z.txt")), "second");
    QCOMPARE((configuration ? configurationVersions(game) : snapshots(game))->size(), 2);
#else
    QSKIP("Linux directory permissions fixture");
#endif
  }
};

QTEST_MAIN(LifecycleTest)
#include "LifecycleTest.moc"
