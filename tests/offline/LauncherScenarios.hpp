#pragma once
#include "Automation/InstanceAutomation.hpp"
#include "CloudStorage/StorageManager.hpp"
#include "Gui/ChatPage.hpp"
#include "Gui/CurseForgeSettings.hpp"
#include "Gui/DownloadCenterWidget.hpp"
#include "Gui/InstanceAutomationDialog.hpp"
#include "Gui/LauncherPages.hpp"
#include "Gui/PackExportDialog.hpp"
#include "Gui/PackMigrationDialog.hpp"
#include "Gui/SettingsPage.hpp"
#include "InstallVersion/PackImport.hpp"
#include "Update/LauncherUpdater.hpp"
#include "../curseforge-updates/Scene.hpp"
#include "../player-services/TestHttpServer.hpp"
#include <QAction>
#include <QCheckBox>
#include <QDialog>
#include <QLabel>
#include <QLineEdit>
#include <QLockFile>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProgressDialog>
#include <QScrollArea>
#include <QSpinBox>
#include <QTableView>
#include <QTabWidget>
#include <QTextEdit>
#include <QTreeWidget>

// 使用 OfflineTest 的临时 Java 包和本机认证桩。只替换网络传输，窗口、注册、工具和锁使用生产代码。
namespace launcher_test {
namespace au = zml::automation;
namespace lc = zml::lifecycle;
namespace st = zml::storage;

class Downloads final : public DownloadManager {
public:
    using State = DownloadTask::State;
    QStringList attempts;
    QMap<QString, QByteArray> payloads;
    int maxConcurrent = 4;
    int concurrency() const override { return maxConcurrent; }
    bool setConcurrency(int value) override {
        if (value < 1 || value > DownloadManager::maxConcurrency) return false;
        if (maxConcurrent != value) {
            maxConcurrent = value;
            emit concurrencyChanged(maxConcurrent);
        }
        return true;
    }
    DownloadTaskPtr download(QStringList urls, QString path, QString name) override {
        attempts << urls.value(0);
        auto task = DownloadTaskPtr::create(urls, path, name);
        updateTask(task, State::Active, 1, 10);
        if (payloads.contains(urls.first())) {
            QTimer::singleShot(10, this, [this, task, payload = payloads.value(urls.first())] {
                if (task->isTerminal()) return;
                if (write(QDir(task->directory()).filePath(task->fileName()), payload))
                    updateTask(task, State::Complete, payload.size(), payload.size());
                else updateTask(task, State::Failed, 0, 0, "temporary file failed");
            });
        }
        return task;
    }
    void refreshTask(const DownloadTaskPtr &) override {}
    bool supports(Action action) const override { return action != Action::Retry; }
    bool perform(const DownloadTaskPtr &task, Action action) override {
        updateTask(task, action == Action::Cancel ? State::Removed :
                         action == Action::Pause ? State::Paused : State::Active, 1, 10);
        return true;
    }
};

// 唯一顶层窗口按 main.cpp 中的所有权顺序销毁，通过主窗口的页面注册表切换页面。
struct Scenario {
    AppContext &context;
    DotMinecraft &root;
    QJsonObject metadata;
    QString java;
    QDir game;
    Downloads downloads;
    GameInstaller installer;
    QTemporaryDir preview;
    TabManager tabs;
    std::unique_ptr<MainWindow> window;
    HomePage *home = nullptr;
    InstanceManagementPage *manage = nullptr;
    QTabWidget *localResources = nullptr;
    DownloadCenterWidget *center = nullptr;
    ResourceDownloadPage *resources = nullptr;
    SettingsPage *settingsPage = nullptr;
    QTabBar *bar = nullptr;

    Scenario(AppContext &context, DotMinecraft &root, QJsonObject metadata, const QString &java)
        : context(context), root(root), metadata(std::move(metadata)), java(java),
          game(root.dotMinecraftDirectory.filePath("instances/Solo")), installer(downloads, nullptr, false) {
        context.settings.scanJavaOnStartup = false;
        context.settings.checkLauncherUpdates = false;
        context.settings.autoInstallJava = false;
        context.settings.autoUpdateJava = false;
        installer.completedManifests.set();
        installer.release = {{"1.20.4", "release", {}, {}, {}}, {"1.21.1", "release", {}, {}, {}}};
    }

    bool seed(bool wait = false) {
        const auto jar = read(root.dotMinecraftDirectory.filePath("versions/base/base.jar"));
        if (jar.isEmpty()) return false;
        for (const auto &id : QStringList{"1.20.4", "1.21.1"}) {
            const QDir dir(root.dotMinecraftDirectory.filePath("versions/[Managed]" + id));
            auto doc = metadata;
            doc["id"] = id;
            if (wait) {
                auto args = doc["arguments"].toObject();
                auto values = args["game"].toArray();
                values[values.size() - 1] = "wait";
                args["game"] = values;
                doc["arguments"] = args;
            }
            if (!write(dir.filePath(dir.dirName() + ".json"), QJsonDocument(doc).toJson()) ||
                !write(dir.filePath(dir.dirName() + ".jar"), jar) ||
                !write(dir.filePath("zml/version.json"), QJsonDocument(QJsonObject{
                    {"managed", true}, {"minecraftVersion", id}}).toJson())) return false;
        }
        for (const auto &id : QStringList{"Solo", "Other"}) {
            const QDir dir(root.dotMinecraftDirectory.filePath("instances/" + id));
            if (!write(dir.filePath("zml/config.json"), QJsonDocument(QJsonObject{
                {"minecraftVersion", "1.20.4"}, {"selectedJvm", java}}).toJson())) return false;
        }
        if (!write(game.filePath("saves/World/level.dat"), "my-world") ||
            !write(game.filePath("config/visual.toml"), "distance=8")) return false;
        context.initializeInstances(root);
        if (!root.selectInstance("Solo")) return false;
        context.minecraftDirs = {root};
        return context.saveGameDirectories().has_value();
    }

    bool open() {
        home = registerLauncherPages(tabs, context, downloads, installer);
        window = std::make_unique<MainWindow>(tabs);
        window->resize(1280, 820);
        window->show();
        if (!QTest::qWaitForWindowExposed(window.get())) return false;
        manage = window->findChild<InstanceManagementPage *>();
        localResources = window->findChild<QTabWidget *>("resourceManagementTabs");
        center = window->findChild<DownloadCenterWidget *>();
        resources = window->findChild<ResourceDownloadPage *>();
        settingsPage = window->findChild<SettingsPage *>("settingsPage");
        bar = window->findChild<QTabBar *>("launcherTabs");
        return manage && localResources && center && resources && settingsPage && bar && home->isVisible() &&
               window->findChild<ChatPage *>() && downloads.attempts.isEmpty();
    }

    bool visit(QWidget *widget) {
        const auto i = int(tabs.tabContents.indexOf(widget));
        if (i < 0) return false;
        tabs.selectTab(widget);
        return bar->currentIndex() == i && widget->isVisible();
    }

    bool openTool(const char *name) {
        auto *sections = manage->findChild<QTabWidget *>("managementTabs");
        auto *page = sections->findChild<QScrollArea *>(name);
        if (!page || !sections->isTabEnabled(sections->indexOf(page))) return false;
        sections->setCurrentWidget(page);
        return page->isVisible() && page->widget() && !page->widget()->isWindow();
    }

    static bool select(QWidget *page, const QString &name) {
        auto *tree = page->window()->findChild<QTreeWidget *>("instanceTree");
        if (!tree) return false;
        tree->expandAll();
        QTreeWidgetItemIterator item(tree);
        while (*item && (*item)->data(0, Qt::UserRole).toString() != name) ++item;
        if (!*item) return false;
        tree->setCurrentItem(*item);
        tree->scrollToItem(*item);
        QTest::keyClick(tree, Qt::Key_Return);
        return true;
    }

    static bool capture(QWidget *view, const QString &file) {
        const auto path = qEnvironmentVariable("ZML_INTEGRATION_SCREENSHOTS");
        return path.isEmpty() || (view && view->isVisible() && QDir().mkpath(path) &&
               view->grab().save(QDir(path).filePath(file + ".png")));
    }

    static QPushButton *button(QObject *page, const char *name) {
        auto *b = page->findChild<QPushButton *>(name);
        if (!b) qFatal("Missing production button %s", name);
        return b;
    }

    static void answer(QObject *parent, const char *name, QMessageBox::StandardButton choice) {
        QTimer::singleShot(5, parent, [parent, name, choice] {
            if (auto *box = parent->findChild<QMessageBox *>(name)) {
                if (auto *control = box->button(choice)) control->click();
                else box->reject();
            }
        });
    }

    static void confirm(QObject *parent, const char *name) {
        QTimer::singleShot(5, parent, [parent, name] {
            if (auto *b = parent->findChild<QPushButton *>(name)) b->click();
        });
    }

