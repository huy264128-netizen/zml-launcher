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

// 唯一顶层窗口按 main.cpp 中的所有权顺序销毁，切标签也走真正的 QTabBar。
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
        center = window->findChild<DownloadCenterWidget *>();
        resources = window->findChild<ResourceDownloadPage *>();
        settingsPage = window->findChild<SettingsPage *>();
        bar = window->findChild<QTabBar *>("launcherTabs");
        return manage && center && resources && settingsPage && bar && home->isVisible() &&
               window->findChild<ChatPage *>() && downloads.attempts.isEmpty();
    }

    bool visit(QWidget *widget) {
        const auto i = int(tabs.tabContents.indexOf(widget));
        if (i < 0) return false;
        QTest::mouseClick(bar, Qt::LeftButton, Qt::NoModifier, bar->tabRect(i).center());
        return bar->currentIndex() == i && widget->isVisible();
    }

    static bool select(QWidget *page, const QString &name) {
        auto *tree = page->findChild<QTreeWidget *>("instanceTree");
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
        auto *tree = manage->findChild<InstanceTreeWidget *>();
        auto *name = manage->findChild<QLineEdit *>("managementInstanceName");
        auto *versions = home->findChild<QComboBox *>("versionSelector");
        const auto operation = [tree] { return tree->findChild<QDialog *>("instanceOperationsDialog"); };
        auto *rename = tree->findChild<QAction *>("renameInstanceAction");
        auto *remove = tree->findChild<QAction *>("trashInstanceAction");
        auto *restore = tree->findChild<QAction *>("instanceTrashAction");
        QVERIFY(rename && remove && restore && versions && name);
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
        remove->trigger();
        dialog = operation();
        QVERIFY(dialog);
        QTRY_VERIFY(button(dialog, "confirmInstanceOperation")->isEnabled());
        button(dialog, "confirmInstanceOperation")->click();
        QTRY_VERIFY(!dialog);
        QCOMPARE(changed.size(), 2);
        QVERIFY(!moved.exists());
        QVERIFY(versions->findData("Renamed") < 0);
        restore->trigger();
        dialog = operation();
        QVERIFY(dialog);
        auto *entries = dialog->findChild<QTreeWidget *>("instanceTrashEntries");
        QTRY_COMPARE(entries->topLevelItemCount(), 1);
        entries->setCurrentItem(entries->topLevelItem(0));
        dialog->findChild<QLineEdit *>("instanceOperationName")->setText("Restored");
        button(dialog, "previewInstanceOperation")->click();
        QTRY_VERIFY(button(dialog, "confirmInstanceOperation")->isEnabled());
        button(dialog, "confirmInstanceOperation")->click();
        QTRY_VERIFY(!dialog);
        QCOMPARE(changed.size(), 3);
        QVERIFY(versions->findData("Restored") >= 0);
        const QDir restored(root.dotMinecraftDirectory.filePath("instances/Restored"));
        QCOMPARE(read(restored.filePath("saves/World/level.dat")), "my-world");
        QVERIFY(resources->selectInstance(restored.absolutePath()));
        QVERIFY(select(manage, "Restored"));
        const auto policy = manage->automation().policy(restored);
        QVERIFY(policy && policy->sync == au::SyncMode::Off);
        const auto dependency = std::ranges::find_if(root.versions, [](const Version &v) {
            return v.canUseForIndependentInstance() && v.spec.minecraftVersion == "1.20.4";
        });
        QVERIFY(dependency != root.versions.end());
        QVERIFY(!root.storeInstance("Solo", dependency->spec, false, *dependency, false));
        QVERIFY(!game.exists());
        auto beforeVersionChange = *policy;
        beforeVersionChange.beforeUpdate = true;
        QVERIFY(manage->automation().savePolicy(restored, beforeVersionChange));
        auto *version = manage->findChild<QComboBox *>("managementMinecraftVersion");
        auto *save = button(manage, "applyInstanceManagement");
        QVERIFY(version->findData("1.21.1") >= 0);
        version->setCurrentIndex(version->findData("1.21.1"));
        save->click();
        QVERIFY(!save->isEnabled());
        save->click();
        QTRY_VERIFY_WITH_TIMEOUT(save->isEnabled(), 12000);
        QCOMPARE(changed.size(), 4);
        QCOMPARE(QJsonDocument::fromJson(read(restored.filePath("zml/config.json"))).object()
                     .value("minecraftVersion").toString(), "1.21.1");
        const auto versionsBeforeWrite = lc::configurationVersions(restored);
        QVERIFY(versionsBeforeWrite && versionsBeforeWrite->size() == 1);
        const auto rollback = lc::previewRestore(restored, versionsBeforeWrite->first().path);
        QVERIFY(rollback && rollback->configurationOnly() && !rollback->changed().isEmpty());
        QCOMPARE(read(restored.filePath("saves/World/level.dat")), "my-world");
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
        QVERIFY(visit(manage));
        auto *entry = button(manage, "manageStorage");
        entry->click();
        entry->click();