    void instances() {
        QVERIFY(seed());
        QVERIFY(open());
        QVERIFY(visit(manage));
        QVERIFY(select(manage, "Solo"));
        auto *tree = window->findChild<InstanceTreeWidget *>();
        auto *name = manage->findChild<QLineEdit *>("managementInstanceName");
        auto *versions = window->findChild<QComboBox *>("versionSelector");
        const auto operation = [this] { return window->findChild<QDialog *>("instanceOperationsDialog"); };
        auto *rename = tree->findChild<QAction *>("renameInstanceAction");
        QVERIFY(rename && versions && name);
        QVERIFY(capture(window.get(), "instances"));
        QSignalSpy changed(manage, &InstanceManagementPage::instancesChanged);
        rename->trigger();
        rename->trigger();
        QPointer<QDialog> dialog(operation());
        QVERIFY(dialog && dialog->isVisible());
        QCOMPARE(tree->findChildren<QDialog *>("instanceOperationsDialog").size(), 1);
        dialog->findChild<QLineEdit *>("instanceOperationName")->setText("Renamed");
        button(dialog, "previewInstanceOperation")->click();
        QTRY_VERIFY(button(dialog, "confirmInstanceOperation")->isEnabled());
        button(dialog, "confirmInstanceOperation")->click();
        QTRY_VERIFY(!dialog);
        QCOMPARE(changed.size(), 1);
        QCOMPARE(name->text(), "Renamed");
        QVERIFY(!game.exists());
        QVERIFY(versions->findData("Renamed") >= 0 && versions->findData("Solo") < 0);
        const QDir moved(root.dotMinecraftDirectory.filePath("instances/Renamed"));
        QCOMPARE(read(moved.filePath("saves/World/level.dat")), "my-world");
        QVERIFY(resources->selectInstance(moved.absolutePath()));
        QVERIFY(!resources->selectInstance(game.absolutePath()));
        QVERIFY(select(manage, "Renamed"));
        const auto policy = manage->automation().policy(moved);
        QVERIFY(policy && policy->sync == au::SyncMode::Off);
        const auto dependency = std::ranges::find_if(root.versions, [](const Version &v) {
            return v.canUseForIndependentInstance() && v.spec.minecraftVersion == "1.20.4";
        });
        QVERIFY(dependency != root.versions.end());
        QVERIFY(!root.storeInstance("Solo", dependency->spec, false, *dependency, false));
        QVERIFY(!game.exists());
        auto beforeVersionChange = *policy;
        beforeVersionChange.beforeUpdate = true;
        QVERIFY(manage->automation().savePolicy(moved, beforeVersionChange));
        auto *version = manage->findChild<QComboBox *>("managementMinecraftVersion");
        auto *save = button(manage, "applyInstanceManagement");
        QVERIFY(version->findData("1.21.1") >= 0);
        version->setCurrentIndex(version->findData("1.21.1"));
        save->click();
        QVERIFY(!save->isEnabled());
        save->click();
        QTRY_VERIFY_WITH_TIMEOUT(save->isEnabled(), 12000);
        QCOMPARE(changed.size(), 2);
        QCOMPARE(QJsonDocument::fromJson(read(moved.filePath("zml/config.json"))).object()
                     .value("minecraftVersion").toString(), "1.21.1");
        const auto versionsBeforeWrite = lc::configurationVersions(moved);
        QVERIFY(versionsBeforeWrite && versionsBeforeWrite->size() == 1);
        const auto rollback = lc::previewRestore(moved, versionsBeforeWrite->first().path);
        QVERIFY(rollback && rollback->configurationOnly() && !rollback->changed().isEmpty());
        QCOMPARE(read(moved.filePath("saves/World/level.dat")), "my-world");
        QVERIFY(select(manage, "Renamed"));
        auto *remove = window->findChild<QAction *>("deleteInstanceAction");
        QVERIFY(remove && remove->isEnabled());
        remove->trigger();
        dialog = operation();
        QVERIFY(dialog);
        QTRY_VERIFY(button(dialog, "confirmInstanceOperation")->isEnabled());
        QVERIFY(capture(dialog, "delete-instance"));
        button(dialog, "confirmInstanceOperation")->click();
        QTRY_VERIFY(!dialog);
        QCOMPARE(changed.size(), 3);
        QVERIFY(!moved.exists());
        QVERIFY(!QFileInfo::exists(versionsBeforeWrite->first().path));
        QVERIFY(!root.dotMinecraftDirectory.exists("zml/instance-trash"));
        QVERIFY(versions->findData("Renamed") < 0 && versions->findData("Other") >= 0);
        QVERIFY(!resources->selectInstance(moved.absolutePath()));
        QCOMPARE(downloads.attempts.size(), 0);
    }

    void storage() {
        QVERIFY(seed());
        const auto full = lc::createSnapshot(game, "protected");
        if (!full) QFAIL(qPrintable(full.error()));
        const auto orphan = [](const QDir &root, const QByteArray &payload) {
            const auto hash = QString::fromLatin1(QCryptographicHash::hash(payload, QCryptographicHash::Sha256).toHex());
            return root.filePath("zml/snapshots/objects/" + hash.left(2) + '/' + hash);
        };
        const auto unused = orphan(root.dotMinecraftDirectory, "unused");
        QVERIFY(write(unused, "unused"));
        const auto other = DotMinecraft::create(QDir(preview.filePath("second")), context);
        context.minecraftDirs.append(other);
        QVERIFY(context.saveGameDirectories());
        const auto foreign = orphan(other.dotMinecraftDirectory, "second");
        QVERIFY(write(foreign, "second"));
        QVERIFY(open());
        QVERIFY(visit(settingsPage));
        QVERIFY(settingsPage->selectPage("storage"));
        auto *scan = button(settingsPage, "storageRefresh");
        auto *review = button(settingsPage, "storageReview");
        QTRY_VERIFY_WITH_TIMEOUT(scan->isEnabled(), 15000);
        auto *objects = settingsPage->findChild<QCheckBox *>("storageSelectSnapshots");
        QVERIFY(objects && objects->isEnabled());
        objects->setChecked(true);
        QVERIFY(review->isEnabled());
        review->click();
        auto *prompt = settingsPage->findChild<QMessageBox *>("storageConfirmation");
        QVERIFY(prompt && prompt->isVisible());
        prompt->button(QMessageBox::Cancel)->click();
        QTRY_VERIFY(!settingsPage->findChild<QMessageBox *>("storageConfirmation"));
        QTRY_VERIFY(review->isEnabled());
        QVERIFY(QFileInfo::exists(unused) && QFileInfo::exists(foreign));
        {
            const auto held = downloads.reserveStorageIfIdle();
            QVERIFY(held);
            QVERIFY(!downloads.reserveStorageIfIdle());
            QVERIFY(!downloads.downloadFor(DownloadTask::Category::Game, {"https://fixture.invalid/x"}, preview.path(), "x"));
            QVERIFY(downloads.attempts.isEmpty());
        }
        QSignalSpy reloaded(manage, &InstanceManagementPage::rootsRefreshed);
        auto *clear = button(settingsPage, "storageDiscard");
        // 确认期间登记的下载使预览失效，暂停后仍需拒绝工作线程的回收申请。
        review->click();
        QPointer<QMessageBox> confirmation(settingsPage->findChild<QMessageBox *>("storageConfirmation"));
        QVERIFY(confirmation && confirmation->isVisible());
        const auto task = downloads.downloadFor(DownloadTask::Category::Game,
            {"https://fixture.invalid/paused"}, preview.path(), "paused");
        QVERIFY(task && downloads.pauseTask(task));
        QTRY_VERIFY(!confirmation);
        const auto reserve = downloads.storageReserver();
        QVERIFY(!reserve() && !review->isEnabled() && reloaded.isEmpty());
        QVERIFY(QFileInfo::exists(unused) && QFileInfo::exists(foreign));
        QVERIFY(downloads.cancelTask(task));
        clear->click();
        scan->click();
        QTRY_VERIFY_WITH_TIMEOUT(objects->isEnabled(), 15000);
        objects->setChecked(true);

        // 离线根可能只出现在磁盘配置里。确认时必须重新核对，不能删除旧预览中的对象。
        review->click();
        confirmation = settingsPage->findChild<QMessageBox *>("storageConfirmation");
        QVERIFY(confirmation && confirmation->isVisible());
        const auto config = read(context.dotMinecraftConfig);
        auto entries = QJsonDocument::fromJson(config).array();
        entries.append(QJsonObject{{"path", preview.filePath("unmounted")}});
        QVERIFY(write(context.dotMinecraftConfig, QJsonDocument(entries).toJson()));
        button(confirmation, "storageConfirmDelete")->click();
        QTRY_VERIFY(!confirmation);
        QVERIFY(!review->isEnabled() && reloaded.isEmpty());
        QVERIFY(QFileInfo::exists(unused) && QFileInfo::exists(foreign));
        QVERIFY(write(context.dotMinecraftConfig, config));
        clear->click();
        scan->click();
        QTRY_VERIFY_WITH_TIMEOUT(objects->isEnabled(), 15000);
        objects->setChecked(true);
        QVERIFY(review->isEnabled());
        confirm(settingsPage, "storageConfirmDelete");
        review->click();
        QTRY_COMPARE_WITH_TIMEOUT(reloaded.size(), 1, 15000);
        QVERIFY(!QFileInfo::exists(unused) && !QFileInfo::exists(foreign));
        QVERIFY(lc::previewRestore(game, *full));
        QCOMPARE(read(game.filePath("saves/World/level.dat")), "my-world");
        QVERIFY(resources->selectInstance(game.absolutePath()));
    }

    void downloadsPage() {
        QVERIFY(seed());
        QVERIFY(open());
        QVERIFY(visit(center));
        QCOMPARE(bar->tabText(bar->currentIndex()), "下载中心");
        QCOMPARE(center->list()->taskCount(), 0);
        QSignalSpy failed(&installer, &GameInstaller::manifestFetchFailed);
        installer.fetchVanillaManifest();
        QTRY_COMPARE(center->list()->taskCount(), 1);
        const auto first = downloads.tasks().first();
        QCOMPARE(first->category(), DownloadTask::Category::Manifest);
        QVERIFY(first->id() && center->list()->widgetForTask(first));
        button(center, "downloadPauseAll")->click();
        QTRY_COMPARE(first->state(), DownloadTask::State::Paused);
        QVERIFY(visit(home));
        QVERIFY(visit(center));
        QCOMPARE(downloads.tasks().first(), first);
        QVERIFY(capture(window.get(), "downloads"));
        button(center, "downloadResumeAll")->click();
        QTRY_COMPARE(first->state(), DownloadTask::State::Active);
        button(center, "downloadCancelAll")->click();
        auto *box = center->findChild<QMessageBox *>("downloadCancelAllConfirmation");
        QVERIFY(box && box->isVisible());
        QCOMPARE(box->defaultButton(), box->button(QMessageBox::No));
        const auto late = downloads.downloadFor(DownloadTask::Category::Resource, {"https://fixture.invalid/b"}, preview.path(), "late.jar");
        QVERIFY(late && late->id() != first->id());
        box->button(QMessageBox::Yes)->click();
        QTRY_COMPARE(first->state(), DownloadTask::State::Removed);
        QCOMPARE(late->state(), DownloadTask::State::Active);
        QTRY_COMPARE(failed.size(), 1);
        button(center, "downloadClearFinished")->click();
        QCOMPARE(center->list()->taskCount(), 1);
        QVERIFY(center->list()->widgetForTask(late));
        QVERIFY(downloads.cancelTask(late));
        button(center, "downloadClearFinished")->click();
        QCOMPARE(center->list()->taskCount(), 0);
        auto reserved = downloads.reserveStorageIfIdle();
        QVERIFY(reserved);
        QVERIFY(!downloads.downloadFor(DownloadTask::Category::Resource, {"https://fixture.invalid/c"}, preview.path(), "denied.jar"));
        reserved.reset();
        QCOMPARE(downloads.attempts.size(), 2);
    }

    bool start(const QString &name, const QString &backend) {
        if (!visit(home) || !select(home, name)) return false;
        auto *modes = window->findChild<QComboBox *>("backendSelector");
        auto *profiles = window->findChild<QComboBox *>("onlineAccountSelector");
        auto *jvm = window->findChild<QComboBox *>("javaSelector");
        if (!modes || modes->findData(backend) < 0 || !profiles || !jvm || !profiles->count()) return false;
        profiles->setCurrentIndex(0);
        modes->setCurrentIndex(modes->findData(backend));
        jvm->setEditText(java);
        auto *launch = button(home, "launchGame");
        if (!QTest::qWaitFor([launch] { return launch->isEnabled(); }, 3000)) return false;
        QTest::mouseClick(launch, Qt::LeftButton);
        return true;
    }

    void automation() {
        QVERIFY(seed());
        auto &storage = context.storageAccounts();
        QTRY_COMPARE(storage.state(), st::StorageManager::State::Ready);
        st::StorageAccount account;
        account.provider = st::Provider::Local;
        account.name = "integration";
        account.rootDirectory = preview.filePath("private-cloud");
        QVERIFY(QDir().mkpath(account.rootDirectory));
        QVERIFY(storage.save(account));
        QTRY_COMPARE(storage.accounts().size(), 1);
        account = storage.accounts().first();
        const st::SyncBinding binding{account.uuid, QUuid::createUuid(), true, false, false, {}};
        QVERIFY(st::InstanceSync::bind(game, account, binding));
        const QDir remote(QDir(account.rootDirectory).filePath("zml-sync-v1-" + binding.channel.toString(QUuid::Id128)));
        QVERIFY(open());
        QVERIFY(visit(manage));
        auto &policies = manage->automation();
        auto &runs = home->runSessions();
        QVERIFY(!policies.hasApproval(game));
        QVERIFY(select(manage, "Solo"));
        auto *entry = button(manage, "openInstanceAutomation");
        entry->click();
        QPointer<InstanceAutomationDialog> policy(manage->findChild<InstanceAutomationDialog *>());
        QVERIFY(policy && policy->isVisible() && !entry->isEnabled());
        policy->findChild<QCheckBox *>("autoOnExit")->click();
        auto *mode = policy->findChild<QComboBox *>("autoSync");
        QCOMPARE(mode->currentData().toInt(), int(au::SyncMode::Off));
        QVERIFY(capture(policy, "automation"));
        mode->setCurrentIndex(mode->findData(int(au::SyncMode::Upload)));
        answer(policy, "automationConfirm", QMessageBox::No);
        button(policy, "autoSave")->click();
        QVERIFY(!policies.hasApproval(game));
        QVERIFY(policy && policy->isVisible());
        QVERIFY(!remote.exists());
        answer(policy, "automationConfirm", QMessageBox::Yes);
        button(policy, "autoSave")->click();
        QTRY_VERIFY(!policy);
        QVERIFY(policies.hasApproval(game));
        auto approved = policies.approval(game, au::SyncMode::Upload);
        QVERIFY(approved);
        auto changed = *policies.policy(game);
        changed.sync = au::SyncMode::Download;
        QVERIFY(!policies.savePolicy(game, changed, *approved));
        button(manage, "openInstanceSync")->click();
        QPointer<QDialog> manual(manage->findChild<QDialog *>("instanceSyncDialog"));
        QVERIFY(manual && manual->isVisible());
        QObject second;
        QVERIFY(!policies.reserveManualSync(second));
        manual->reject();
        QTRY_VERIFY(!manual);

        QSignalSpy started(&runs, &RunSessionManager::gameStarted);
        QSignalSpy exited(&runs, &RunSessionManager::gameExited);
        QSignalSpy jobs(&policies, &au::InstanceAutomation::finished);
        QVERIFY(start("Solo", "process"));
        QTRY_COMPARE_WITH_TIMEOUT(started.size(), 1, 10000);
        QVERIFY(select(home, "Other"));
        QTRY_COMPARE_WITH_TIMEOUT(exited.size(), 1, 15000);
        QCOMPARE(started.first().at(1), exited.first().at(1));
        QCOMPARE(exited.first().at(2).toInt(), 0);
        QTRY_COMPARE_WITH_TIMEOUT(jobs.size(), 1, 15000);
        const auto report = jobs.first().at(0).value<au::Report>();
        QCOMPARE(report.game, game);
        QVERIFY2(report.outcome == au::Outcome::Synced, qPrintable(report.message));
        QCOMPARE(report.trigger, au::Trigger::GameExit);
        QVERIFY(!report.snapshot.path.isEmpty());
        QVERIFY(lc::previewRestore(game, report.snapshot.path));
        QCOMPARE(remote.entryList({"r-*.json"}, QDir::Files).size(), 1);
        policies.gameExited(game.absolutePath(), exited.first().at(1).toUuid(), 0, false);
        QCOMPARE(jobs.size(), 1);
        QVERIFY(!policies.hasJobs());
        // 修改已有组会涉及覆盖，不能根据单向授权擅自提交第二个远端版本。
        QVERIFY(write(game.filePath("saves/World/level.dat"), "edited-locally"));
        QVERIFY(start("Solo", "jni"));
        QTRY_COMPARE_WITH_TIMEOUT(jobs.size(), 2, 15000);
        QCOMPARE(exited.size(), 2);
        QCOMPARE(exited.last().at(2).toInt(), 0);
        const auto secondReport = jobs.last().at(0).value<au::Report>();
        QVERIFY2(secondReport.outcome == au::Outcome::NeedsReview, qPrintable(secondReport.message));
        QCOMPARE(remote.entryList({"r-*.json"}, QDir::Files).size(), 1);
        QCOMPARE(read(game.filePath("saves/World/level.dat")), "edited-locally");
        QVERIFY(visit(manage));
        auto *status = window->findChild<QLabel *>("instanceAutomationStatus");
        QVERIFY(status && status->isVisible());
        QVERIFY(status->text().contains("手动"));
        QVERIFY(status->accessibleName().contains(secondReport.message));
        QVERIFY(status->accessibleName().contains("云同步"));
        QVERIFY(downloads.attempts.isEmpty());
    }

    void sessions() {
        QVERIFY(seed(true));
        QVERIFY(open());
        QVERIFY(visit(manage));
        QVERIFY(select(manage, "Solo"));
        auto &runs = home->runSessions();
        auto &policies = manage->automation();
        au::Policy exit;
        exit.fullOnExit = true;
        const QDir other(root.dotMinecraftDirectory.filePath("instances/Other"));
        QVERIFY(policies.savePolicy(game, exit));
        QVERIFY(policies.savePolicy(other, exit));
        QSignalSpy started(&runs, &RunSessionManager::gameStarted);
        QSignalSpy exited(&runs, &RunSessionManager::gameExited);
        QSignalSpy jobs(&policies, &au::InstanceAutomation::finished);
        QVERIFY(start("Solo", "process"));
        QTRY_COMPARE_WITH_TIMEOUT(started.size(), 1, 10000);
        const auto first = started.first().at(1).toUuid();
        auto *soloButton = button(home, "launchGame");
        QVERIFY(soloButton->isEnabled());
        QVERIFY(soloButton->property("stopMode").toBool());
        QCOMPARE(soloButton->text(), QStringLiteral("停止游戏"));
        QVERIFY(start("Other", "jni"));
        QTRY_COMPARE_WITH_TIMEOUT(started.size(), 2, 15000);
        const auto second = started.last().at(1).toUuid();
        QVERIFY(!first.isNull() && !second.isNull() && first != second);
        QCOMPARE(runs.activeCount(), 2);
        auto *runtime = tabs.tabContents.at(2);
        QVERIFY(visit(runtime));
        auto *selector = runtime->findChild<QComboBox *>("runSessionSelector");
        QVERIFY(selector && selector->isVisible());
        QVERIFY(select(runtime, "Solo"));
        QCOMPARE(selector->currentData().toUuid(), first);
        QVERIFY(select(runtime, "Other"));
        QCOMPARE(selector->currentData().toUuid(), second);
        QVERIFY(capture(window.get(), "sessions"));
        QVERIFY(runs.isActive(game) && runs.isActive(other));
        QCOMPARE(runs.find(first)->mode(), "process");
        QCOMPARE(runs.find(second)->mode(), "jni");
        QVERIFY(!InstanceModLock::acquire(game));
        QVERIFY(visit(manage));
        QVERIFY(select(manage, "Solo"));
        auto *version = manage->findChild<QComboBox *>("managementMinecraftVersion");
        version->setCurrentIndex(version->findData("1.21.1"));
        const auto previous = read(game.filePath("zml/config.json"));
        button(manage, "applyInstanceManagement")->click();
        QCOMPARE(read(game.filePath("zml/config.json")), previous);
        QVERIFY(!button(manage, "applyInstanceManagement")->isEnabled());
        auto *rename = window->findChild<QAction *>("renameInstanceAction");
        QVERIFY(rename && rename->isEnabled());
        rename->trigger();
        QPointer<QDialog> dialog(window->findChild<QDialog *>("instanceOperationsDialog"));
        QVERIFY(dialog);
        dialog->findChild<QLineEdit *>("instanceOperationName")->setText("Busy");
        button(dialog, "previewInstanceOperation")->click();
        QTRY_VERIFY(button(dialog, "confirmInstanceOperation")->isEnabled() ||
                    button(dialog, "previewInstanceOperation")->isEnabled());
        if (button(dialog, "confirmInstanceOperation")->isEnabled()) {
            button(dialog, "confirmInstanceOperation")->click();
            QVERIFY(dialog->findChild<QLabel *>("instanceOperationStatus")->text().contains("运行"));
        } else {
            QVERIFY(!dialog->findChild<QLabel *>("instanceOperationStatus")->text().isEmpty());
        }
        QVERIFY(!root.dotMinecraftDirectory.exists("instances/Busy"));
        dialog->reject();
        QTRY_VERIFY(!dialog);
        QVERIFY(game.exists() && policies.isRunning(game));
        QVERIFY(!window->close());
        QPointer<QMessageBox> question(window->findChild<QMessageBox *>("confirmCloseSessions"));
        QVERIFY(question && question->isVisible());
        QCOMPARE(question->defaultButton(), question->button(QMessageBox::Cancel));
        QVERIFY(!window->close());
        QCOMPARE(window->findChildren<QMessageBox *>("confirmCloseSessions").size(), 1);
        question->button(QMessageBox::Cancel)->click();
        QTRY_VERIFY(!question);
        QCOMPARE(runs.activeCount(), 2);
        QVERIFY(window->isVisible());
        QVERIFY(!window->close());
        question = window->findChild<QMessageBox *>("confirmCloseSessions");
        QVERIFY(question);
        bool premature = false;
        QObject::connect(&policies, &au::InstanceAutomation::finished, window.get(),
                         [&](const au::Report &) { premature |= !window->isVisible(); });
        question->button(QMessageBox::Yes)->click();
        QTRY_COMPARE_WITH_TIMEOUT(exited.size(), 2, 15000);
        QTRY_COMPARE_WITH_TIMEOUT(jobs.size(), 2, 15000);
        QTRY_VERIFY_WITH_TIMEOUT(!window->isVisible(), 5000);
        QVERIFY(!premature);
        QCOMPARE(runs.activeCount(), 0);
        QVERIFY(!policies.hasJobs());
        for (const auto &event : exited) QVERIFY(event.at(3).toBool());
        for (const auto &event : jobs) {
            const auto report = event.at(0).value<au::Report>();
            QVERIFY2(report.outcome == au::Outcome::Saved, qPrintable(report.message));
            QVERIFY(lc::previewRestore(report.game, report.snapshot.path));
        }
        QVERIFY(InstanceModLock::acquire(game) && InstanceModLock::acquire(other));
        QVERIFY(downloads.attempts.isEmpty());
    }

    bool seedMods(cfTest::Scene &api) {
        if (!seed()) return false;
        if (!write(game.filePath("zml/config.json"), R"({"minecraftVersion":"1.21","fabricVersion":"0.16"})")) return false;
        api.addFile(11, 101, "base.jar");
        api.addFile(22, 201, "owner.jar", {cfTest::dep(11)});
        api.addFile(22, 202, "owner-new.jar", {cfTest::dep(11)});
        downloads.payloads.insert(api.url(202), api.bytes.value(202));
        if (!write(game.filePath("mods/base.jar"), api.bytes.value(101)) ||
            !write(game.filePath("mods/owner.jar"), api.bytes.value(201))) return false;
        context.initializeInstances(root);
        for (auto &item : root.instances) {
            if (item.directory != game) continue;
            item.mods.ready().waitForFinished();
            if (item.mods.records().size() != 2) return false;
            for (auto record : item.mods.records()) {
                const bool base = record.fileName == "base.jar";
                record.sourceId = "curseforge";
                record.projectId = base ? "11" : "22";
                record.releaseId = base ? "101" : "201";
                if (!item.mods.upsert(record)) return false;
            }
        }
        context.minecraftDirs = {root};
        return open() && visit(manage) && select(manage, "Solo");
    }

    ModUpdatesDialog *checkCurse() {
        if (!visit(localResources)) return nullptr;
        auto *updates = button(localResources, "checkModUpdates");
        if (!QTest::qWaitFor([&] { return updates->isEnabled() && updates->isVisible(); }, 5000)) return nullptr;
        updates->click();
        auto *dialog = manage->findChild<ModUpdatesDialog *>();
        if (!dialog) return nullptr;
        auto *source = dialog->findChild<QComboBox *>("updateSource");
        auto *mode = dialog->findChild<QComboBox *>("updateMode");
        mode->setCurrentIndex(0);
        source->setCurrentIndex(source->findData("curseforge"));
        auto *check = button(dialog, "checkUpdates");
        check->click();
        if (!QTest::qWaitFor([&] { return check->isEnabled(); }, 10000)) return nullptr;
        return dialog;
    }

    void resourceInstall() {
        QVERIFY(seed());
        QVERIFY(write(game.filePath("zml/config.json"), R"({"minecraftVersion":"1.20.4","quiltVersion":"0.28.1"})"));
        context.initializeInstances(root);
        context.minecraftDirs = {root};
        MockApi api;
        QVERIFY(api.listen(QHostAddress::LocalHost));
        CurseForgeSource::setFixturePort(api.serverPort());
        auto reset = qScopeGuard([] {
            CurseForgeSource::setSessionKey({});
            CurseForgeSource::setFixturePort(0);
        });
        QVERIFY(CurseForgeSource::setSessionKey("mock-token"));
        const auto payload = ResourceScenarios::demoJar();
        const auto project = MockApi::project();
        const auto file = MockApi::file("demo.jar", payload, "1.20.4");
        api.respond = [=](const MockApi::Request &req) { return MockApi::curse(req, project, file); };
        QVERIFY(open());
        QVERIFY(visit(manage));
        QVERIFY(select(manage, "Solo"));
        au::Policy policy;
        policy.beforeInstall = true;
        QVERIFY(manage->automation().savePolicy(game, policy));
        QVERIFY(visit(localResources));
        auto *go = button(localResources, "downloadMods");
        QTRY_VERIFY(go->isVisible() && go->isEnabled());
        go->click();
        QTRY_VERIFY(resources->isVisible());
        auto *picker = resources->findChild<QComboBox *>("resourceInstancePicker");
        QVERIFY(picker->currentText().contains("Solo") && picker->currentText().contains("Quilt"));
        auto *source = resources->findChild<QComboBox *>("resourceSourcePicker");
        source->setCurrentIndex(source->findData("curseforge"));
        auto *search = button(resources, "resourceSearch");
        auto *install = button(resources, "installResource");
        auto *list = resources->findChild<QListWidget *>("resourceProjects");
        auto *status = resources->findChild<QLabel *>("resourceStatus");
        QSignalSpy changed(resources, &ResourceDownloadPage::modsChanged);
        search->click();
        QTRY_COMPARE(list->count(), 1);
        list->setCurrentRow(0);
        QTRY_VERIFY(search->isEnabled());
        QVERIFY2(install->isEnabled(), qPrintable(status->text()));
        install->click();
        install->click();
        QTRY_VERIFY(!downloads.tasks().isEmpty() || !resources->hasActiveWork());
        QVERIFY2(downloads.tasks().size() == 1, qPrintable(status->text()));
        const auto first = downloads.tasks().first();
        QCOMPARE(first->category(), DownloadTask::Category::Mod);
        QVERIFY(center->list()->widgetForTask(first));
        QVERIFY(!InstanceModLock::acquire(game));
        const auto checkpoints = lc::configurationVersions(game);
        QVERIFY(checkpoints && checkpoints->size() == 1);
        QVERIFY(!game.exists("mods/demo.jar"));
        QVERIFY(visit(center));
        button(center, "downloadPauseAll")->click();
        QTRY_COMPARE(first->state(), DownloadTask::State::Paused);
        QVERIFY(!window->close());
        QTRY_VERIFY(window->findChild<QProgressDialog *>("waitingForLauncherTasks"));
        QPointer<QProgressDialog> waiting(window->findChild<QProgressDialog *>("waitingForLauncherTasks"));
        waiting->findChild<QPushButton *>()->click();
        QTRY_VERIFY(!waiting);
        QVERIFY(window->isVisible() && resources->hasActiveWork());
        button(center, "downloadCancelAll")->click();
        auto *box = center->findChild<QMessageBox *>("downloadCancelAllConfirmation");
        QVERIFY(box);
        box->button(QMessageBox::Yes)->click();
        QTRY_COMPARE(first->state(), DownloadTask::State::Removed);
        QTRY_VERIFY(!resources->hasActiveWork());
        QVERIFY(!game.exists("mods/demo.jar"));
        QTRY_VERIFY(InstanceModLock::acquire(game));
        QVERIFY(visit(resources));
        downloads.payloads.insert(file["downloadUrl"].toString(), payload);
        QTRY_VERIFY(install->isEnabled());
        install->click();
        QTRY_VERIFY_WITH_TIMEOUT(!resources->hasActiveWork(), 10000);
        const auto details = resources->findChild<QPlainTextEdit *>("resourceDetails")->toPlainText();
        QVERIFY2(game.exists("mods/demo.jar"), qPrintable(status->text() + details));
        QCOMPARE(read(game.filePath("mods/demo.jar")), payload);
        QCOMPARE(downloads.tasks().size(), 2);
        const auto retry = downloads.tasks().last();
        QVERIFY(retry->id() != first->id() && center->list()->widgetForTask(retry));
        QCOMPARE(first->state(), DownloadTask::State::Removed);
        QCOMPARE(retry->state(), DownloadTask::State::Complete);
        QVERIFY(!changed.isEmpty());
        const auto index = read(game.filePath("zml/mods.json"));
        QVERIFY(!index.contains("mock-token") && !index.contains("https://"));
        QList<ModInfo> releases;
        for (const auto &item : std::as_const(context.minecraftDirs).first().instances)
            if (item.directory == game) releases = item.mods.trustedReleases();
        QVERIFY(std::ranges::any_of(releases, [](const auto &info) {
            return info.project.ref.projectId == "81" && info.project.ref.sourceId == "curseforge" &&
                   info.releases.first().releaseId == "93" && info.releases.first().files.first().urls.isEmpty();
        }));
        QVERIFY(visit(localResources));
        auto *table = localResources->findChild<QTableView *>("installedModsTable");
        QTRY_VERIFY(table->isEnabled() && table->model()->rowCount() == 1);
    }

    void recovery() {
        QVERIFY(seed());
        QVERIFY(open());
        QVERIFY(visit(manage));
        QVERIFY(select(manage, "Solo"));
        button(manage, "openInstanceAutomation")->click();
        QPointer<InstanceAutomationDialog> policy(manage->findChild<InstanceAutomationDialog *>());
        QVERIFY(policy);
        policy->findChild<QCheckBox *>("autoBeforeInstall")->click();
        button(policy, "autoSave")->click();
        QTRY_VERIFY(!policy);
        QVERIFY(manage->automation().policy(game)->beforeInstall);
        const QDir policies(context.launcherProfileDir.filePath("automation"));
        const auto files = policies.entryList({"*.json"}, QDir::Files);
        QCOMPARE(files.size(), 1);
        const auto path = policies.filePath(files.first());
        const auto normal = read(path);
        QVERIFY(!normal.isEmpty());
        const auto source = preview.filePath("added.jar");
        const auto payload = archiveFiles({{"fabric.mod.json", R"({"schemaVersion":1,"id":"added","version":"1.0","name":"Added"})"}});
        QVERIFY(!payload.isEmpty() && write(source, payload));
        QVERIFY(visit(localResources));
        auto *widget = localResources->findChild<InstalledModsWidget *>();
        auto *table = localResources->findChild<QTableView *>("installedModsTable");
        QTRY_VERIFY(widget->isVisible() && table->isEnabled());
        QMimeData mime;
        mime.setUrls({QUrl::fromLocalFile(source)});
        QTimer response;
        int replies = 0;
        bool approve = false;
        QObject::connect(&response, &QTimer::timeout, widget, [&] {
            if (auto *box = widget->findChild<QMessageBox *>(); box && box->isVisible()) {
                ++replies;
                box->button(approve ? QMessageBox::Ok : QMessageBox::Cancel)->click();
            }
        });
        response.start(10);
        const auto drop = [&] {
#if QT_VERSION >= QT_VERSION_CHECK(6, 11, 0)
            QDragEnterEvent enter(QPointF(10, 10), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
#else
            QDragEnterEvent enter(QPoint(10, 10), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
#endif
            QApplication::sendEvent(widget, &enter);
            QDropEvent dropped({10, 10}, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(widget, &dropped);
            return enter.isAccepted() && dropped.isAccepted();
        };
        QVERIFY(drop());
        QTRY_VERIFY(replies == 1 && table->isEnabled());
        QVERIFY(!game.exists("mods/added.jar"));
        QVERIFY(lc::configurationVersions(game)->isEmpty());
        approve = true;
        QVERIFY(write(path, "invalid"));
        QVERIFY(drop());
        QTRY_VERIFY(replies == 2 && table->isEnabled());
        QVERIFY(!game.exists("mods/added.jar"));
        QVERIFY(lc::configurationVersions(game)->isEmpty());
        QVERIFY(write(path, normal));
        QVERIFY(drop());
        QTRY_VERIFY(replies == 3 && table->isEnabled());
        response.stop();
        QCOMPARE(read(game.filePath("mods/added.jar")), payload);
        const auto checkpoints = lc::configurationVersions(game);
        QVERIFY(checkpoints && checkpoints->size() == 1);
        QVERIFY(visit(manage));
        QVERIFY(openTool("manageInstanceLifecycle"));
        QPointer<QDialog> life(manage->findChild<QDialog *>("instanceLifecycleDialog"));
        QVERIFY(life);
        life->findChild<QTabWidget *>("lifecycleTabs")->setCurrentIndex(3);
        auto *rollback = button(life, "lifecycleRollbackVersion");
        QTRY_VERIFY(rollback->isEnabled());
        QTimer verify;
        int reviews = 0;
        QObject::connect(&verify, &QTimer::timeout, life, [&] {
            if (auto *dialog = life->findChild<QDialog *>("lifecyclePreview"); dialog && dialog->isVisible()) {
                if (++reviews == 1) dialog->reject();
                else button(dialog, "lifecycleApply")->click();
            }
        });
        verify.start(10);
        rollback->click();
        QTRY_VERIFY(reviews == 1 && rollback->isEnabled());
        QCOMPARE(read(game.filePath("mods/added.jar")), payload);
        rollback->click();
        QTRY_VERIFY_WITH_TIMEOUT(!life, 15000);
        verify.stop();
        QCOMPARE(reviews, 2);
        QVERIFY(!game.exists("mods/added.jar"));
        QCOMPARE(read(source), payload);
        QCOMPARE(read(game.filePath("saves/World/level.dat")), "my-world");
        const auto after = lc::configurationVersions(game);
        QVERIFY(after && after->size() >= 2);
        QVERIFY(downloads.attempts.isEmpty());
    }

    void modProtection() {
        cfTest::Scene api;
        QVERIFY(seedMods(api));
        button(manage, "openInstanceAutomation")->click();
        QPointer<InstanceAutomationDialog> policy(manage->findChild<InstanceAutomationDialog *>());
        QVERIFY(policy);
        policy->findChild<QCheckBox *>("autoBeforeDisable")->click();
        button(policy, "autoSave")->click();
        QTRY_VERIFY(!policy);
        QVERIFY(manage->automation().policy(game)->beforeDisable);
        QPointer<ModUpdatesDialog> updates(checkCurse());
        QVERIFY(updates);
        QVERIFY(!api.api.received.isEmpty());
        updates->reject();
        QTRY_VERIFY(!updates);
        auto *table = localResources->findChild<QTableView *>("installedModsTable");
        auto *disable = button(localResources, "disableMods");
        QVERIFY(table && table->isVisible());
        QTRY_VERIFY(table->isEnabled() && table->model()->rowCount() == 2);
        const auto pick = [&] {
            for (int i = 0; i < table->model()->rowCount(); ++i) {
                if (table->model()->index(i, InstalledModsModel::File).data() != "base.jar") continue;
                table->selectRow(i);
                break;
            }
            if (!disable->isEnabled()) return false;
            disable->click();
            return true;
        };
        const auto previewDialog = [&] { return localResources->findChild<QDialog *>("modDependencyPreview"); };
        QVERIFY(pick());
        QTRY_VERIFY(previewDialog());
        const auto details = previewDialog()->findChild<QPlainTextEdit *>("modDependencyDetails")->toPlainText();
        QVERIFY2(details.contains("owner.jar → base.jar"), qPrintable(details));
        QVERIFY(capture(previewDialog(), "dependencies"));
        QVERIFY2(details.contains("curseforge / 11"), qPrintable(details));
        button(previewDialog(), "cancelModDependencyPreview")->click();
        QTRY_VERIFY(table->isEnabled() && !previewDialog());
        QVERIFY(QFileInfo::exists(game.filePath("mods/base.jar")));
        QVERIFY(lc::configurationVersions(game)->isEmpty());
        QVERIFY(pick());
        QTRY_VERIFY(previewDialog());
        button(previewDialog(), "confirmModDependencyPreview")->click();
        QTRY_VERIFY_WITH_TIMEOUT(table->isEnabled() && !previewDialog(), 12000);
        const auto disabled = game.filePath("zml/disabled-mods/base.jar");
        QVERIFY2(QFileInfo::exists(disabled), qPrintable(localResources->findChild<QLabel *>("installedModsStatus")->text()));
        QCOMPARE(read(disabled), api.bytes.value(101));
        const auto history = lc::configurationVersions(game);
        QVERIFY(history && history->size() == 1);
        QVERIFY(!QFileInfo::exists(game.filePath("mods/base.jar")));
        QCOMPARE(read(game.filePath("mods/owner.jar")), api.bytes.value(201));
        QCOMPARE(read(game.filePath("saves/World/level.dat")), "my-world");
        QVERIFY(downloads.attempts.isEmpty());
    }

    void sources() {
        cfTest::Scene api;
        QVERIFY(seedMods(api));
        au::Policy guard;
        guard.beforeUpdate = true;
        QVERIFY(manage->automation().savePolicy(game, guard));
        QPointer<ModUpdatesDialog> updates(checkCurse());
        QVERIFY(updates);
        auto *status = updates->findChild<QLabel *>("updateStatus");
        auto *changes = updates->findChild<QPlainTextEdit *>("updateChanges");
        auto *previewButton = button(updates, "previewUpdates");
        auto *apply = button(updates, "applyUpdates");
        QVERIFY2(previewButton->isEnabled(), qPrintable(status->text() + changes->toPlainText()));
        previewButton->click();
        QTRY_VERIFY_WITH_TIMEOUT(button(updates, "checkUpdates")->isEnabled(), 12000);
        QVERIFY2(apply->isEnabled(), qPrintable(changes->toPlainText()));
        QVERIFY(capture(updates, "updates"));
        QVERIFY(lc::configurationVersions(game)->isEmpty());
        QVERIFY(downloads.attempts.isEmpty());
        QSignalSpy changesPublished(updates, &ModUpdatesDialog::updated);
        apply->click();
        apply->click();
        QTRY_VERIFY_WITH_TIMEOUT(button(updates, "checkUpdates")->isEnabled(), 15000);
        QVERIFY2(changesPublished.size() == 1, qPrintable(status->text() + changes->toPlainText()));
        QCOMPARE(downloads.attempts, QStringList{api.url(202)});
        QCOMPARE(read(game.filePath("mods/owner-new.jar")), api.bytes.value(202));
        QCOMPARE(center->list()->taskCount(), 1);
        const auto task = downloads.tasks().first();
        QCOMPARE(task->category(), DownloadTask::Category::ModUpdate);
        QVERIFY(center->list()->widgetForTask(task));
        const auto versions = lc::configurationVersions(game);
        QVERIFY(versions && versions->size() == 1);
        for (const auto &req : api.api.received) QVERIFY(req.keyMatches);
        QVERIFY(!read(game.filePath("zml/mods.json")).contains("mock-token"));
        auto *mode = updates->findChild<QComboBox *>("updateMode");
        mode->setCurrentIndex(3);
        button(updates, "checkUpdates")->click();
        QTRY_VERIFY_WITH_TIMEOUT(button(updates, "checkUpdates")->isEnabled(), 8000);
        QVERIFY2(apply->isEnabled(), qPrintable(changes->toPlainText()));
        apply->click();
        QTRY_COMPARE_WITH_TIMEOUT(changesPublished.size(), 2, 12000);
        QCOMPARE(read(game.filePath("mods/owner.jar")), api.bytes.value(201));
        QVERIFY(!QFileInfo::exists(game.filePath("mods/owner-new.jar")));
        mode->setCurrentIndex(1);
        updates->findChild<QComboBox *>("updateSource")->setCurrentIndex(1);
        auto *optional = updates->findChild<QCheckBox *>("updateIncludeOptional");
        QVERIFY(optional->isVisible() && !optional->isChecked());
        button(updates, "migrateFromUpdates")->click();
        QTRY_VERIFY(!updates);
        QPointer<PackMigrationDialog> migrate(manage->findChild<PackMigrationDialog *>());
        QVERIFY(migrate && migrate->isVisible());
        QVERIFY(!migrate->isWindow());
        QVERIFY(button(migrate, "migrationClose")->isHidden());
        QVERIFY(select(manage, "Other"));
        QTRY_VERIFY(!migrate);
        QCOMPARE(manage->findChild<QLineEdit *>("migrationName")->text(), "Other 迁移副本");
        QCOMPARE(downloads.attempts.size(), 1);
    }

    void pinnedMigration() {
        cfTest::Scene api;
        QVERIFY(seed());
        const QDir runtime(root.dotMinecraftDirectory.filePath("versions/[Managed]1.21.1"));
        QVERIFY(write(runtime.filePath("zml/version.json"),
                      R"({"managed":true,"minecraftVersion":"1.21.1","fabricVersion":"0.16.0"})"));
        context.initializeInstances(root);
        context.minecraftDirs = {root};
        api.addFile(11, 101, "main.jar", {cfTest::dep(12)});
        api.addFile(12, 201, "helper.jar");
        api.addFile(13, 301, "optional.jar");
        for (const int id : {101, 201, 301}) {
            api.files[id]["gameVersions"] = QJsonArray{"1.21.1", "Fabric"};
            downloads.payloads.insert(api.url(id), api.bytes.value(id));
        }
        auto manifest = cfTest::manifest("2.0", {cfTest::pin(11, 101), cfTest::pin(12, 201), cfTest::pin(13, 301, false)});
        const QJsonObject loader{{"id", "fabric-0.16.0"}, {"primary", true}};
        manifest["minecraft"] = QJsonObject{{"version", "1.21.1"}, {"modLoaders", QJsonArray{loader}}};
        const auto archive = preview.filePath("pins.zip");
        QVERIFY(write(archive, archiveFiles({{"manifest.json", QJsonDocument(manifest).toJson()},
                                           {"custom/config/added.ini", "pack"}})));
        const auto original = read(game.filePath("zml/config.json"));
        const QDir target(root.dotMinecraftDirectory.filePath("instances/Pinned"));
        QVERIFY(open());
        QVERIFY(visit(manage));
        QVERIFY(select(manage, "Solo"));
        QSignalSpy reloaded(manage, &InstanceManagementPage::rootsRefreshed);
        QVERIFY(openTool("packMigration"));
        QPointer<PackMigrationDialog> migration(manage->findChild<PackMigrationDialog *>());
        QVERIFY(migration);
        migration->findChild<QComboBox *>("migrationSource")->setCurrentIndex(1);
        migration->findChild<QLineEdit *>("migrationArchive")->setText(archive);
        migration->findChild<QLineEdit *>("migrationName")->setText("Pinned");
        auto *previewButton = button(migration, "migrationPreview");
        auto *apply = button(migration, "migrationApply");
        auto *undo = button(migration, "migrationUndo");
        auto *summary = migration->findChild<QPlainTextEdit *>("migrationSummary");
        auto *status = migration->findChild<QLabel *>("migrationStatus");
        QTimer decision;
        int approvals = 0;
        QObject::connect(&decision, &QTimer::timeout, migration, [&] {
            auto *box = migration->findChild<QMessageBox *>();
            if (!box || !box->isVisible()) return;
            QCOMPARE(box->defaultButton(), box->button(QMessageBox::Cancel));
            if (++approvals == 1) box->button(QMessageBox::Cancel)->click();
            else button(box, "confirmPackMigration")->click();
        });
        decision.start(10);
        previewButton->click();
        QTRY_VERIFY(previewButton->isEnabled());
        QCOMPARE(approvals, 1);
        QVERIFY(api.api.received.isEmpty() && downloads.attempts.isEmpty());
        QVERIFY(!target.exists() && !apply->isEnabled());
        previewButton->click();
        QTRY_VERIFY_WITH_TIMEOUT(previewButton->isEnabled(), 15000);
        decision.stop();
        QCOMPARE(approvals, 2);
        QVERIFY2(apply->isEnabled(), qPrintable(status->text() + summary->toPlainText()));
        QCOMPARE(downloads.attempts.size(), 2);
        QVERIFY(downloads.attempts.contains(api.url(101)) && downloads.attempts.contains(api.url(201)));
        QVERIFY(!downloads.attempts.contains(api.url(301)));
        QCOMPARE(migration->verifiedReleases().size(), 2);
        QCOMPARE(center->list()->taskCount(), 2);
        QVERIFY(!target.exists() && lc::configurationVersions(game)->isEmpty());
        confirm(migration, "confirmPackMigration");
        apply->click();
        QTRY_VERIFY_WITH_TIMEOUT(undo->isEnabled() || previewButton->isEnabled(), 15000);
        QVERIFY2(undo->isEnabled(), qPrintable(status->text() + summary->toPlainText()));
        QCOMPARE(read(target.filePath("mods/main.jar")), api.bytes.value(101));
        QCOMPARE(read(target.filePath("mods/helper.jar")), api.bytes.value(201));
        QVERIFY(!target.exists("mods/optional.jar"));
        const auto saved = read(target.filePath("zml/modpack.json"));
        QVERIFY(saved.contains("curseforge") && !saved.contains("mock-token") && !saved.contains("https://"));
        QVERIFY(!lc::configurationVersions(game)->isEmpty());
        confirm(migration, "confirmPackMigration");
        undo->click();
        QTRY_VERIFY_WITH_TIMEOUT(migration->publishedInstance().isEmpty() || undo->isEnabled(), 15000);
        QVERIFY2(migration->publishedInstance().isEmpty() && !target.exists(), qPrintable(summary->toPlainText()));
        QVERIFY(summary->toPlainText().contains("pack-migrations"));
        button(migration, "migrationClose")->click();
        QTRY_VERIFY(!migration);
        QCOMPARE(reloaded.size(), 2);
        auto *versions = window->findChild<QComboBox *>("versionSelector");
        QCOMPARE(versions->currentData().toString(), "Solo");
        QCOMPARE(versions->findData("Pinned"), -1);
        QVERIFY(!resources->selectInstance(target.absolutePath()));
        QCOMPARE(read(game.filePath("zml/config.json")), original);
        QCOMPARE(read(game.filePath("saves/World/level.dat")), "my-world");
    }

    void packs() {
        QVERIFY(seed());
        QVERIFY(open());
        QVERIFY(visit(manage));
        QVERIFY(select(manage, "Solo"));
        const auto local = game.filePath("zml/config.json");
        const auto original = read(local);
        QVERIFY(openTool("manageInstanceLifecycle"));
        QPointer<QDialog> lifecycle(manage->findChild<QDialog *>("instanceLifecycleDialog"));
        QVERIFY(lifecycle);
        QVERIFY(capture(window.get(), "lifecycle"));
        window->resize(1024, 600);
        QCoreApplication::processEvents();
        auto *create = window->findChild<QPushButton *>("newManagedInstance");
        auto *add = window->findChild<QPushButton *>("importModpack");
        auto *launch = home->findChild<QPushButton *>("launchGame");
        auto *tree = window->findChild<QTreeWidget *>("instanceTree");
        QVERIFY(create && add && launch && tree);
        QCOMPARE(create->geometry().top(), add->geometry().top());
        QVERIFY(create->geometry().right() < add->geometry().left());
        QVERIFY(tree->mapTo(home, tree->rect().bottomLeft()).y() < create->mapTo(home, QPoint()).y());
        QVERIFY(create->mapTo(home, create->rect().bottomLeft()).y() < launch->mapTo(home, QPoint()).y());
        QVERIFY(home->rect().contains(launch->mapTo(home, launch->rect().bottomRight())));
        QVERIFY(capture(window.get(), "lifecycle-compact"));
        auto *tools = lifecycle->findChild<QTabWidget *>("lifecycleTabs");
        auto *worlds = lifecycle->findChild<QTreeWidget *>("lifecycleWorlds");
        QVERIFY(tools && worlds);
        tools->setCurrentIndex(2);
        QVERIFY(!tree->isEnabled());
        QTRY_VERIFY(tree->isEnabled() && worlds->isVisible() && worlds->topLevelItemCount() == 1);
        QCOMPARE(worlds->topLevelItem(0)->text(0), "World");
        QVERIFY(capture(window.get(), "worlds-compact"));
        tools->setCurrentIndex(0);
        window->resize(1280, 820);
        button(lifecycle, "lifecycleExportMrpack")->click();
        QPointer<PackExportDialog> output(lifecycle->findChild<PackExportDialog *>());
        QVERIFY(output && output->isVisible());
        const auto destination = preview.filePath("export.mrpack");
        output->findChild<QLineEdit *>("packExportDestination")->setText(destination);
        output->findChild<QLineEdit *>("packExportVersion")->setText("1.0");
        QCOMPARE(output->findChild<QComboBox *>("packExportLookup")->currentIndex(), 0);
        button(output, "packExportPreview")->click();
        QTRY_VERIFY(button(output, "packExportPreview")->isEnabled());
        auto *configs = output->findChild<QTreeWidget *>("packExportOverrides");
        QCOMPARE(configs->topLevelItemCount(), 1);
        QCOMPARE(configs->topLevelItem(0)->checkState(0), Qt::Unchecked);
        configs->topLevelItem(0)->setCheckState(0, Qt::Checked);
        auto *save = button(output, "packExportSave");
        QVERIFY2(save->isEnabled(), qPrintable(output->findChild<QLabel *>("packExportStatus")->text()));
        QVERIFY(capture(output, "export"));
        answer(output, "packExportConfirm", QMessageBox::Cancel);
        save->click();
        QVERIFY(!QFileInfo::exists(destination));
        answer(output, "packExportConfirm", QMessageBox::Yes);
        save->click();
        QTRY_VERIFY(button(output, "packExportPreview")->isEnabled());
        QVERIFY(QFileInfo::exists(destination));
        const auto exported = PackImport::open(destination, root.dotMinecraftDirectory);
        if (!exported) QFAIL(qPrintable(exported.error()));
        QCOMPARE(read(exported->pack->game.filePath("config/visual.toml")), "distance=8");
        QVERIFY(!exported->pack->game.exists("saves") && !exported->pack->game.exists("zml"));
        output->reject();
        QTRY_VERIFY(!output);
        QVERIFY(lifecycle->isVisible() && !lifecycle->isWindow());
        const auto archive = preview.filePath("trusted.zip");
        const QJsonObject manifest{{"name", "Demo"}, {"version", "2.0"}, {"manifestType", "minecraftModpack"},
                                   {"minecraft", QJsonObject{{"version", "1.21.1"}, {"modLoaders", QJsonArray{}}}},
                                   {"manifestVersion", 1}, {"files", QJsonArray{}}};
        QVERIFY(write(archive, archiveFiles({{"manifest.json", QJsonDocument(manifest).toJson()},
                                           {"overrides/config/added.ini", "new"}})));
        const QDir migrated(root.dotMinecraftDirectory.filePath("instances/NewGame"));
        QSignalSpy reloaded(manage, &InstanceManagementPage::rootsRefreshed);
        QVERIFY(openTool("packMigration"));
        QPointer<PackMigrationDialog> migration(manage->findChild<PackMigrationDialog *>());
        QVERIFY(migration);
        migration->findChild<QComboBox *>("migrationSource")->setCurrentIndex(1);
        migration->findChild<QLineEdit *>("migrationArchive")->setText(archive);
        migration->findChild<QLineEdit *>("migrationName")->setText("NewGame");
        QVERIFY(!migration->findChild<QCheckBox *>("migrationIncludeOptional")->isChecked());
        auto *previewButton = button(migration, "migrationPreview");
        auto *apply = button(migration, "migrationApply");
        QTimer approval;
        QObject::connect(&approval, &QTimer::timeout, migration, [migration] {
            if (auto *b = migration->findChild<QPushButton *>("confirmPackMigration")) b->click();
        });
        approval.start(10);
        previewButton->click();
        QTRY_VERIFY_WITH_TIMEOUT(previewButton->isEnabled(), 12000);
        approval.stop();
        auto *summary = migration->findChild<QPlainTextEdit *>("migrationSummary");
        auto *status = migration->findChild<QLabel *>("migrationStatus");
        QVERIFY2(apply->isEnabled(), qPrintable(status->text() + summary->toPlainText()));
        QVERIFY(capture(window.get(), "migration"));
        QVERIFY(!migrated.exists());
        QCOMPARE(read(local), original);
        confirm(migration, "confirmPackMigration");
        apply->click();
        auto *undo = button(migration, "migrationUndo");
        QTRY_VERIFY_WITH_TIMEOUT(undo->isEnabled() || previewButton->isEnabled(), 15000);
        QVERIFY2(undo->isEnabled(), qPrintable(status->text() + summary->toPlainText()));
        QCOMPARE(read(migrated.filePath("config/added.ini")), "new");
        QCOMPARE(read(local), original);
        QCOMPARE(read(game.filePath("saves/World/level.dat")), "my-world");
        QCOMPARE(migration->publishedInstance(), "NewGame");
        QCOMPARE(reloaded.size(), 1);
        QVERIFY(window->findChild<QComboBox *>("versionSelector")->findData("NewGame") >= 0);
        button(migration, "migrationClose")->click();
        QTRY_VERIFY(!migration);
        QCOMPARE(reloaded.size(), 1);
        auto *versions = window->findChild<QComboBox *>("versionSelector");
        QCOMPARE(versions->currentData().toString(), "Solo");
        QVERIFY(versions->findData("NewGame") >= 0);
        QVERIFY(resources->selectInstance(migrated.absolutePath()));
        QVERIFY(select(manage, "NewGame"));
        QCOMPARE(manage->findChild<QComboBox *>("managementMinecraftVersion")->currentData().toString(), "1.21.1");
        QVERIFY(downloads.attempts.isEmpty());
    }

    void settings() {
        QVERIFY(seed());
        const auto full = lc::createSnapshot(game, "protected");
        if (!full) QFAIL(qPrintable(full.error()));
        const auto orphan = [](const QDir &dir, const QByteArray &payload) {
            const auto hash = QString::fromLatin1(QCryptographicHash::hash(payload, QCryptographicHash::Sha256).toHex());
            return dir.filePath("zml/snapshots/objects/" + hash.left(2) + '/' + hash);
        };
        const auto unused = orphan(root.dotMinecraftDirectory, "unused-settings-storage");
        QVERIFY(write(unused, "unused-settings-storage"));
        QVERIFY(open());

        // 顶层标签已移除旧 GraalVM 独立入口，并注册统一的设置页。
        QStringList topTabs;
        for (int i = 0; i < bar->count(); ++i) topTabs << bar->tabText(i);
        QVERIFY(!topTabs.contains("GraalVM"));
        QVERIFY(topTabs.contains("设置"));
        QCOMPARE(settingsPage->pageKeys(),
                 (QStringList{"general", "java", "downloads", "mirrors",
                              "assistant", "cloud", "storage", "updates"}));

        // 1. 首页路由到常规设置，测试窄保存与延迟/完成。
        QVERIFY(context.requireInit);
        home->openLauncherSettings();
        QVERIFY(settingsPage->isVisible());
        QCOMPARE(settingsPage->currentPageKey(), "general");
        button(settingsPage, "deferLauncherSettings")->click();
        QVERIFY(home->isVisible() && context.requireInit);

        // 2. 下载与网络：并发与下载中心双向同步 + CurseForge 会话密钥冲突检测。
        QVERIFY(visit(settingsPage));
        QVERIFY(settingsPage->selectPage("downloads"));
        auto *settingsSpin = settingsPage->findChild<QSpinBox *>("settingsDownloadConcurrency");
        auto *centerSpin = center->findChild<QSpinBox *>("downloadConcurrency");
        QVERIFY(settingsSpin && centerSpin);
        QCOMPARE(settingsSpin->value(), 4);
        settingsSpin->setValue(9);
        QCOMPARE(downloads.concurrency(), 9);
        QCOMPARE(centerSpin->value(), 9);
        centerSpin->setValue(6);
        QCOMPARE(settingsSpin->value(), 6);

        QVERIFY(settingsPage->selectPage("mirrors"));
        const auto clearKey = qScopeGuard([] { CurseForgeSource::setSessionKey({}); });
        auto *keyInput = settingsPage->findChild<QLineEdit *>("downloadsSessionKey");
        QVERIFY(keyInput);
        keyInput->setText("first-token");
        button(settingsPage, "downloadsUseKey")->click();
        QVERIFY(CurseForgeSource::configured());
        QVERIFY(keyInput->text().isEmpty());
        // 草稿期间切回首页并尝试关闭窗口应被拦截并回到 mirrors 分类。
        keyInput->setText("draft-token");
        QVERIFY(visit(home));
        QVERIFY(!window->close());
        QVERIFY(window->isVisible() && settingsPage->isVisible());
        QCOMPARE(settingsPage->currentPageKey(), "mirrors");
        button(settingsPage, "downloadsDiscardKey")->click();
        button(settingsPage, "downloadsClearKey")->click();
        QVERIFY(!CurseForgeSource::configured());

        // 3. 助手页“选择模型”路由到设置页 assistant 分类。
        auto *chat = window->findChild<ChatPage *>();
        QVERIFY(chat);
        QVERIFY(visit(chat));
        button(chat, "chooseModel")->click();
        QVERIFY(settingsPage->isVisible());
        QCOMPARE(settingsPage->currentPageKey(), "assistant");
        QVERIFY(!chat->findChild<QDialog *>("assistantSettingsDialog"));

        // 4. 云存储：惰性加载，可访问列表与新建本地账号。
        QVERIFY(settingsPage->selectPage("cloud"));
        QVERIFY(settingsPage->findChild<QWidget *>("cloudSettingsSection"));

        // 5. 启动器更新：复用首页更新器，发现新版更新顶栏徽标并显示发行说明，保存偏好保留 requireInit。
        TestHttpServer updateApi;
        QVERIFY(updateApi.listen(QHostAddress::LocalHost));
        const QByteArray dummyZip = "PK\x05\x06" + QByteArray(18, '\0');
        const QByteArray digest = QCryptographicHash::hash(dummyZip, QCryptographicHash::Sha256);
        const QString notesText = "集成测试发行说明 Line 1";
        updateApi.respond = [&](const ApiRequest &req) -> ApiResponse {
            if (req.path != "/repos/huy264128-netizen/zml-launcher/releases/latest")
                return {404};
            const QString base = "https://github.com/huy264128-netizen/zml-launcher/releases/";
            const auto name = LauncherUpdater::packageName();
            const QJsonObject asset{{"name", name}, {"size", dummyZip.size()}, {"state", "uploaded"},
                                    {"browser_download_url", base + "download/v9.9.9/" + name},
                                    {"digest", "sha256:" + QString::fromLatin1(digest.toHex())}};
            const QJsonObject body{{"tag_name", "v9.9.9"}, {"draft", false}, {"prerelease", false},
                                   {"html_url", base + "tag/v9.9.9"}, {"assets", QJsonArray{asset}},
                                   {"body", notesText}};
            return {200, QJsonDocument(body).toJson(), "application/json"};
        };
        home->launcherUpdater()->useLoopback(updateApi.serverPort(), preview.filePath("fake-zml"));
        QVERIFY(settingsPage->selectPage("updates"));
        button(settingsPage, "checkUpdates")->click();
        const int settingsIdx = int(tabs.tabContents.indexOf(settingsPage));
        QTRY_COMPARE(bar->tabText(settingsIdx), QStringLiteral("设置 · 有更新"));
        QCOMPARE(settingsPage->findChild<QTextEdit *>("launcherReleaseNotes")->toPlainText(), notesText);
        QTRY_VERIFY(button(settingsPage, "downloadLauncherUpdate")->isEnabled());
        button(settingsPage, "downloadLauncherUpdate")->click();
        QTRY_VERIFY(button(settingsPage, "cancelLauncherUpdate")->isEnabled());
        button(settingsPage, "cancelLauncherUpdate")->click();
        QTRY_COMPARE(bar->tabText(settingsIdx), QStringLiteral("设置"));
        auto *startupCheck = settingsPage->findChild<QCheckBox *>("checkLauncherUpdates");
        QVERIFY(startupCheck && !startupCheck->isChecked());
        startupCheck->click();
        button(settingsPage, "saveStartupCheck")->click();
        QVERIFY(context.settings.checkLauncherUpdates && context.requireInit);

        // 6. 存储与备份：全根审计、实例入口转交、下载占锁拦截、确认回收与刷新。
        QVERIFY(settingsPage->selectPage("storage"));
        auto *storageRefresh = button(settingsPage, "storageRefresh");
        QTRY_VERIFY_WITH_TIMEOUT(storageRefresh->isEnabled(), 15000);
        auto *lifecycleBtn = button(settingsPage, "storageLifecycle");
        auto *automationBtn = button(settingsPage, "storageAutomation");
        QVERIFY(lifecycleBtn->isEnabled() && automationBtn->isEnabled());
        lifecycleBtn->click();
        QTRY_VERIFY(settingsPage->findChild<QDialog *>("instanceLifecycleDialog"));
        auto *lifeDialog = settingsPage->findChild<QDialog *>("instanceLifecycleDialog");
        lifeDialog->reject();
        QTRY_VERIFY(!settingsPage->findChild<QDialog *>("instanceLifecycleDialog"));
        // 弹窗关闭触发失效，重扫后再测下载占锁与回收。
        QTRY_VERIFY(storageRefresh->isEnabled());
        storageRefresh->click();
        QTRY_VERIFY_WITH_TIMEOUT(storageRefresh->isEnabled(), 15000);
        auto *snapBox = settingsPage->findChild<QCheckBox *>("storageSelectSnapshots");
        QVERIFY(snapBox && snapBox->isEnabled());
        const auto activeDownload = downloads.downloadFor(
            DownloadTask::Category::Game, {"https://fixture.invalid/busy"}, preview.path(), "busy");
        QVERIFY(activeDownload);
        QVERIFY(downloads.pauseTask(activeDownload));
        // 下载开始使预览失效；取消下载后重新扫描并回收。
        QVERIFY(downloads.cancelTask(activeDownload));
        QTRY_VERIFY(storageRefresh->isEnabled());
        storageRefresh->click();
        QTRY_VERIFY_WITH_TIMEOUT(storageRefresh->isEnabled(), 15000);
        QVERIFY(snapBox->isEnabled());
        snapBox->setChecked(true);
        QSignalSpy reloaded(manage, &InstanceManagementPage::rootsRefreshed);
        confirm(settingsPage, "storageConfirmDelete");
        button(settingsPage, "storageReview")->click();
        QTRY_VERIFY_WITH_TIMEOUT(reloaded.size() == 1 && storageRefresh->isEnabled(), 15000);
        QVERIFY(!QFileInfo::exists(unused));
        QVERIFY(lc::previewRestore(game, *full));
        QCOMPARE(window->findChild<QComboBox *>("versionSelector")->currentData().toString(), "Solo");

        // 7. 无待处理草稿时允许关闭窗口。
        QVERIFY(settingsPage->pendingPageKeys().isEmpty());
        QVERIFY(window->close());
        QVERIFY(!window->isVisible());
    }
};
} // namespace launcher_test
