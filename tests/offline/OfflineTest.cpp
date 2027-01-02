#include "GameRunner/JniProcessGameRunner.hpp"
#include "GameRunner/NativeImageGameRunner.hpp"
#include "../../src/GameRunner/NativeImagePlan_p.hpp"
#include "Account/OAuth.hpp"
#include "Agent/AssistantSettings.hpp"
#include "AppContext/AppContext.hpp"
#include "AppContext/JvmScanner.hpp"
#include "AppContext/ServerBookmarks.hpp"
#include <QListWidget>
#include <QMessageBox>
#include <QTcpServer>
#include <QTcpSocket>
#include "GameRunner/OfflineLaunchController.hpp"
#include "Download/DownloadManager.hpp"
#include "InstallVersion/GameInstaller.hpp"
#include <QTimer>
#include "Gui/HomePage.hpp"
#include "Gui/ModUpdatesDialog.hpp"
#include "Gui/JavaRuntimeDialog.hpp"
#include "Gui/LaunchDiagnosticsDialog.hpp"
#include "Gui/ServerDialog.hpp"
#include "Agent/InstanceTools.hpp"
#include "GameInstance/InstanceLifecycle.hpp"
#include "CloudStorage/InstanceSync.hpp"
#include "../java-runtime/RuntimeFixture.hpp"
#include "Account/SkinService.hpp"
#include <QProcess>
#include <QStandardPaths>
#include <QFileDialog>
#include "Gui/LauncherPages.hpp"
#include "Gui/InstanceManagementPage.hpp"
#include "Gui/InstanceLifecycleDialog.hpp"
#include "Gui/InstalledModsModel.hpp"
#include "Gui/InstalledModsWidget.hpp"
#include "Gui/ResourceDownloadPage.hpp"
#include "../resources/MockApi.hpp"
#include <QBuffer>
#include <QPainter>
#include <QTableView>
#include <QTabWidget>
#include "InstallVersion/Modpack.hpp"
#include "Gui/InstanceTreeWidget.hpp"
#include "Gui/DownloadListWidget.hpp"
#include <QStackedWidget>
#include <QDialog>
#include <QAction>
#include <QTableWidget>
#include <QAbstractButton>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDragLeaveEvent>
#include <QDropEvent>
#include <QMimeData>
#include <QTreeWidget>
#include <QInputDialog>
#include "Gui/MainWindow.hpp"
#include "Gui/TabManager.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QCryptographicHash>
#include <QFileInfo>
#include <QLabel>
#include <QLineEdit>
#include <QLockFile>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QScrollBar>
#include <QSignalSpy>
#include <QSpinBox>
#include <QStackedLayout>
#include <QTabBar>
#include <QTemporaryDir>
#include <QToolButton>
#include <QtTest>
#include <archive.h>
#include <archive_entry.h>

namespace {
bool write(const QString &path, const QByteArray &bytes) {
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) return false;
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}
QByteArray read(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return {};
    return file.readAll();
}
QJsonObject descriptor(const QByteArray &bytes, const QString &path = {}) {
    QJsonObject result{{"sha1", QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha1).toHex())},
                        {"size", bytes.size()}};
    if (!path.isEmpty()) result.insert("path", path);
    return result;
}
bool nativeZip(const QString &path) {
    QByteArray data(4096, Qt::Uninitialized);
    size_t size = 0;
    auto *writer = archive_write_new();
    archive_write_set_format_zip(writer);
    bool ok = archive_write_open_memory(writer, data.data(), data.size(), &size) == ARCHIVE_OK;
    auto *entry = archive_entry_new();
    archive_entry_set_pathname(entry, "offline-native.txt");
    archive_entry_set_filetype(entry, AE_IFREG);
    archive_entry_set_perm(entry, 0644);
    archive_entry_set_size(entry, 6);
    ok &= archive_write_header(writer, entry) == ARCHIVE_OK;
    ok &= archive_write_data(writer, "native", 6) == 6;
    archive_entry_free(entry);
    ok &= archive_write_close(writer) == ARCHIVE_OK;
    archive_write_free(writer);
    return ok && write(path, data.first(size));
}
QByteArray archiveFiles(const QList<QPair<QString, QByteArray>> &files) {
    QByteArray bytes(4 * 1024 * 1024, Qt::Uninitialized);
    size_t size = 0;
    auto *writer = archive_write_new();
    archive_write_set_format_zip(writer);
    bool ok = archive_write_open_memory(writer, bytes.data(), bytes.size(), &size) == ARCHIVE_OK;
    for (const auto &file : files) {
        auto *entry = archive_entry_new();
        archive_entry_set_pathname(entry, file.first.toUtf8().constData());
        archive_entry_set_filetype(entry, AE_IFREG);
        archive_entry_set_perm(entry, 0644);
        archive_entry_set_size(entry, file.second.size());
        ok &= archive_write_header(writer, entry) == ARCHIVE_OK;
        ok &= archive_write_data(writer, file.second.constData(), file.second.size()) == file.second.size();
        archive_entry_free(entry);
    }
    ok &= archive_write_close(writer) == ARCHIVE_OK;
    archive_write_free(writer);
    return ok ? bytes.first(size) : QByteArray{};
}

}

class LaunchDownloads final : public DownloadManager {
public:
    QHash<QString, QByteArray> responses;
    QStringList requests;
    int delay = 0;
    DownloadTaskPtr download(QStringList urls, QString directory, QString fileName) override {
        requests.append(urls.first());
        auto task = DownloadTaskPtr::create(urls, directory, fileName);
        QTimer::singleShot(delay, this, [this, task] {
            const auto found = responses.constFind(task->urls().first());
            if (found == responses.cend() || !write(QDir(task->directory()).filePath(task->fileName()), *found)) {
                updateTask(task, DownloadTask::State::Failed, 0, 0, "fixture download failure");
                return;
            }
            updateTask(task, DownloadTask::State::Complete, found->size(), found->size());
        });
        return task;
    }
    void refreshTask(const DownloadTaskPtr &) override {}
};

class SnapshotProfile final : public Profile {
public:
    std::expected<LaunchAccount, QString> launchAccount() const override {
        LaunchAccount account;
        account.username = "Custom";
        account.uuid = OfflineProfile::uuidForName(account.username);
        return account;
    }
    QStringList getModernArguments() override { return {}; }
    QStringList getLegacyArguments() override { return {}; }
    void updateStatus() override {}
};

#include "../resources/GuiScenarios.hpp"
#include "AssistantScenarios.hpp"
#include "LauncherScenarios.hpp"
#include "../assistant-versions/VersionScenarios.hpp"
#include "../assistant-sessions/LauncherSessionScenario.hpp"
#include "../assistant-mods/LauncherModScenario.hpp"
#include "AssistantIntegrationScenario.hpp"
#include "../assistant-resources/LauncherResourceScenario.hpp"
#include "../assistant-downloads/LauncherDownloadScenario.hpp"

class OfflineTest : public QObject {
    Q_OBJECT
    std::unique_ptr<QTemporaryDir> root;
    std::unique_ptr<AppContext> context;
    std::optional<DotMinecraft> minecraft;
    QJsonObject metadata;
    MicrosoftOnlineProfile verified, profile;
    LaunchDownloads pageDownloads;

    QString javaHome() const { return qEnvironmentVariable("ZML_OFFLINE_RUNTIME", ZML_OFFLINE_JAVA); }
    QString clientPath() const { return minecraft->dotMinecraftDirectory.filePath("versions/base/base.jar"); }
    bool saveMetadata() {
        return write(minecraft->dotMinecraftDirectory.filePath("versions/base/base.json"), QJsonDocument(metadata).toJson());
    }
    Instance chosen() const {
        for (const auto &instance : minecraft->instances)
            if (instance.versionDirectory.dirName() == "child") return instance;
        return Instance(*context);
    }
    void configurePage(HomePage &page) {
        auto *versions = page.window()->findChild<QComboBox *>("versionSelector");
        QVERIFY(versions);
        QVERIFY(versions->findText("child") >= 0);
        versions->setCurrentIndex(versions->findText("child"));
        page.window()->findChild<QComboBox *>("javaSelector")->setEditText(javaHome());
    }
private slots:
    void init() {
        minecraft.reset();
        context.reset();
        root = std::make_unique<QTemporaryDir>();
        QVERIFY(root->isValid());
        context = std::make_unique<AppContext>(QDir(root->filePath("config")));
        const QDir game(root->filePath("minecraft 中文"));
        QVERIFY(game.mkpath("versions/base"));
        minecraft = DotMinecraft(*context);
        minecraft->dotMinecraftDirectory = game;
        const auto jar = read(QStringLiteral(ZML_OFFLINE_JAR));
        QVERIFY(!jar.isEmpty());
        QVERIFY(write(clientPath(), jar));
        const auto nativePath = game.filePath("libraries/test/native.jar");
        QVERIFY(nativeZip(nativePath));
        const auto nativeDescriptor = descriptor(read(nativePath), "test/native.jar");
        const QByteArray index = "{\"objects\":{}}";
        QVERIFY(write(game.filePath("assets/indexes/offline.json"), index));
        auto assetIndex = descriptor(index);
        assetIndex.insert("id", "offline");
        metadata = {{"id", "base"}, {"mainClass", "OfflineFixture"},
            {"javaVersion", QJsonObject{{"majorVersion", 8}}},
            {"downloads", QJsonObject{{"client", descriptor(jar)}}}, {"assetIndex", assetIndex},
            {"libraries", QJsonArray{QJsonObject{{"name", "test:native:1"},
                {"downloads", QJsonObject{{"classifiers", QJsonObject{{"natives-linux-64", nativeDescriptor},
                    {"natives-windows-64", nativeDescriptor}}}}},
                {"natives", QJsonObject{{"linux", "natives-linux-${arch}"}, {"windows", "natives-windows-${arch}"}}}}}},
            {"arguments", QJsonObject{{"game", QJsonArray{
                "--username", "${auth_player_name}", "--uuid", "${auth_uuid}",
                "--accessToken", "${auth_access_token}", "--userType", "${user_type}",
                "--version", "${version_name}", "--gameDir", "${game_directory}",
                "--assetsDir", "${assets_root}", "--nativesDir", "${natives_directory}", "--test-mode", "normal"}}}}};
        QVERIFY(saveMetadata());
        QVERIFY(write(game.filePath("versions/child/child.json"),
            "{\"id\":\"child\",\"inheritsFrom\":\"base\"}"));
        context->initializeInstances(*minecraft);
        QCOMPARE(minecraft->instances.size(), 2);
        for (auto &instance : minecraft->instances) instance.selectedJvm = javaHome();
        context->minecraftDirs.append(*minecraft);
        profile = verified;
        context->OnlineProfiles = {profile};
    }

    void initTestCase() {
        // 仅本地测试服务可返回这些模拟凭据。测试只运行临时目录里的 Java 测试类。
        authenticateFixture(true);
    }

private:
    void mockAuthentication(QTcpServer &server, MinecraftAuthSession &session, bool ownsGame, int expiresIn = 86400) {
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));
        connect(&server, &QTcpServer::newConnection, &server, [&server, ownsGame, expiresIn] {
            while (auto *socket = server.nextPendingConnection()) {
                auto buffer = std::make_shared<QByteArray>();
                connect(socket, &QTcpSocket::readyRead, socket, [socket, buffer, ownsGame, expiresIn] {
                    buffer->append(socket->readAll());
                    const int headerEnd = buffer->indexOf("\r\n\r\n");
                    if (headerEnd < 0) return;
                    const QByteArray head = buffer->left(headerEnd);
                    int contentLength = 0;
                    for (const auto &line : head.split('\n')) {
                        if (line.toLower().startsWith("content-length:"))
                            contentLength = line.mid(15).trimmed().toInt();
                    }
                    if (buffer->size() < headerEnd + 4 + contentLength) return;
                    const QString path = QString::fromLatin1(head.split('\n').first().split(' ').value(1));
                    QByteArray body;
                    if (path == "/token") {
                        body = R"({"access_token":"ms-access-new","refresh_token":"ms-refresh-rotated"})";
                    } else if (path == "/xbl") {
                        body = R"({"Token":"xbl-tok","NotAfter":"2099-01-01T00:00:00.000Z","DisplayClaims":{"xui":[{"uhs":"uhs-123"}]}})";
                    } else if (path == "/xsts") {
                        body = R"({"Token":"xsts-tok","NotAfter":"2099-01-01T00:00:00.000Z","DisplayClaims":{"xui":[{"uhs":"uhs-123","xid":"xuid-999"}]}})";
                    } else if (path == "/mclogin") {
                        body = QJsonDocument(QJsonObject{{"access_token", "mc-jwt-token"}, {"expires_in", expiresIn}}).toJson();
                    } else if (path == "/entitlements") {
                        body = ownsGame
                            ? R"({"items":[{"name":"product_minecraft"},{"name":"game_minecraft"}]})"
                            : R"({"items":[]})";
                    } else if (path == "/profile") {
                        body = R"({"id":"069a79f444e94726a5befca90e38aaf5","name":"Notch"})";
                    }
                    const QByteArray response =
                        "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: " +
                        QByteArray::number(body.size()) + "\r\n\r\n" + body;
                    socket->write(response);
                    socket->flush();
                    connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
                    socket->disconnectFromHost();
                });
            }
        });
        const QString base = QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort());
        session.setEndpoints({QUrl(base + "/token"), QUrl(base + "/xbl"), QUrl(base + "/xsts"),
                              QUrl(base + "/mclogin"), QUrl(base + "/entitlements"), QUrl(base + "/profile")});
    }

    void authenticateFixture(bool ownsGame, const QUuid &expectedId = {}, int expiresIn = 86400) {
        QTcpServer server;
        MinecraftAuthSession session;
        mockAuthentication(server, session, ownsGame, expiresIn);

        MicrosoftOnlineProfile seed;
        seed.uuid = expectedId;
        seed.refreshToken = "old-refresh";
        QSignalSpy failed(&session, &MinecraftAuthSession::failed);
        QSignalSpy ok(&session, &MinecraftAuthSession::authenticated);
        session.refresh(seed);
        if (!ownsGame || !expectedId.isNull()) {
            QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 5000);
            QVERIFY(failed.first().first().toString().contains(ownsGame ? QStringLiteral("UUID") : QStringLiteral("未拥有")));
            QVERIFY(ok.isEmpty());
            return;
        }
        QTRY_COMPARE_WITH_TIMEOUT(ok.count(), 1, 5000);
        QVERIFY(failed.isEmpty());
        const auto authed = ok.first().first().value<MicrosoftOnlineProfile>();
        QCOMPARE(authed.username, QStringLiteral("Notch"));
        QCOMPARE(authed.uuid.toString(QUuid::Id128), QStringLiteral("069a79f444e94726a5befca90e38aaf5"));
        QCOMPARE(authed.xuid, QStringLiteral("xuid-999"));
        QCOMPARE(authed.refreshToken, QStringLiteral("ms-refresh-rotated"));
        verified = authed;
        const auto launch = authed.launchAccount();
        QVERIFY(launch.has_value());
        QCOMPARE(launch->userType, QStringLiteral("msa"));
        QCOMPARE(launch->accessToken, QStringLiteral("mc-jwt-token"));
        QCOMPARE(launch->xuid, QStringLiteral("xuid-999"));
    }

private slots:
    void integrationInstances() { launcher_test::Scenario(*context, *minecraft, metadata, javaHome()).instances(); }
    void integrationStorage() { launcher_test::Scenario(*context, *minecraft, metadata, javaHome()).storage(); }
    void integrationDownloads() { launcher_test::Scenario(*context, *minecraft, metadata, javaHome()).downloadsPage(); }
    void integrationAutomation() { launcher_test::Scenario(*context, *minecraft, metadata, javaHome()).automation(); }
    void integrationSessions() { launcher_test::Scenario(*context, *minecraft, metadata, javaHome()).sessions(); }
    void integrationResourceInstall() { launcher_test::Scenario(*context, *minecraft, metadata, javaHome()).resourceInstall(); }
    void integrationRecovery() { launcher_test::Scenario(*context, *minecraft, metadata, javaHome()).recovery(); }
    void integrationModProtection() { launcher_test::Scenario(*context, *minecraft, metadata, javaHome()).modProtection(); }
    void integrationPinnedMigration() { launcher_test::Scenario(*context, *minecraft, metadata, javaHome()).pinnedMigration(); }
    void integrationPacks() { launcher_test::Scenario(*context, *minecraft, metadata, javaHome()).packs(); }
    void integrationSources() { launcher_test::Scenario(*context, *minecraft, metadata, javaHome()).sources(); }
    void integrationSettings() { launcher_test::Scenario(*context, *minecraft, metadata, javaHome()).settings(); }
    void integrationSettingsDrafts_data() {
        QTest::addColumn<bool>("initialized");
        QTest::newRow("configured") << true;
        QTest::newRow("first-setup") << false;
    }
    void integrationSettingsDrafts() {
        QFETCH(bool, initialized);
        const QDir oldJava(root->filePath("jdk17")), keptJava(root->filePath("jdk21"));
        createGraalVM(oldJava, 17);
        createGraalVM(keptJava, 21);
        const auto runtimes = JvmScanner::scan({oldJava.path(), keptJava.path()});
        QCOMPARE(runtimes.size(), 2);
        auto initial = context->settings;
        initial.defaultDirectory = minecraft->dotMinecraftDirectory.absolutePath();
        initial.scanJavaOnStartup = false;
        initial.preferredJava = oldJava.canonicalPath();
        if (initialized)
            QVERIFY(context->saveLauncherSetup(initial, runtimes, *minecraft));
        else
            QVERIFY(context->saveJavaSettings(initial, runtimes));
        QCOMPARE(context->settings.initialized, initialized);
        {
            launcher_test::Scenario app(*context, *minecraft, metadata, keptJava.path());
            QVERIFY(app.open() && app.visit(app.settingsPage));
            auto *page = app.settingsPage;
            auto *nav = page->findChild<QListWidget *>("settingsNavigation");
            auto *language = page->findChild<QComboBox *>("launcherLanguage");
            auto *apply = app.button(page, "settingsApply");
            QVERIFY(nav && language);
            if (!initialized) {
                auto *options = page->findChild<QToolButton *>("setupOptions");
                QVERIFY(options && options->isVisible());
                options->click();
            }
            QVERIFY(language->isVisible() && language->isEnabled());
            language->setCurrentIndex(language->findData("zh_CN"));
            QCOMPARE(page->pendingPageKeys(), QStringList{"general"});
            QTest::keyClick(nav, Qt::Key_Right);
            QCOMPARE(page->currentPageKey(), "java");
            auto *list = page->findChild<QListWidget *>("javaCandidates");
            auto *preferred = page->findChild<QComboBox *>("defaultJavaSelector");
            QVERIFY(list && preferred && list->currentItem());
            QCOMPARE(list->count(), 2);
            QCOMPARE(list->currentItem()->data(Qt::UserRole).toString(), oldJava.canonicalPath());
            auto *remove = app.button(page, "removeRuntime");
            QVERIFY(remove->isVisible() && remove->isEnabled() && preferred->isEnabled());
            QTest::mouseClick(remove, Qt::LeftButton);
            preferred->setCurrentIndex(preferred->findData(keptJava.canonicalPath()));
            QCOMPARE(page->pendingPageKeys(), (QStringList{"general", "java"}));
            QCOMPARE(context->jvmList.size(), 2);
            QVERIFY(apply->isVisible() && apply->isEnabled());
            QTest::mouseClick(apply, Qt::LeftButton);
            QCOMPARE(page->pendingPageKeys(), QStringList{"general"});
            // Java 单独落盘，不提交常规草稿，也不替用户完成首次设置。
            AppContext afterJava(context->launcherProfileDir);
            QCOMPARE(afterJava.settings.initialized, initialized);
            QCOMPARE(afterJava.requireInit, !initialized);
            QCOMPARE(afterJava.settings.language, "system");
            QCOMPARE(afterJava.settings.preferredJava, keptJava.canonicalPath());
            QCOMPARE(afterJava.jvmList.size(), 1);
            QCOMPARE(afterJava.jvmList.front().path.absolutePath(), keptJava.canonicalPath());
            QTest::keyClick(nav, Qt::Key_Left);
            QCOMPARE(page->currentPageKey(), "general");
            QCOMPARE(language->currentData().toString(), "zh_CN");
            auto *save = initialized ? apply : app.button(page, "saveLauncherSettings");
            QVERIFY(save->isVisible() && save->isEnabled());
            QTest::mouseClick(save, Qt::LeftButton);
            QVERIFY(page->pendingPageKeys().isEmpty());
            QVERIFY(app.downloads.attempts.isEmpty());
            QVERIFY(app.window->close());
        }

        AppContext restored(context->launcherProfileDir);
        QVERIFY(restored.settings.initialized && !restored.requireInit);
        QCOMPARE(restored.settings.language, "zh_CN");
        QCOMPARE(restored.settings.preferredJava, keptJava.canonicalPath());
        QCOMPARE(restored.jvmList.size(), 1);
        QCOMPARE(restored.jvmList.front().path.absolutePath(), keptJava.canonicalPath());
        QVERIFY(!restored.minecraftDirs.isEmpty());
        launcher_test::Scenario reopened(restored, restored.minecraftDirs.front(), metadata, keptJava.path());
        QVERIFY(reopened.open() && reopened.visit(reopened.settingsPage));
        auto *page = reopened.settingsPage;
        auto *language = page->findChild<QComboBox *>("launcherLanguage");
        QVERIFY(language && language->isVisible());
        QCOMPARE(language->currentData().toString(), "zh_CN");
        QVERIFY(page->selectPage("java"));
        auto *list = page->findChild<QListWidget *>("javaCandidates");
        QVERIFY(list && list->isVisible());
        QCOMPARE(list->count(), 1);
        QCOMPARE(list->item(0)->data(Qt::UserRole).toString(), keptJava.canonicalPath());

        // 同一字段在编辑期间由共享服务写入，提交旧草稿时必须提示冲突。
        QVERIFY(page->selectPage("general"));
        language->setCurrentIndex(language->findData("system"));
        auto *apply = reopened.button(page, "settingsApply");
        QVERIFY(apply->isVisible() && apply->isEnabled());
        auto latest = restored.settings;
        latest.language = "en";
        QVERIFY(restored.saveLauncherSettings(latest));
        QTest::mouseClick(apply, Qt::LeftButton);
        auto *status = page->findChild<QLabel *>("generalSettingsStatus");
        QVERIFY(status && status->isVisible() && status->text().contains("常规设置已在其他位置更改"));
        QVERIFY(!apply->isEnabled());
        QCOMPARE(page->pendingPageKeys(), QStringList{"general"});
        QCOMPARE(language->currentData().toString(), "system");
        QCOMPARE(restored.settings.language, "en");
        QCOMPARE(AppContext(restored.launcherProfileDir).settings.language, "en");
        QVERIFY(reopened.downloads.attempts.isEmpty());
    }
    void assistantSessions() {
        launcher_test::Scenario scenario(*context, *minecraft, metadata, javaHome());
        launcher_test::chatSessions(scenario);
    }
    void assistantWorkflow_data() {
        QTest::addColumn<bool>("english");
        QTest::newRow("zh") << false;
#ifdef ZML_OFFLINE_TRANSLATIONS
        QTest::newRow("en") << true;
#endif
    }
    void assistantWorkflow() {
        QFETCH(bool, english);
        LauncherTranslations translations;
        translations.install(english ? "en" : "zh_CN");
        launcher_test::Scenario scenario(*context, *minecraft, metadata, javaHome());
        launcher_test::assistantWorkflow(scenario, english);
    }
    void assistantDownloads_data() { assistantWorkflow_data(); }
    void assistantNavigation_data() { assistantWorkflow_data(); }
    void assistantNavigation() {
        QFETCH(bool, english);
        LauncherTranslations translations;
        translations.install(english ? "en" : "zh_CN");
        launcher_test::Scenario scenario(*context, *minecraft, metadata, javaHome());
        launcher_test::assistantNavigation(scenario, english);
    }
    void assistantDownloads() {
        QFETCH(bool, english);
        LauncherTranslations translations;
        translations.install(english ? "en" : "zh_CN");
        launcher_test::Scenario scenario(*context, *minecraft, metadata, javaHome());
        launcher_test::assistantDownloads(scenario, english);
    }
    void assistantTaskResults() {
        launcher_test::Scenario scenario(*context, *minecraft, metadata, javaHome());
        launcher_test::assistantTaskResults(scenario);
    }
    void assistantVersionOptions() {
        launcher_test::Scenario app(*context, *minecraft, metadata, javaHome());
        version_test::options(app);
    }
    void assistantVersionRuntime() {
        launcher_test::Scenario app(*context, *minecraft, metadata, javaHome());
        version_test::runtime(app);
    }
    void assistantVersionJava() {
        launcher_test::Scenario app(*context, *minecraft, metadata, javaHome());
        version_test::java(app);
    }
    void assistantVersionRepair() {
        launcher_test::Scenario app(*context, *minecraft, metadata, javaHome());
        version_test::repair(app);
    }
    void assistantVersionInstall() {
        launcher_test::Scenario app(*context, *minecraft, metadata, javaHome());
        version_test::install(app);
    }
    void assistantVersionSafety() {
        launcher_test::Scenario app(*context, *minecraft, metadata, javaHome());
        version_test::safety(app);
    }
    void assistantVersionBound() {
        launcher_test::Scenario app(*context, *minecraft, metadata, javaHome());
        version_test::bound(app);
    }
    void assistantVersionCustomClient() {
        launcher_test::Scenario app(*context, *minecraft, metadata, javaHome());
        version_test::customClient(app);
    }
    void assistantVersionClientRace() {
        launcher_test::Scenario app(*context, *minecraft, metadata, javaHome());
        version_test::clientRace(app);
    }
    void assistantVersionInterrupt() {
        launcher_test::Scenario app(*context, *minecraft, metadata, javaHome());
        version_test::interrupt(app);
    }
    void assistantVersionDrift() {
        launcher_test::Scenario app(*context, *minecraft, metadata, javaHome());
        version_test::drift(app);
    }
    void assistantVersionAssets() {
        launcher_test::Scenario app(*context, *minecraft, metadata, javaHome());
        version_test::assets(app);
    }
    void assistantVersionLoaders() {
        launcher_test::Scenario app(*context, *minecraft, metadata, javaHome());
        version_test::loaders(app);
    }
    void assistantVersionChat_data() { assistantWorkflow_data(); }
    void assistantVersionChat() {
        QFETCH(bool, english);
        LauncherTranslations translations;
        translations.install(english ? "en" : "zh_CN");
        launcher_test::Scenario app(*context, *minecraft, metadata, javaHome());
        version_test::chat(app, english);
    }
    void assistantInstances() {
        LaunchDownloads downloads;
        AssistantScenarios::lifecycle(*context, downloads, chosen().directory);
    }

    void assistantMods() {
        launcher_test::Scenario scenario(*context, *minecraft, metadata, javaHome());
        launcher_test::assistantMods(scenario);
    }
    void assistantResources_data() {
        QTest::addColumn<bool>("english");
        QTest::newRow("zh") << false;
#ifdef ZML_OFFLINE_TRANSLATIONS
        QTest::newRow("en") << true;
#endif
    }
    void assistantResources() {
        QFETCH(bool, english);
        LauncherTranslations translations;
        translations.install(english ? "en" : "zh_CN");
        launcher_test::Scenario scenario(*context, *minecraft, metadata, javaHome());
        launcher_test::assistantResources(scenario, english);
    }
    void assistantModrinth() {
        launcher_test::Scenario scenario(*context, *minecraft, metadata, javaHome());
        launcher_test::assistantModrinth(scenario);
    }

    void assistantRuntime() {
        auto arguments = metadata["arguments"].toObject();
        auto game = arguments["game"].toArray();
        game.replace(game.size() - 1, "assistant");
        arguments.insert("game", game);
        metadata.insert("arguments", arguments);
        QVERIFY(saveMetadata());
        context->initializeInstances(*minecraft);
        for (auto &instance : minecraft->instances) instance.selectedJvm = javaHome();
        context->minecraftDirs = {*minecraft};
        context->settings.defaultAccount = profile.uuid.toString(QUuid::Id128);
        LaunchDownloads downloads;
        AssistantScenarios::runtime(*context, downloads, chosen().directory);
    }

    void assistantDiagnostics() {
        using namespace zml::agent;
        auto &directory = context->minecraftDirs.first();
        directory.launchMode = "jni";
        for (auto &instance : directory.instances) {
            instance.jvmArguments = {JvmArgConfig{{"-Xmx512M"}}, JvmArgConfig{{"-Xms1G"}},
                                     JvmArgConfig{{"-Dprivate=never-disclose"}}};
        }
        const auto targets = instanceTargets(*context);
        QCOMPARE(targets.size(), 2);
        QMap<QString, ToolSpec> tools;
        for (const auto &target : targets)
            if (target.name == "child")
                for (const auto &tool : instanceTools(target))
                    tools.insert(tool.name, tool);
        for (const auto name : {"check_java", "check_installation", "list_resources", "instance_history",
                                "sync_status", "manage_mod"})
            QVERIFY2(tools.contains(name), name);
        const auto info = tools["instance_info"].invoke({});
        QCOMPARE(info["launchMode"].toString(), "jni");
        QVERIFY(info["versionLoaded"].toBool());
        const auto java = tools["check_java"].invoke({});
        QCOMPARE(java["requiredMajor"].toInt(), 8);
        QCOMPARE(java["jvmOptions"].toObject()["maximumMiB"].toInt(), 512);
        QVERIFY(!java["jvmOptions"].toObject()["warnings"].toArray().isEmpty());
        const auto bytes = QJsonDocument(java).toJson();
        QVERIFY(!bytes.contains("never-disclose") && !bytes.contains(javaHome().toUtf8()));
        const auto valid = tools["check_installation"].invoke({});
        QVERIFY2(valid["total"].toInt() > 0, qPrintable(valid["error"].toString()));
        QCOMPARE(valid["missingOrInvalid"].toInt(), 0);
        QVERIFY(QFile::remove(clientPath()));
        const auto invalid = tools["check_installation"].invoke({});
        QVERIFY(invalid["missingOrInvalid"].toInt() > 0);
        QVERIFY(!QFile::exists(clientPath()) && !invalid["downloaded"].toBool());
        QVERIFY(!QJsonDocument(invalid).toJson().contains(root->path().toUtf8()));
        const QDir game = chosen().directory;
        const auto list = tools.value("list_resources");
        QVERIFY(!list.invoke({})["originRecorded"].toBool());
        QVERIFY(write(game.filePath("zml/modpack.json"),
            R"({"schema":1,"name":"Pack","version":"1","source":"modrinth","files":{"sensitive":{}}})"));
        const auto pack = list.invoke({});
        QCOMPARE(pack["trackedFiles"].toInt(), 1);
        QVERIFY(!QJsonDocument(pack).toJson().contains("sensitive"));
        QVERIFY(write(game.filePath("resourcepacks/Test/pack.mcmeta"), "{}"));
        QVERIFY(write(game.filePath("saves/World/level.dat"), "world-data"));
        QVERIFY(write(game.filePath("saves/World/datapacks/Test/pack.mcmeta"), "{}"));
        QCOMPARE(list.invoke({{"kind", "resources"}})["total"].toInt(), 1);
        const auto worlds = list.invoke({{"kind", "worlds"}})["items"].toArray();
        QCOMPARE(worlds.size(), 1);
        const auto ref = worlds.first().toObject()["worldRef"].toString();
        QVERIFY(!ref.isEmpty());
        QCOMPARE(list.invoke({{"kind", "datapacks"}, {"worldRef", ref}})["total"].toInt(), 1);
        QVERIFY(list.invoke({{"kind", "datapacks"}, {"worldRef", "../other"}}).contains("error"));
        const auto sync = tools.value("sync_status");
        QVERIFY(!sync.invoke({})["bound"].toBool());
        const QJsonObject binding{{"format", 1}, {"account", QUuid::createUuid().toString()},
            {"channel", QUuid::createUuid().toString()}, {"destination", QString(64, 'a')},
            {"worlds", true}, {"mods", false}, {"manifest", true}};
        QVERIFY(write(game.filePath("zml/cloud-sync.json"), QJsonDocument(binding).toJson()));
        const auto status = sync.invoke({});
        QVERIFY(status["bound"].toBool() && status["worlds"].toBool() && !status["remoteChecked"].toBool());
        QVERIFY(!status.contains("account") && !status.contains("channel") && !status.contains("destination"));
        const auto history = tools.value("instance_history");
        const auto config = game.filePath("config/demo.json");
        QVERIFY(write(config, R"({"brightness":1})"));
        auto saved = zml::lifecycle::createConfigurationVersion(game, "do-not-send-label");
        if (!saved) QFAIL(qPrintable(saved.error()));
        QVERIFY(write(config, R"({"brightness":2})"));
        const auto versions = history.invoke({});
        QCOMPARE(versions["total"].toInt(), 1);
        QVERIFY(!QJsonDocument(versions).toJson().contains("do-not-send-label"));
        const auto from = versions["items"].toArray().first().toObject()["ref"].toString();
        QVERIFY(!from.isEmpty());
        const auto diff = history.invoke({{"action", "compare"}, {"from", from}});
        QVERIFY(diff["counts"].toObject()["modified"].toInt() > 0);
        QVERIFY(!QJsonDocument(diff).toJson().contains("brightness"));
        const auto preview = history.invoke({{"action", "restore_preview"}, {"from", from}});
        QVERIFY(preview["previewOnly"].toBool() && preview["configurationOnly"].toBool());
        QCOMPARE(read(config), QByteArray(R"({"brightness":2})"));
        QVERIFY(history.invoke({{"action", "compare"}, {"from", "fake"}}).contains("error"));
        auto full = zml::lifecycle::createSnapshot(game, "private-full-label");
        if (!full) QFAIL(qPrintable(full.error()));
        const auto snapshots = history.invoke({{"action", "snapshots"}});
        QCOMPARE(snapshots["total"].toInt(), 1);
        QVERIFY(!QJsonDocument(snapshots).toJson().contains("private-full-label"));
        const auto fullRef = snapshots["items"].toArray().first().toObject()["ref"].toString();
        QVERIFY(write(game.filePath("saves/World/level.dat"), "changed-world-data"));
        const auto worldDiff = history.invoke({{"action", "compare"}, {"from", fullRef}});
        QVERIFY(worldDiff["counts"].toObject()["modified"].toInt() > 0);
        const auto detail = QJsonDocument(worldDiff).toJson();
        QVERIFY(!detail.contains("level.dat") && !detail.contains("world-data") && !detail.contains(root->path().toUtf8()));
        QVERIFY(history.invoke({{"action", "compare"}, {"from", fullRef}, {"to", from}}).contains("error"));
    }

    void javaRuntimeConsent() {
        LaunchDownloads downloads;
        context->settings.scanJavaOnStartup = false;
        HomePage page(*context, downloads);
        page.resize(1100, 700);
        page.show();
        configurePage(page);
        auto *controller = page.findChild<OfflineLaunchController *>();
        auto *launch = page.findChild<QPushButton *>("launchGame");
        auto *selector = page.findChild<QComboBox *>("javaSelector");
        QSignalSpy done(controller, &OfflineLaunchController::finished);
        QSignalSpy requests(controller, &OfflineLaunchController::javaRequired);
        // 即便缺少 Java，也先拒绝没有通过微软验证的启动快照。
        auto instance = chosen();
        instance.selectedJvm.clear();
        controller->start(*minecraft, instance, SnapshotProfile{});
        QCOMPARE(done.count(), 1);
        QVERIFY(requests.isEmpty());
        QVERIFY(downloads.requests.isEmpty());
        selector->setEditText({});
        QTest::mouseClick(launch, Qt::LeftButton);
        QPointer<JavaRuntimeDialog> dialog = page.findChild<JavaRuntimeDialog *>();
        QVERIFY(dialog && dialog->isVisible());
        QVERIFY(downloads.requests.isEmpty());
        auto *start = dialog->findChild<QPushButton *>("startRuntimeInstall");
        auto *status = dialog->findChild<QLabel *>("runtimeInstallStatus");
        QTest::mouseClick(start, Qt::LeftButton);
        QTRY_VERIFY(status->text().contains("清单失败"));
        QVERIFY(!status->text().contains("fixture download failure"));
        QCOMPARE(downloads.requests.size(), 1);
        QVERIFY(start->isEnabled());
        const auto target = zml::java::targetFor(*context, 8);
        QVERIFY(target);
        const auto package = JavaFixture::archiveBytes(*target, JavaFixture::files(*target));
        const auto entry = JavaFixture::entry(*target, package);
        downloads.responses[target->manifestUrl()] = JavaFixture::manifest(entry);
        downloads.responses[JavaFixture::url(entry)] = package;
        downloads.delay = 250;
        QTest::mouseClick(start, Qt::LeftButton);
        QTRY_COMPARE(downloads.requests.size(), 2);
        QVERIFY(!start->isEnabled());
        controller->stop();
        QTRY_VERIFY(!dialog);
        QCOMPARE(done.count(), 2);
        QCOMPARE(controller->phase(), OfflineLaunchController::Phase::Idle);
        const auto runtimeRoot = zml::java::runtimeRoot(*context);
        QTRY_VERIFY(runtimeRoot.entryList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden).isEmpty());
        QCOMPARE(downloads.requests.size(), 2);
        QVERIFY(context->jvmList.isEmpty());
        QVERIFY(!QFile::exists(context->javaConfig));
        QVERIFY(launch->isEnabled());
    }

    void javaRuntimeLaunch_data() {
        QTest::addColumn<bool>("useOverride");
        QTest::newRow("minimum") << false;
        QTest::newRow("exact") << true;
    }

    void javaRuntimeLaunch() {
        QFETCH(bool, useOverride);
        // 使用本机构建 JDK 的最小运行时。模拟下载链路不执行从网络取得的代码。
        const QDir jdk(QStringLiteral(ZML_OFFLINE_JAVA));
        const auto local = JvmScanner::inspect(jdk);
        QVERIFY(local);
        const int major = JvmScanner::parseMajorVersion(local->version);
        const auto target = zml::java::targetFor(*context, major);
        QVERIFY(target);
        if (target->major != major) QSKIP("Local JDK does not match a supported runtime release line");
        const auto jlink = QStandardPaths::findExecutable("jlink", {jdk.filePath("bin")});
        if (jlink.isEmpty()) QSKIP("Local JDK does not include jlink");
        QProcess process;
        process.setWorkingDirectory(root->path());
        process.start(jlink, {"--add-modules", "java.base", "--no-header-files", "--no-man-pages",
                              "--strip-debug", "--output", "fixture-jre"});
        QVERIFY(process.waitForFinished(45000));
        QCOMPARE(process.exitCode(), 0);
        QVERIFY(write(root->filePath("fixture-jre/release"), JavaFixture::files(*target, 0).first().bytes));
        const bool windows = target->os == "windows";
        const auto filename = windows ? QStringLiteral("test.zip") : QStringLiteral("test.tar.gz");
        QStringList arguments{"-E", "tar", windows ? "cf" : "czf", filename};
        if (windows) arguments << "--format=zip";
        arguments << "fixture-jre";
        process.start("cmake", arguments);
        QVERIFY(process.waitForFinished(30000));
        QCOMPARE(process.exitCode(), 0);
        const auto archive = read(root->filePath(filename));
        QVERIFY(!archive.isEmpty());
        const auto entry = JavaFixture::entry(*target, archive, 0);
        LaunchDownloads downloads;
        downloads.responses[target->manifestUrl()] = JavaFixture::manifest(entry);
        downloads.responses[JavaFixture::url(entry)] = archive;
        metadata["javaVersion"] = QJsonObject{{"majorVersion", useOverride ? major + 1 : major}};
        QVERIFY(saveMetadata());
        if (useOverride) {
            const QJsonObject config{{"requireJavaOverride", QJsonArray{16, major}}};
            QVERIFY(write(chosen().directory.filePath("zml/version.json"), QJsonDocument(config).toJson()));
            context->initializeInstances(*minecraft);
            context->minecraftDirs.first() = *minecraft;
        }
        context->settings.scanJavaOnStartup = false;
        HomePage page(*context, downloads);
        page.resize(1100, 700);
        page.show();
        configurePage(page);
        auto *selector = page.findChild<QComboBox *>("javaSelector");
        selector->setEditText({});
        auto *launch = page.findChild<QPushButton *>("launchGame");
        auto *controller = page.findChild<OfflineLaunchController *>();
        auto *logs = page.findChild<QPlainTextEdit *>("gameLog");
        QSignalSpy done(controller, &OfflineLaunchController::finished);
        QSignalSpy requests(controller, &OfflineLaunchController::javaRequired);
        QVERIFY(launch->isEnabled());
        QTest::mouseClick(launch, Qt::LeftButton);
        QCOMPARE(controller->phase(), OfflineLaunchController::Phase::InstallingJava);
        QPointer<JavaRuntimeDialog> dialog = page.findChild<JavaRuntimeDialog *>();
        QVERIFY(dialog && dialog->isVisible());
        QCOMPARE(dialog->findChild<QComboBox *>("runtimeMajor")->currentData().toInt(), major);
        QVERIFY(downloads.requests.isEmpty());
        dialog->findChild<QPushButton *>("cancelRuntimeInstall")->click();
        QTRY_VERIFY(!dialog);
        QCOMPARE(done.count(), 1);
        QCOMPARE(controller->phase(), OfflineLaunchController::Phase::Idle);
        QVERIFY(downloads.requests.isEmpty());
        context->settings.autoInstallJava = true;
        context->settings.autoUpdateJava = true;
        QTest::mouseClick(launch, Qt::LeftButton);
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 2, 20000);
        QCOMPARE(done.last().first().toInt(), 0);
        QVERIFY(logs->toPlainText().contains("AUTH_OK Notch"));
        QCOMPARE(downloads.requests, (QStringList{target->manifestUrl(), JavaFixture::url(entry)}));
        QCOMPARE(context->jvmList.size(), 1);
        const auto installed = context->jvmList.first().path;
        QCOMPARE(selector->findData(installed.absolutePath()), 1);
        QVERIFY(context->settings.preferredJava.isEmpty());
        QVERIFY(context->minecraftDirs.first().instances.at(page.findChild<QComboBox *>("versionSelector")->currentIndex()).selectedJvm.isEmpty());
        QTest::mouseClick(launch, Qt::LeftButton);
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 3, 10000);
        QCOMPARE(done.last().first().toInt(), 0);
        QCOMPARE(downloads.requests.size(), 2);
        // 更新服务不可用时，仍可使用旧安装。手动指定后不再触发自动更新。
        const auto path = installed.filePath(".zml-runtime.json");
        auto marker = QJsonDocument::fromJson(read(path)).object();
        marker.insert("checked", 1);
        QVERIFY(write(path, QJsonDocument(marker).toJson()));
        downloads.responses.clear();
        QTest::mouseClick(launch, Qt::LeftButton);
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 4, 10000);
        QCOMPARE(done.last().first().toInt(), 0);
        QCOMPARE(downloads.requests.size(), 3);
        QVERIFY(logs->toPlainText().contains("更新失败"));
        selector->setEditText(installed.absolutePath());
        QTest::mouseClick(launch, Qt::LeftButton);
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 5, 10000);
        QCOMPARE(done.last().first().toInt(), 0);
        QCOMPARE(downloads.requests.size(), 3);
        selector->setEditText(root->filePath("missing-manual-java"));
        QTest::mouseClick(launch, Qt::LeftButton);
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 6, 10000);
        QCOMPARE(done.last().first().toInt(), -1);
        QCOMPARE(downloads.requests.size(), 3);
        QCOMPARE(requests.count(), 3);
        // 同一次更新服务故障中，损坏的旧安装不能交给游戏。
        selector->setEditText({});
        QVERIFY(write(installed.filePath("extra-file"), "unexpected"));
        QSignalSpy failed(controller, &OfflineLaunchController::failed);
        QTest::mouseClick(launch, Qt::LeftButton);
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 7, 10000);
        QCOMPARE(done.last().first().toInt(), -1);
        QCOMPARE(failed.size(), 1);
        const auto verificationError = failed.first().first().toString();
        QVERIFY(verificationError.contains("Java 未通过校验"));
        QVERIFY(verificationError.contains("设置 → Java 运行时"));
        QCOMPARE(downloads.requests.size(), 4);
        // 提供同主版本的新补丁，走首页的自动更新入口。之前的目录仍保留。
        QVERIFY(write(root->filePath("fixture-jre/release"), JavaFixture::files(*target, 1).first().bytes));
        process.start("cmake", arguments);
        QVERIFY(process.waitForFinished(30000));
        QCOMPARE(process.exitCode(), 0);
        const auto next = read(root->filePath(filename));
        const auto patch = JavaFixture::entry(*target, next, 1);
        downloads.responses[target->manifestUrl()] = JavaFixture::manifest(patch);
        downloads.responses[JavaFixture::url(patch)] = next;
        QTest::mouseClick(launch, Qt::LeftButton);
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 8, 20000);
        QCOMPARE(done.last().first().toInt(), 0);
        QCOMPARE(downloads.requests.size(), 6);
        QCOMPARE(downloads.requests.last(), JavaFixture::url(patch));
        QCOMPARE(context->jvmList.size(), 2);
        QCOMPARE(context->findCompatibleJvm(major)->version, JavaFixture::version(*target, 1));
        QVERIFY(installed.exists("extra-file"));
        QVERIFY(logs->toPlainText().contains("AUTH_OK Notch"));
    }

    void settingsFailures() {
        QVERIFY(QDir().mkpath(context->launcherConfig));
        auto preferences = context->settings;
        preferences.defaultLaunchMode = "jni";
        QVERIFY(!context->saveLauncherSettings(preferences));
        QVERIFY(context->requireInit);
        QCOMPARE(context->settings.defaultLaunchMode, "process");
        auto changedRoot = *minecraft;
        changedRoot.launchMode = "jni";
        preferences.defaultDirectory = changedRoot.dotMinecraftDirectory.absolutePath();
        const auto runtimes = JvmScanner::scan({javaHome()});
        QVERIFY(!runtimes.isEmpty());
        QVERIFY(!context->saveLauncherSetup(preferences, runtimes, changedRoot));
        QVERIFY(!QFileInfo::exists(context->dotMinecraftConfig));
        QVERIFY(!QFileInfo::exists(context->javaConfig));
        QCOMPARE(context->minecraftDirs.first().launchMode, "process");
        QVERIFY(context->requireInit);
        QVERIFY(QDir().mkpath(context->javaConfig));
        QVERIFY(!context->saveLauncherSetup(preferences, runtimes, changedRoot));
        QVERIFY(context->jvmList.isEmpty());
        auto instance = chosen();
        QVERIFY(QDir().mkpath(instance.jvmArgsConfigPath()));
        QVERIFY(!instance.saveJvmArguments({JvmArgConfig{{"-Xmx4G"}}}));
        QVERIFY(instance.jvmArguments.isEmpty());
        instance.selectedOnlineAccount = QUuid::createUuid().toString(QUuid::Id128);
        QVERIFY(instance.saveConfig());
        HomePage page(*context, pageDownloads);
        configurePage(page);
        QCOMPARE(page.findChild<QComboBox *>("onlineAccountSelector")->currentIndex(), -1);
        QVERIFY(!page.findChild<QPushButton *>("launchGame")->isEnabled());
        auto *launchHint = page.findChild<QLabel *>("launchHint");
        QVERIFY(launchHint && !launchHint->isHidden());
        QVERIFY(launchHint->text().contains("启动设置") && launchHint->text().contains("选择微软账号"));
        const auto before = read(instance.config);
        QVERIFY(QDir().mkpath(context->dotMinecraftConfig));
        page.findChild<QComboBox *>("onlineAccountSelector")->setCurrentIndex(0);
        QVERIFY(launchHint->isHidden());
        page.findChild<QPushButton *>("saveLaunchSettings")->click();
        QVERIFY(page.findChild<QLabel *>("launchSettingsStatus")->text().contains("未能保存启动设置"));
        QCOMPARE(read(instance.config), before);
        QCOMPARE(context->minecraftDirs.first().launchMode, "process");

        const auto first = root->filePath("existing.json");
        const auto next = root->filePath("new.json");
        const auto last = root->filePath("other.json");
        QVERIFY(write(first, "original"));
        ConfigWriteBatch batch;
        QVERIFY(batch.stage(first, "replacement"));
        QVERIFY(batch.stage(next, "new"));
        QVERIFY(batch.stage(last, "proposed"));
        QVERIFY(write(last, "concurrent"));
        QVERIFY(!batch.commit());
        QCOMPARE(read(first), "original");
        QVERIFY(!QFileInfo::exists(next));
        QCOMPARE(read(last), "concurrent");
        ArrayConfigManager<MicrosoftOnlineProfile> accounts(last, context->OnlineProfiles);
        QVERIFY(!accounts.stage(batch));
    }

    void instanceLifecycleCopyUi() {
        const auto game = minecraft->dotMinecraftDirectory;
        QVERIFY(write(game.filePath("versions/child/saves/World/level.dat"), "sample"));
        QVERIFY(minecraft->selectInstance("child"));
        LaunchDownloads downloads;
        GameInstaller service(downloads, nullptr, false);
        service.completedManifests.set();
        TabManager tabs;
        tabs.createTab("首页", new QWidget);
        auto *page = new InstanceManagementPage(*context, service);
        tabs.createTab("实例管理", page);
        MainWindow window(tabs);
        window.show();
        tabs.selectTab(page);
        auto *sections = page->findChild<QTabWidget *>("managementTabs");
        auto *tools = page->findChild<QScrollArea *>("manageInstanceLifecycle");
        QVERIFY(sections && tools && sections->isTabEnabled(sections->indexOf(tools)));
        QSignalSpy changes(page, &InstanceManagementPage::instancesChanged);
        sections->setCurrentWidget(tools);
        QPointer<QDialog> dialog = tools->findChild<InstanceLifecycleDialog *>();
        QVERIFY(dialog && dialog->isVisible() && !dialog->isWindow());
        auto *copy = dialog->findChild<QPushButton *>("lifecycleCopy");
        auto *status = dialog->findChild<QLabel *>("lifecycleStatus");
        QVERIFY(copy && copy->isEnabled() && status);
        int previews = 0;
        QTimer timer;
        connect(&timer, &QTimer::timeout, this, [&] {
            auto *modal = QApplication::activeModalWidget();
            if (auto *input = qobject_cast<QInputDialog *>(modal)) {
                input->setTextValue("NewCopy");
                input->accept();
            } else if (modal && modal->objectName() == "lifecyclePreview") {
                if (++previews == 1) qobject_cast<QDialog *>(modal)->reject();
                else modal->findChild<QPushButton *>("lifecycleApply")->click();
            }
        });
        timer.start(5);
        QTest::mouseClick(copy, Qt::LeftButton);
        QTRY_VERIFY(status->text().contains("已取消"));
        QCOMPARE(changes.size(), 0);
        QVERIFY(!game.exists("instances/NewCopy"));
        QTest::mouseClick(copy, Qt::LeftButton);
        QTRY_COMPARE(changes.size(), 1);
        timer.stop();
        QCOMPARE(previews, 2);
        QCOMPARE(page->findChild<QLineEdit *>("managementInstanceName")->text(), "NewCopy");
        QCOMPARE(read(game.filePath("instances/NewCopy/saves/World/level.dat")), "sample");
        QCOMPARE(DotMinecraft::open(game, *context)->selectedInstance, "NewCopy");
        QVERIFY(!game.exists("instances/NewCopy/child.json"));
        QVERIFY(downloads.requests.isEmpty());
        QVERIFY(sections->isTabEnabled(sections->indexOf(tools)));

        // 通过正式入口重开副本，回滚配置后保留外部写入的世界进度和当前实例选择。
        QTRY_VERIFY(dialog.isNull());
        sections->setCurrentWidget(tools);
        dialog = tools->findChild<InstanceLifecycleDialog *>();
        QVERIFY(dialog && dialog->isVisible() && !dialog->isWindow());
        auto *saveVersion = dialog->findChild<QPushButton *>("lifecycleCaptureVersion");
        auto *versions = dialog->findChild<QTreeWidget *>("lifecycleVersions");
        auto *rollback = dialog->findChild<QPushButton *>("lifecycleRollbackVersion");
        QVERIFY(saveVersion && versions && rollback);
        timer.start(5);
        QTest::mouseClick(saveVersion, Qt::LeftButton);
        QTRY_COMPARE(versions->topLevelItemCount(), 1);
        QVERIFY(versions->currentItem() && rollback->isEnabled());
        const auto config = game.filePath("instances/NewCopy/config/added.toml");
        const auto save = game.filePath("instances/NewCopy/saves/World/level.dat");
        QVERIFY(write(config, "changed=true"));
        QVERIFY(write(save, "latest"));
        QTest::mouseClick(rollback, Qt::LeftButton);
        QTRY_COMPARE(changes.size(), 2);
        timer.stop();
        QCOMPARE(previews, 3);
        QVERIFY(!QFileInfo::exists(config));
        QCOMPARE(read(save), "latest");
        QCOMPARE(read(game.filePath("versions/child/saves/World/level.dat")), "sample");
        QCOMPARE(DotMinecraft::open(game, *context)->selectedInstance, "NewCopy");
        QCOMPARE(page->findChild<QLineEdit *>("managementInstanceName")->text(), "NewCopy");
        QVERIFY(downloads.requests.isEmpty());
        QVERIFY(sections->isTabEnabled(sections->indexOf(tools)));
    }

    void instanceSyncUi() {
        const auto game = minecraft->dotMinecraftDirectory;
        const auto origin = game.filePath("versions/child/saves/World/level.dat");
        const auto live = game.filePath("versions/child/child.json");
        const auto original = read(live);
        const QDir recipient(game.filePath("instances/[Managed]Receiver"));
        const QByteArray settings = R"({"minecraftVersion":"different","selectedJvm":"keep-test-setting"})";
        QVERIFY(write(recipient.filePath("zml/config.json"), settings));
        const QDir remote(root->filePath("cloud"));
        QVERIFY(remote.mkpath("."));
        QVERIFY(write(origin, "sample"));
        QVERIFY(minecraft->selectInstance("child"));
        auto &storage = context->storageAccounts();
        QTRY_COMPARE(storage.state(), zml::storage::StorageManager::State::Ready);
        zml::storage::StorageAccount account;
        account.provider = zml::storage::Provider::Local;
        account.name = "Test";
        account.rootDirectory = remote.absolutePath();
        QVERIFY(storage.save(account));
        QTRY_COMPARE(storage.accounts().size(), 1);
        LaunchDownloads downloads;
        GameInstaller service(downloads, nullptr, false);
        service.completedManifests.set();
        TabManager tabs;
        tabs.createTab("首页", new QWidget);
        auto *page = new InstanceManagementPage(*context, service);
        tabs.createTab("实例管理", page);
        MainWindow window(tabs);
        window.show();
        tabs.selectTab(page);
        auto *entry = page->findChild<QPushButton *>("openInstanceSync");
        QVERIFY(entry && entry->isEnabled());
        QTest::mouseClick(entry, Qt::LeftButton);
        QPointer<QDialog> dialog = page->findChild<QDialog *>("instanceSyncDialog");
        QVERIFY(dialog && dialog->isVisible());
        auto *save = dialog->findChild<QPushButton *>("saveSyncBinding");
        auto *preview = dialog->findChild<QPushButton *>("previewInstanceSync");
        auto *apply = dialog->findChild<QPushButton *>("applyInstanceSync");
        auto *status = dialog->findChild<QLabel *>("syncStatus");
        auto *channel = dialog->findChild<QLineEdit *>("syncChannel");
        QVERIFY(save && preview && apply && status && channel);
        QVERIFY(!preview->isEnabled() && !apply->isEnabled());
        const auto channelText = channel->text();
        const QDir remoteSync(remote.filePath("zml-sync-v1-" + QUuid(channelText).toString(QUuid::Id128)));
        QVERIFY(save->isEnabled());
        QTest::mouseClick(save, Qt::LeftButton);
        QVERIFY(preview->isEnabled());
        QVERIFY(!remoteSync.exists());
        QTest::mouseClick(preview, Qt::LeftButton);
        QTRY_VERIFY_WITH_TIMEOUT(preview->isEnabled(), 5000);
        QVERIFY2(apply->isEnabled(), qPrintable(status->text()));
        QVERIFY(!remoteSync.exists());
        int confirmations = 0;
        QTimer timer;
        connect(&timer, &QTimer::timeout, this, [&] {
            auto *question = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            if (question && question->objectName() == "confirmInstanceSync")
                question->button(++confirmations == 1 ? QMessageBox::No : QMessageBox::Yes)->click();
        });
        timer.start(5);
        QTest::mouseClick(apply, Qt::LeftButton);
        QCOMPARE(confirmations, 1);
        QVERIFY(!remoteSync.exists());
        QTest::mouseClick(apply, Qt::LeftButton);
        timer.stop();
        QCOMPARE(confirmations, 2);
        QTRY_VERIFY_WITH_TIMEOUT(preview->isEnabled(), 5000);
        QVERIFY2(status->text().contains("同步完成"), qPrintable(status->text()));
        QCOMPARE(remoteSync.entryList({"r-*.json"}, QDir::Files).size(), 1);
        QCOMPARE(read(origin), "sample");
        QCOMPARE(read(live), original);
        dialog->reject();
        QTRY_VERIFY(!dialog);
        QVERIFY(entry->isEnabled());
        entry->click();
        dialog = page->findChild<QDialog *>("instanceSyncDialog");
        QVERIFY(dialog);
        QCOMPARE(dialog->findChild<QLineEdit *>("syncChannel")->text(), channelText);
        dialog->reject();
        QTRY_VERIFY(!dialog);

        // 从实例树进入另一个独立实例，在同一位置和编号上取回存档，再预填版本。
        auto *tree = page->findChild<QTreeWidget *>("instanceTree");
        auto *mc = page->findChild<QComboBox *>("managementMinecraftVersion");
        QVERIFY(tree && mc);
        tree->expandAll();
        QTreeWidgetItemIterator node(tree);
        while (*node && (*node)->data(0, Qt::UserRole).toString() != recipient.dirName()) ++node;
        QVERIFY(*node);
        tree->scrollToItem(*node);
        QTRY_VERIFY(!tree->visualItemRect(*node).isEmpty());
        const auto pos = tree->visualItemRect(*node).center();
        QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier, pos);
        QTest::mouseDClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier, pos);
        QTRY_COMPARE(mc->currentData().toString(), "different");
        QTest::mouseClick(entry, Qt::LeftButton);
        dialog = page->findChild<QDialog *>("instanceSyncDialog");
        QVERIFY(dialog);
        channel = dialog->findChild<QLineEdit *>("syncChannel");
        save = dialog->findChild<QPushButton *>("saveSyncBinding");
        preview = dialog->findChild<QPushButton *>("previewInstanceSync");
        apply = dialog->findChild<QPushButton *>("applyInstanceSync");
        status = dialog->findChild<QLabel *>("syncStatus");
        auto *direction = dialog->findChild<QComboBox *>("syncDirection");
        auto *fill = dialog->findChild<QPushButton *>("useSyncManifest");
        QVERIFY(channel && save && preview && apply && status && direction && fill);
        channel->setText(channelText);
        QTest::mouseClick(save, Qt::LeftButton);
        direction->setCurrentIndex(direction->findData(int(zml::storage::SyncDirection::Download)));
        QTest::mouseClick(preview, Qt::LeftButton);
        QTRY_VERIFY_WITH_TIMEOUT(preview->isEnabled(), 5000);
        QVERIFY2(apply->isEnabled(), qPrintable(status->text()));
        QVERIFY(!recipient.exists("saves/World/level.dat"));
        timer.start(5);
        QTest::mouseClick(apply, Qt::LeftButton);
        timer.stop();
        QCOMPARE(confirmations, 3);
        QTRY_VERIFY_WITH_TIMEOUT(preview->isEnabled(), 5000);
        QVERIFY2(fill->isVisible(), qPrintable(status->text()));
        QCOMPARE(read(recipient.filePath("saves/World/level.dat")), "sample");
        QCOMPARE(mc->currentData().toString(), "different");
        QTest::mouseClick(fill, Qt::LeftButton);
        QTRY_VERIFY(!dialog);
        QCOMPARE(mc->currentData().toString(), "base");
        QCOMPARE(read(recipient.filePath("zml/config.json")), settings);
        QCOMPARE(read(live), original);
        QCOMPARE(remoteSync.entryList({"r-*.json"}, QDir::Files).size(), 1);
        page->newInstance();
        QVERIFY(!entry->isEnabled());
        QVERIFY(downloads.requests.isEmpty());
    }

    void javaRuntimeSettings() {
        LaunchDownloads downloads;
        context->settings.scanJavaOnStartup = false;
        const auto local = JvmScanner::inspect(QDir(javaHome()));
        QVERIFY(local);
#ifdef Q_OS_WIN
        const auto preference = local->path.absolutePath();
#else
        const auto preference = root->filePath("preferred-default");
        QVERIFY(QFile::link(local->path.absolutePath(), preference));
#endif
        context->settings.preferredJava = preference;
        context->jvmList = {*local};
        const auto target = zml::java::targetFor(*context, 21);
        QVERIFY(target);
        const auto bytes = JavaFixture::archiveBytes(*target, JavaFixture::files(*target));
        const auto entry = JavaFixture::entry(*target, bytes);
        downloads.responses[target->manifestUrl()] = JavaFixture::manifest(entry);
        downloads.responses[JavaFixture::url(entry)] = bytes;
        GameInstaller installer(downloads, nullptr, false);
        installer.completedManifests.set();
        TabManager tabs;
        auto &page = *registerLauncherPages(tabs, *context, downloads, installer);
        MainWindow window(tabs);
        window.show();
        auto *settings = window.findChild<SettingsPage *>("settingsPage");
        QVERIFY(settings);
        configurePage(page);
        tabs.selectTab(settings);
        QVERIFY(settings->selectPage("java"));
        auto *major = settings->findChild<QComboBox *>("runtimeMajor");
        auto *install = settings->findChild<QCheckBox *>("autoInstallJava");
        auto *update = settings->findChild<QCheckBox *>("autoUpdateJava");
        auto *preferred = settings->findChild<QComboBox *>("defaultJavaSelector");
        QVERIFY(major && install && update && preferred && major->findData(21) >= 0);
        major->setCurrentIndex(major->findData(21));
        QVERIFY(downloads.requests.isEmpty());
        settings->findChild<QPushButton *>("startRuntimeInstall")->click();
        QTRY_COMPARE(context->jvmList.size(), 2);
        QCOMPARE(downloads.requests, (QStringList{target->manifestUrl(), JavaFixture::url(entry)}));
        QCOMPARE(window.findChild<QComboBox *>("javaSelector")->currentText(), javaHome());
        QVERIFY(preferred->findData(context->jvmList.first().path.absolutePath()) >= 0);
        QTRY_VERIFY(install->isEnabled());
        if (!install->isChecked()) install->click();
        QTRY_VERIFY(update->isEnabled());
        if (!update->isChecked()) update->click();
        settings->findChild<QPushButton *>("settingsApply")->click();
        QTRY_VERIFY(context->settings.autoInstallJava && context->settings.autoUpdateJava);
        QVERIFY(context->requireInit);
    }

    void accountAvatar() {
        MicrosoftOnlineProfile other;
        other.uuid = QUuid::createUuid();
        other.username = "Other";
        context->OnlineProfiles.append(other);
        QImage cached(8, 8, QImage::Format_RGB32);
        cached.fill(Qt::cyan);
        QVERIFY(context->launcherProfileDir.mkpath("avatars"));
        QVERIFY(cached.save(context->launcherProfileDir.filePath("avatars/" + other.uuid.toString(QUuid::Id128) + ".png")));
        GameInstaller installer(pageDownloads, nullptr, false);
        installer.completedManifests.set();
        TabManager tabs;
        auto &page = *registerLauncherPages(tabs, *context, pageDownloads, installer);
        MainWindow window(tabs);
        window.show();
        configurePage(page);
        auto *button = window.findChild<QToolButton *>("accountButton");
        auto *accounts = window.findChild<QComboBox *>("onlineAccountSelector");
        QVERIFY(button && accounts);
        QCOMPARE(accounts->count(), 2);
        accounts->setCurrentIndex(0);
        auto face = [button] { return button->icon().pixmap(32, 32).toImage(); };
        const auto fallback = face();
        QImage skin(64, 64, QImage::Format_ARGB32);
        skin.fill(Qt::transparent);
        skin.setPixelColor(8, 8, Qt::red);
        skin.setPixelColor(9, 8, Qt::green);
        skin.setPixelColor(41, 8, Qt::blue);
        page.setPlayerSkin(profile.uuid, skin);
        QCOMPARE(face().pixelColor(0, 0), QColor(Qt::red));
        QCOMPARE(face().pixelColor(4, 0), QColor(Qt::blue));
        accounts->setCurrentIndex(1);
        QCOMPARE(face().pixelColor(0, 0), QColor(Qt::cyan));
        skin.fill(Qt::yellow);
        page.setPlayerSkin(profile.uuid, skin);
        QCOMPARE(face().pixelColor(0, 0), QColor(Qt::cyan));
        accounts->setCurrentIndex(0);
        QCOMPARE(face().pixelColor(0, 0), QColor(Qt::yellow));
        const auto path = context->launcherProfileDir.filePath("avatars/" + profile.uuid.toString(QUuid::Id128) + ".png");
        QCOMPARE(QImage(path).size(), QSize(8, 8));
        page.setPlayerSkin(profile.uuid, {});
        QCOMPARE(face(), fallback);
        QVERIFY(!QFile::exists(path));
    }

    void playerServices() {
        TestHttpServer api;
        QVERIFY(api.listen(QHostAddress::LocalHost));
        api.respond = [](const ApiRequest &request) -> ApiResponse {
            if (request.path == "/minecraft/profile")
                return {200, R"({"id":"069a79f444e94726a5befca90e38aaf5","skins":[]})"};
            return {404};
        };
        GameInstaller installer(pageDownloads, nullptr, false);
        installer.completedManifests.set();
        TabManager tabs;
        auto &page = *registerLauncherPages(tabs, *context, pageDownloads, installer);
        MainWindow window(tabs);
        window.show();
        auto *settings = window.findChild<SettingsPage *>("settingsPage");
        QVERIFY(settings);
        configurePage(page);
        auto *updater = page.launcherUpdater();
        QVERIFY(updater);
        updater->useLoopback(api.serverPort(), root->filePath("test-launcher"));
        QCOMPARE(updater->state(), LauncherUpdater::State::Idle);
        QVERIFY(!context->settings.checkLauncherUpdates);
        tabs.selectTab(settings);
        window.findChild<QToolButton *>("accountButton")->click();
        auto *service = window.findChild<SkinService *>();
        QVERIFY(service);
        service->useLoopback(api.serverPort());
        auto *skin = window.findChild<QPushButton *>("readSkin");
        QVERIFY(skin && skin->isEnabled());
        skin->click();
        QTRY_COMPARE(api.requests.size(), 1);
        QVERIFY(api.requests.first().headers.contains("Bearer mc-jwt-token"));
        tabs.selectTab(tabs.tabContents.at(2));
        QTcpServer game;
        QVERIFY(game.listen(QHostAddress::LocalHost));
        window.findChild<QTabBar *>("homeTabs")->setCurrentIndex(2);
        auto *dialog = window.findChild<ServerDialog *>();
        QVERIFY(dialog && dialog->isVisible());
        dialog->findChild<QLineEdit *>("serverAddress")->setText(QString("127.0.0.1:%1").arg(game.serverPort()));
        dialog->findChild<QPushButton *>("queryServerStatus")->click();
        QTRY_VERIFY(game.hasPendingConnections());
        const QByteArray json = R"({"players":{"online":3,"max":7},"description":"Local test"})";
        game.nextPendingConnection()->write(QByteArray(1, char(json.size() + 2)) + '\0' + char(json.size()) + json);
        QTRY_VERIFY(dialog->findChild<QLabel *>("serverStatusResult")->text().contains("在线 3 / 7"));
        QVERIFY(dialog->findChild<QLabel *>("serverStatusResult")->text().contains("Local test"));
        if (const auto path = qEnvironmentVariable("ZML_STATUS_SCREENSHOT"); !path.isEmpty())
            QVERIFY(dialog->grab().save(path));
        tabs.selectTab(settings);
        QVERIFY(settings->selectPage("updates"));
        auto *automatic = settings->findChild<QCheckBox *>("checkLauncherUpdates");
        QVERIFY(automatic && !automatic->isChecked());
        settings->findChild<QPushButton *>("checkUpdates")->click();
        QTRY_COMPARE(api.requests.size(), 2);
        QVERIFY(!api.requests.last().headers.toLower().contains("authorization"));
        QTRY_VERIFY(automatic->isEnabled());
        automatic->click();
        settings->findChild<QPushButton *>("saveStartupCheck")->click();
        QTRY_VERIFY(context->settings.checkLauncherUpdates);
        AppContext restored(context->launcherProfileDir);
        QVERIFY(restored.settings.checkLauncherUpdates);
    }

    void microsoftAuthChain() {
        authenticateFixture(false);
        authenticateFixture(true, QUuid::createUuid());
        auto changed = profile;
        changed.uuid = QUuid::createUuid();
        QVERIFY(!changed.launchAccount());
        auto snapshot = *profile.launchAccount();
        snapshot.accessToken = "tampered";
        QVERIFY(!chosen().generateBootArg(snapshot));
        LaunchContext input;
        input.account = snapshot;
        input.minecraftDirectory = minecraft->dotMinecraftDirectory;
        input.gameDirectory = chosen().directory;
        input.javaHome = javaHome();
        const auto invalid = chosen().usingVersion->prepareLaunch(input);
        QVERIFY(!invalid);
        QCOMPARE(invalid.error().code, VersionErrorCode::InvalidContext);
        changed = profile;
        changed.invalidateSession();
        QVERIFY(!changed.launchAccount());
        OfflineProfile legacy;
        legacy.username = "Steve";
        QVERIFY(!legacy.launchAccount());
        QVERIFY(legacy.getModernArguments().isEmpty());
        OfflineLaunchController controller(*context);
        QSignalSpy done(&controller, &OfflineLaunchController::finished);
        controller.start(*minecraft, chosen(), legacy);
        QCOMPARE(done.count(), 1);
        QCOMPARE(done.first().first().toInt(), -1);
        context->OnlineProfiles.clear();
        context->OfflineProfiles = {legacy};
        HomePage page(*context, pageDownloads);
        configurePage(page);
        QVERIFY(!page.findChild<QComboBox *>("offlinePlayer"));
        QVERIFY(!page.findChild<QPushButton *>("launchGame")->isEnabled());
    }

    void javaOverrideSelection() {
        const auto config = chosen().directory.filePath("zml/version.json");
        QVERIFY(write(config, R"({"requireJavaOverride":[17,21,25,26]})"));
        context->initializeInstances(*minecraft);
        context->minecraftDirs.first() = *minecraft;
        const auto instance = chosen();
        QVERIFY(instance.usingVersion);
        const auto requirement = instance.usingVersion->javaRequirement();
        context->settings.scanJavaOnStartup = false;
        for (const auto major : {18, 21, 27, 17}) {
            const QDir home(root->filePath("runtime-" + QString::number(major)));
#ifdef Q_OS_WIN
            const auto exe = home.filePath("bin/java.exe");
#else
            const auto exe = home.filePath("bin/java");
#endif
            QVERIFY(write(exe, "never execute"));
            QVERIFY(QFile::setPermissions(exe, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
            QVERIFY(write(home.filePath("release"), "JAVA_VERSION=\"" + QByteArray::number(major) + ".0.1\"\n"));
            const auto found = JvmScanner::inspect(home);
            QVERIFY(found);
            context->jvmList.append(*found);
        }
        const auto rejected = context->jvmList.first().path.absolutePath();
        context->settings.preferredJava = rejected;
        QCOMPARE(context->findCompatibleJvm(requirement)->version, "17.0.1");
        context->settings.preferredJava = context->jvmList.at(1).path.absolutePath();
        QCOMPARE(context->findCompatibleJvm(requirement)->version, "21.0.1");
        LaunchDownloads downloads;
        HomePage page(*context, downloads);
        page.resize(1100, 700);
        page.show();
        configurePage(page);
        auto *selector = page.findChild<QComboBox *>("javaSelector");
        auto *hint = page.findChild<QLabel *>("javaAutoHint");
        auto *controller = page.findChild<OfflineLaunchController *>();
        QVERIFY(selector && hint && controller);
        selector->setEditText({});
        QVERIFY(hint->text().contains("17 / 21 / 25 / 26"));
        QCOMPARE(selector->findData(rejected), -1);
        QVERIFY(selector->findData(context->settings.preferredJava) > 0);
        selector->setEditText(rejected);
        QVERIFY(hint->text().contains("不兼容"));
        QSignalSpy failed(controller, &OfflineLaunchController::failed);
        QSignalSpy done(controller, &OfflineLaunchController::finished);
        QSignalSpy requests(controller, &OfflineLaunchController::javaRequired);
        QTest::mouseClick(page.findChild<QPushButton *>("launchGame"), Qt::LeftButton);
        QTRY_COMPARE(done.count(), 1);
        QCOMPARE(failed.count(), 1);
        QVERIFY(failed.first().first().toString().contains("17 / 21 / 25 / 26"));
        QVERIFY(requests.isEmpty());
        QVERIFY(downloads.requests.isEmpty());

        // 自动安装不能把 16 向上取整为未获允许的 17。
        QVERIFY(write(config, R"({"requireJavaOverride":[16]})"));
        selector->setEditText({});
        QTest::mouseClick(page.findChild<QPushButton *>("launchGame"), Qt::LeftButton);
        QTRY_COMPARE(done.count(), 2);
        QCOMPARE(failed.count(), 2);
        QVERIFY(failed.last().first().toString().contains("手动添加"));
        QVERIFY(requests.isEmpty());
        QVERIFY(downloads.requests.isEmpty());
    }

    void autoJavaSelection() {
        QList<jvmInfo> list;
        auto addFakeJdk = [&](const QString &name, const QString &ver, const QString &arch) {
            const QDir home(root->filePath("fake-jvms/" + name));
            QVERIFY(home.mkpath("bin"));
#ifdef Q_OS_WIN
            const QString exe = home.filePath("bin/java.exe");
#else
            const QString exe = home.filePath("bin/java");
#endif
            QVERIFY(write(exe, "#!/bin/sh\n"));
            QFile::setPermissions(exe, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
            QVERIFY(write(home.filePath("release"),
                          QStringLiteral("JAVA_VERSION=\"%1\"\nOS_ARCH=\"%2\"\nIMPLEMENTOR=\"Test\"\n")
                              .arg(ver, arch).toUtf8()));
            list.append(jvmInfo{home, ver, "Test " + ver});
        };
        const QString hostArch = QSysInfo::currentCpuArchitecture();
        const QString wrongArch = hostArch == "aarch64" || hostArch == "arm64" ? "x86_64" : "aarch64";
        addFakeJdk("jdk8", "1.8.0_402", hostArch);
        addFakeJdk("jdk17", "17.0.10", hostArch);
        addFakeJdk("jdk21a", "21.0.2", hostArch);
        addFakeJdk("jdk21b", "21.0.5", hostArch);
        addFakeJdk("jdk21wrong", "21.0.9", wrongArch);
        QCOMPARE(list.size(), 5);
        const auto m8 = JvmScanner::selectBest(list, 8, hostArch);
        QVERIFY(m8 && JvmScanner::parseMajorVersion(m8->version) == 8);
        const auto m17 = JvmScanner::selectBest(list, 17, hostArch);
        QVERIFY(m17 && JvmScanner::parseMajorVersion(m17->version) == 17);
        const auto m21 = JvmScanner::selectBest(list, 21, hostArch);
        QVERIFY(m21 && m21->version == "21.0.5");
        const auto m11 = JvmScanner::selectBest(list, 11, hostArch);
        QVERIFY(m11 && JvmScanner::parseMajorVersion(m11->version) == 17);
        QVERIFY(!JvmScanner::selectBest(list, 25, hostArch).has_value());

        // 验证 selectedJvm 为空时 launchInstance 自动匹配已扫描的真实 Java 并启动成功
        context->jvmList = JvmScanner::scan({javaHome()});
        QVERIFY(!context->jvmList.isEmpty());
        auto instance = chosen();
        instance.selectedJvm.clear();
        LaunchDownloads downloads;
        GameInstaller installer(downloads, nullptr, false);
        OfflineLaunchController controller(*context);
        QSignalSpy done(&controller, &OfflineLaunchController::finished);
        QByteArray output;
        connect(&controller, &OfflineLaunchController::sendLog, this, [&](const QByteArray &b) { output += b; });
        minecraft->launchInstance(instance, profile, controller, installer);
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 15000);
        QCOMPARE(done.first().first().toInt(), 0);
        QVERIFY(output.contains("AUTH_OK Notch"));
    }

    void modHashIndex() {
        const auto game = minecraft->dotMinecraftDirectory;
        minecraft->modHashIndex.ready().waitForFinished();
        QVERIFY(!game.exists(".modlib"));
        QVERIFY(!game.exists("mods"));
        const auto stored = game.filePath(".modlib/stored.jar");
        const auto manual = game.filePath("mods/renamed.jar");
        const auto version = game.filePath("versions/child/mods/example.jar");
        const auto independent = game.filePath("instances/独立/mods/example.jar");
        const QByteArray bytes(300000, 'a');
        const QString hash = QCryptographicHash::hash(bytes, QCryptographicHash::Sha1).toHex();
        QVERIFY(write(stored, bytes));
        QVERIFY(write(manual, bytes));
        QVERIFY(write(version, bytes));
        QVERIFY(write(game.filePath("instances/独立/zml/config.json"), "{}"));
        QVERIFY(write(independent, QByteArray(bytes.size(), 'b')));
        QVERIFY(write(game.filePath(".modlib/.lock"), bytes));
        QVERIFY(write(game.filePath("mods/pending.jar.aria2"), bytes));
        QVERIFY(write(game.filePath("instances/unknown/mods/ignored.jar"), bytes));
#ifdef Q_OS_LINUX
        QVERIFY(QFile::link(stored, game.filePath("mods/symlink.jar")));
        QVERIFY(QFile::link(game.filePath("mods"), game.filePath("versions/base/mods")));
#endif
        QVERIFY(context->saveGameDirectories());
        AppContext restored(context->launcherProfileDir);
        QCOMPARE(restored.minecraftDirs.size(), 1);
        auto &directory = restored.minecraftDirs.first();
        auto &index = directory.modHashIndex;
        QVERIFY(index.ready().isValid());
        index.ready().waitForFinished();
        const auto matches = index.find(hash.toUpper());
        QCOMPARE(matches.libraryFiles, QStringList{stored});
        QCOMPARE(matches.modFiles, QStringList({manual, version}));
        QCOMPARE(index.hashes(stored).value("sha1"), hash);
        const auto other = index.hashes(independent).value("sha1");
        QVERIFY(!other.isEmpty() && other != hash);
        QCOMPARE(index.find(other).modFiles, QStringList{independent});
        QVERIFY(index.find("unknown").libraryFiles.isEmpty());

        auto opened = DotMinecraft::open(game, restored);
        QVERIFY(opened);
        opened->modHashIndex.ready().waitForFinished();
        QVERIFY(QFile::remove(manual));
        QVERIFY(write(version, QByteArray(bytes.size(), 'b')));
        opened->modHashIndex.rebuild();
        QVERIFY(index.hashes(manual).isEmpty());
        QVERIFY(index.find(hash).modFiles.isEmpty());
        QCOMPARE(index.find(other).modFiles, QStringList({independent, version}));

        QVERIFY(QFile::remove(game.filePath(".modlib/.lock")));
        ModFile file;
        file.urls = {QUrl("https://example.org/test.jar")};
        file.fileName = "test.jar";
        const QDir mods(game.filePath("instances/独立/mods"));
        auto installed = opened->modLibrary().install({"test", "project", "v1"}, file, mods, stored);
        QVERIFY(installed);
        QCOMPARE(index.find(hash).libraryFiles.size(), 2);
        QCOMPARE(index.find(hash).modFiles, QStringList{mods.filePath("test.jar")});
        QVERIFY(directory.modLibrary().uninstall(installed->entryName, mods));
        QCOMPARE(index.find(hash).libraryFiles, QStringList{stored});
        QVERIFY(index.find(hash).modFiles.isEmpty());
    }

    void accountsAndInstances() {
        QCOMPARE(OfflineProfile::uuidForName("Notch").toString(QUuid::Id128), "b50ad385829d3141a2167e7d7539ba7f");
        QVERIFY(!OfflineProfile::isValidUsername("bad name"));
        QVERIFY(!OfflineProfile::isValidUsername("Steve\n"));
        QVERIFY(!OfflineProfile::isValidUsername(QString(17, 'a')));
        auto instance = chosen();
        QVERIFY(instance.usingVersion);
        QCOMPARE(instance.usingVersion->id(), "child");
        QCOMPARE(instance.requiredVersion.minecraftVersion, "base");
        const auto preparedAccount = profile.launchAccount();
        QVERIFY(preparedAccount);
        const auto account = *preparedAccount;
        QVERIFY(!account.uuid.isNull());
        QCOMPARE(account.accessToken, "mc-jwt-token");
        QCOMPARE(account.userType, "msa");
        auto plan = instance.generateBootArg(profile);
        QVERIFY2(plan.has_value(), plan ? "" : qPrintable(plan.error().message));
        QVERIFY(plan->gameArguments.contains(account.uuid.toString(QUuid::Id128)));
        QCOMPARE(plan->workingDirectory, instance.directory);
        const auto snapshot = instance;
        context->initializeInstances(*minecraft);
        QVERIFY(snapshot.usingVersion);
        QVERIFY(snapshot.generateBootArg(profile));
        // 无法重新关联时清空旧缓存，不能拿旧版本继续启动。
        QVERIFY(write(instance.versionDirectory.filePath("child.json"), "broken"));
        QVERIFY(!instance.associateVersion(instance.versionDirectory));
        QVERIFY(!instance.usingVersion);
        QVERIFY(!instance.generateBootArg(profile));
    }

    void instanceNodeEdits() {
        // 原本只作为父节点出现的根集合也必须在移走最后一个子节点后保留。
        minecraft->instanceNodes = {{"implicit", "base"}};
        QVERIFY(minecraft->moveInstanceNode("base"));
        QCOMPARE(minecraft->instanceChildren(), (QStringList{"base", "child", "implicit"}));
        QVERIFY(minecraft->renameInstanceFolder("implicit", "renamed"));
        QVERIFY(minecraft->createInstanceFolder("nested", "renamed"));
        QVERIFY(minecraft->moveInstanceNode("base", "nested"));
        QVERIFY(minecraft->renameInstanceFolder("renamed", "top"));
        QCOMPARE(minecraft->instanceChildren("top"), QStringList{"nested"});
        QCOMPARE(minecraft->instanceChildren("nested"), QStringList{"base"});
        QVERIFY(!minecraft->moveInstanceNode("top", "nested"));
        QVERIFY(!minecraft->moveInstanceNode("top", "top"));
        QVERIFY(!minecraft->moveInstanceNode("missing", "top"));
        QVERIFY(!minecraft->moveInstanceNode("base", "child"));
        QVERIFY(!minecraft->moveInstanceNode("base", "missing"));
        QVERIFY(!minecraft->renameInstanceFolder("top", "base"));
        QVERIFY(!minecraft->renameInstanceFolder("top", "nested"));
        QVERIFY(!minecraft->renameInstanceFolder("top", ""));
        QVERIFY(!minecraft->renameInstanceFolder("base", "game"));
        QVERIFY(minecraft->validateInstanceNodes());
        QVERIFY(minecraft->setInstanceNodes(minecraft->instanceNodes));
        const auto saved = read(minecraft->instanceNodesConfigPath());
        QVERIFY(!minecraft->setInstanceNodes({{"top", "top"}}));
        QCOMPARE(read(minecraft->instanceNodesConfigPath()), saved);
        QCOMPARE(minecraft->instanceChildren("top"), QStringList{"nested"});
    }

    void instanceTreeFilters() {
        for (auto &entry : minecraft->instances) {
            QCOMPARE(entry.lastOpenedMs, 0);
            if (entry.name() == "child") {
                entry.requiredVersion.minecraftVersion = "1.10";
                entry.requiredVersion.fabricVersion = "0.16";
                entry.lastOpenedMs = 1700000000000LL;
            } else {
                entry.requiredVersion.minecraftVersion = "1.9";
                entry.requiredVersion.fabricVersion.clear();
            }
        }
        InstanceTreeWidget widget(*minecraft);
        auto *tree = widget.findChild<QTreeWidget *>("instanceTree");
        auto *filter = widget.findChild<QComboBox *>("instanceFilter");
        auto *sort = widget.findChild<QComboBox *>("instanceSort");
        auto *search = widget.findChild<QLineEdit *>("instanceSearch");
        QVERIFY(tree && filter && sort && search);
        QCOMPARE(sort->currentText(), "最近打开");
        QCOMPARE(tree->topLevelItem(0)->text(0), "child");
        sort->setCurrentText("名称升序");
        QCOMPARE(tree->topLevelItem(0)->text(0), "base");
        sort->setCurrentText("版本从新到旧");
        QCOMPARE(tree->topLevelItem(0)->text(0), "child");
        sort->setCurrentText("版本从旧到新");
        QCOMPARE(tree->topLevelItem(0)->text(0), "base");
        filter->setCurrentText("Fabric");
        QVERIFY(tree->topLevelItem(0)->isHidden());
        QVERIFY(!tree->topLevelItem(1)->isHidden());
        QVERIFY(widget.createFolder("组"));
        QVERIFY(widget.moveNode("child", "组"));
        QCOMPARE(filter->currentText(), "Fabric");
        auto *folder = tree->findItems("组", Qt::MatchExactly).first();
        search->setText("base");
        QVERIFY(folder->isHidden());
        search->setText("组");
        QVERIFY(!folder->isHidden() && folder->isExpanded() && !folder->child(0)->isHidden());
        search->clear();
        filter->setCurrentText("从未打开");
        QVERIFY(folder->isHidden());
        QVERIFY(!tree->findItems("base", Qt::MatchExactly).first()->isHidden());
    }

    void instanceTreeWidget() {
        InstanceTreeWidget widget(*minecraft);
        widget.resize(650, 500);
        widget.show();
        auto *tree = widget.findChild<QTreeWidget *>("instanceTree");
        auto *error = widget.findChild<QLabel *>("instanceTreeError");
        QVERIFY(tree);
        QCOMPARE(tree->topLevelItemCount(), 2);
        auto find = [&](const QString &name) -> QTreeWidgetItem * {
            QTreeWidgetItemIterator it(tree);
            while (*it) {
                if ((*it)->data(0, Qt::UserRole).toString() == name) return *it;
                ++it;
            }
            return nullptr;
        };
        QSignalSpy changed(&widget, &InstanceTreeWidget::treeChanged);
        QSignalSpy failures(&widget, &InstanceTreeWidget::operationFailed);
        QVERIFY(widget.createFolder("收藏"));
        QVERIFY(widget.createFolder("子目录", "收藏"));
        QVERIFY(widget.moveNode("base", "子目录"));
        QVERIFY(widget.renameFolder("收藏", "游戏"));
        QCOMPARE(changed.count(), 4);
        auto *search = widget.findChild<QLineEdit *>("instanceSearch");
        QVERIFY(search);
        search->setText("base");
        QVERIFY(find("child")->isHidden());
        QVERIFY(!find("游戏")->isHidden());
        QVERIFY(!find("base")->isHidden());
        search->clear();
        QVERIFY(!find("child")->isHidden());
        QVERIFY(!find("收藏"));
        QCOMPARE(find("子目录")->parent(), find("游戏"));
        QCOMPARE(find("base")->parent(), find("子目录"));
        tree->setCurrentItem(find("base"));
        QVERIFY(!widget.renameFolderAction()->isEnabled());
        QVERIFY(widget.moveNodeAction()->isEnabled());
        tree->setCurrentItem(nullptr);
        QVERIFY(!widget.moveNodeAction()->isEnabled());
        const auto saved = read(minecraft->instanceNodesConfigPath());
        QVERIFY(!widget.createFolder("base"));
        QVERIFY(error->text().contains("分组不能与实例同名"));
        QVERIFY(!widget.renameFolder("游戏", "base"));
        QVERIFY(!widget.moveNode("游戏", "子目录"));
        QCOMPARE(changed.count(), 4);
        QCOMPARE(failures.count(), 3);
        QVERIFY(error->isVisible());
        QCOMPARE(read(minecraft->instanceNodesConfigPath()), saved);
        QCOMPARE(find("子目录")->parent(), find("游戏"));
        // 阻止配置目录写入，保存失败不能改变原始数据和树。
        QVERIFY(minecraft->dotMinecraftDirectory.rename("zml", "zml.saved"));
        QVERIFY(write(minecraft->dotMinecraftDirectory.filePath("zml"), "blocked"));
        QVERIFY(!widget.createFolder("保存失败"));
        QVERIFY(!widget.renameFolder("游戏", "保存失败"));
        QVERIFY(!widget.moveNode("base"));
        QCOMPARE(changed.count(), 4);
        QVERIFY(!minecraft->instanceFolderNames().contains("保存失败"));
        QVERIFY(!find("保存失败"));
        QCOMPARE(find("base")->parent(), find("子目录"));
        QCOMPARE(read(minecraft->dotMinecraftDirectory.filePath("zml.saved/instanceNodes.json")), saved);
        QVERIFY(QFile::remove(minecraft->dotMinecraftDirectory.filePath("zml")));
        QVERIFY(minecraft->dotMinecraftDirectory.rename("zml.saved", "zml"));
        QVERIFY(widget.moveNode("base"));
        QCOMPARE(find("base")->parent(), nullptr);
        QVERIFY(!error->isVisible());
        auto reopened = DotMinecraft::open(minecraft->dotMinecraftDirectory, *context);
        QVERIFY(reopened);
        QVERIFY(reopened->instanceChildren().contains("base"));
        QVERIFY(reopened->instanceFolderNames().contains("游戏"));
        // 外部改变后的刷新以及非法关系提示。
        QVERIFY(minecraft->createInstanceFolder("外部"));
        widget.refresh();
        QVERIFY(find("外部"));
        minecraft->instanceNodes.append(InstanceNode{"外部", "外部"});
        widget.refresh();
        QCOMPARE(tree->topLevelItemCount(), 0);
        QVERIFY(error->isVisible());
        QVERIFY(!widget.createFolderAction()->isEnabled());
    }

    void instanceTreeDragDrop() {
        QVERIFY(minecraft->createInstanceFolder("one"));
        QVERIFY(minecraft->createInstanceFolder("two", "one"));
        InstanceTreeWidget widget(*minecraft);
        widget.resize(650, 600);
        widget.show();
        auto *tree = widget.findChild<QTreeWidget *>("instanceTree");
        QSignalSpy changed(&widget, &InstanceTreeWidget::treeChanged);
        auto find = [&](const QString &name) -> QTreeWidgetItem * {
            QTreeWidgetItemIterator it(tree);
            while (*it) {
                if ((*it)->data(0, Qt::UserRole).toString() == name) return *it;
                ++it;
            }
            return nullptr;
        };
        auto mimeFor = [&](const QString &name) {
            return std::unique_ptr<QMimeData>(tree->model()->mimeData({tree->indexFromItem(find(name))}));
        };
        auto drop = [&](QMimeData *mime, const QString &target, bool blank = false) {
            tree->expandAll();
            QCoreApplication::processEvents();
            const auto position = blank ? QPoint(20, tree->viewport()->height() - 10)
                : tree->visualItemRect(find(target)).center();
            QDragEnterEvent enter(position, Qt::MoveAction, mime, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(tree->viewport(), &enter);
            if (!enter.isAccepted()) return false;
            QDragMoveEvent hover(position, Qt::MoveAction, mime, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(tree->viewport(), &hover);
            if (!hover.isAccepted()) {
                QDragLeaveEvent leave;
                QApplication::sendEvent(tree->viewport(), &leave);
                return false;
            }
            QDropEvent event(position, Qt::MoveAction, mime, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(tree->viewport(), &event);
            return event.isAccepted();
        };
        QVERIFY(tree->topLevelItem(0)->flags().testFlag(Qt::ItemIsDragEnabled));
        auto mime = mimeFor("base");
        QVERIFY(mime);
        QVERIFY(drop(mime.get(), "two"));
        QCOMPARE(find("base")->parent(), find("two"));
        QCOMPARE(changed.count(), 1);
        // 集合也可移动，子树必须跟随。
        QVERIFY(widget.createFolder("other"));
        mime = mimeFor("one");
        QVERIFY(drop(mime.get(), "other"));
        QCOMPARE(find("one")->parent(), find("other"));
        QCOMPARE(find("base")->parent(), find("two"));
        const auto beforeInvalid = changed.count();
        const auto saved = read(minecraft->instanceNodesConfigPath());
        mime = mimeFor("other");
        QVERIFY(!drop(mime.get(), "two"));
        QVERIFY(!drop(mime.get(), "other"));
        mime = mimeFor("child");
        QVERIFY(!drop(mime.get(), "base"));
        // 其他树及外部应用的拖放不能混入。
        InstanceTreeWidget other(*minecraft);
        auto *otherTree = other.findChild<QTreeWidget *>("instanceTree");
        auto foreign = std::unique_ptr<QMimeData>(otherTree->model()->mimeData({otherTree->indexFromItem(otherTree->topLevelItem(0))}));
        QVERIFY(foreign);
        QVERIFY(!drop(foreign.get(), "two"));
        QMimeData external;
        external.setText("base");
        QVERIFY(!drop(&external, "two"));
        QCOMPARE(changed.count(), beforeInvalid);
        QCOMPARE(read(minecraft->instanceNodesConfigPath()), saved);
        // 保存失败不能通过 Qt 默认模型移动绕过事务。
        QVERIFY(minecraft->dotMinecraftDirectory.rename("zml", "zml.saved"));
        QVERIFY(write(minecraft->dotMinecraftDirectory.filePath("zml"), "blocked"));
        mime = mimeFor("base");
        QVERIFY(!drop(mime.get(), QString{}, true));
        QCOMPARE(find("base")->parent(), find("two"));
        QCOMPARE(changed.count(), beforeInvalid);
        QVERIFY(QFile::remove(minecraft->dotMinecraftDirectory.filePath("zml")));
        QVERIFY(minecraft->dotMinecraftDirectory.rename("zml.saved", "zml"));
        QVERIFY(drop(mime.get(), QString{}, true));
        QCOMPARE(find("base")->parent(), nullptr);
        mime = mimeFor("two");
        QVERIFY(drop(mime.get(), QString{}, true));
        QCOMPARE(find("two")->parent(), nullptr);
        auto reopened = DotMinecraft::open(minecraft->dotMinecraftDirectory, *context);
        QVERIFY(reopened);
        QVERIFY(reopened->instanceChildren().contains("base"));
        QVERIFY(reopened->instanceChildren().contains("two"));
    }

    void instanceTreeSelection() {
        QVERIFY(minecraft->createInstanceFolder("folder"));
        QVERIFY(minecraft->moveInstanceNode("base", "folder"));
        InstanceTreeWidget widget(*minecraft);
        widget.resize(650, 500);
        widget.show();
        auto *tree = widget.findChild<QTreeWidget *>("instanceTree");
        auto *label = widget.findChild<QLabel *>("selectedInstanceLabel");
        QSignalSpy selected(&widget, &InstanceTreeWidget::instanceSelected);
        QSignalSpy failures(&widget, &InstanceTreeWidget::operationFailed);
        auto find = [&](const QString &name) -> QTreeWidgetItem * {
            QTreeWidgetItemIterator it(tree);
            while (*it) {
                if ((*it)->data(0, Qt::UserRole).toString() == name) return *it;
                ++it;
            }
            return nullptr;
        };
        auto click = [&](const QString &name, bool twice) {
            auto *item = find(name);
            QVERIFY(item);
            tree->scrollToItem(item);
            QTest::qWait(10);
            const auto position = tree->visualItemRect(item).center();
            QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier, position);
            if (twice) QTest::mouseDClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier, position);
        };
        click("folder", true);
        QVERIFY(minecraft->selectedInstance.isEmpty());
        QCOMPARE(selected.count(), 0);
        QVERIFY(!QFileInfo::exists(minecraft->selectedInstanceConfigPath()));
        tree->expandAll();
        click("base", false);
        QVERIFY(minecraft->selectedInstance.isEmpty());
        click("base", true);
        QCOMPARE(minecraft->selectedInstance, "base");
        QCOMPARE(selected.count(), 1);
        QCOMPARE(selected.first().first().toString(), "base");
        QVERIFY(label->text().contains("base"));
        QVERIFY(find("base")->font(0).bold());
        const auto saved = read(minecraft->selectedInstanceConfigPath());
        QCOMPARE(QJsonDocument::fromJson(saved).object()["selectedInstance"].toString(), "base");
        click("child", false);
        QCOMPARE(minecraft->selectedInstance, "base");
        auto reopened = DotMinecraft::open(minecraft->dotMinecraftDirectory, *context);
        QVERIFY(reopened);
        QCOMPARE(reopened->selectedInstance, "base");
        InstanceTreeWidget restored(*reopened);
        auto *restoredTree = restored.findChild<QTreeWidget *>("instanceTree");
        QCOMPARE(restoredTree->currentItem()->data(0, Qt::UserRole).toString(), "base");
        QVERIFY(!minecraft->selectInstance("folder"));
        QVERIFY(!minecraft->selectInstance("missing"));
        QCOMPARE(minecraft->selectedInstance, "base");
        // 保存失败时不能更新 selectedInstance、标记或发出成功信号。
        QVERIFY(minecraft->dotMinecraftDirectory.rename("zml", "zml.saved"));
        QVERIFY(write(minecraft->dotMinecraftDirectory.filePath("zml"), "blocked"));
        click("child", true);
        QCOMPARE(minecraft->selectedInstance, "base");
        QCOMPARE(selected.count(), 1);
        QCOMPARE(failures.count(), 1);
        QVERIFY(find("base")->font(0).bold());
        QVERIFY(!find("child")->font(0).bold());
        QCOMPARE(read(minecraft->dotMinecraftDirectory.filePath("zml.saved/instanceSelection.json")), saved);
        QVERIFY(QFile::remove(minecraft->dotMinecraftDirectory.filePath("zml")));
        QVERIFY(minecraft->dotMinecraftDirectory.rename("zml.saved", "zml"));
        click("child", true);
        QCOMPARE(minecraft->selectedInstance, "child");
        QCOMPARE(selected.count(), 2);
        QVERIFY(find("child")->font(0).bold());
        QVERIFY(!find("base")->font(0).bold());
        // 移动及集合重命名不影响已选实例身份。
        QVERIFY(widget.moveNode("child", "folder"));
        QVERIFY(widget.renameFolder("folder", "renamed"));
        QCOMPARE(minecraft->selectedInstance, "child");
        QVERIFY(find("child")->font(0).bold());
        QVERIFY(QFile::remove(minecraft->dotMinecraftDirectory.filePath("versions/child/child.json")));
        context->initializeInstances(*minecraft);
        QVERIFY(minecraft->selectedInstance.isEmpty());
    }

    void instanceTreeDialogs() {
        InstanceTreeWidget widget(*minecraft);
        widget.show();
        auto *tree = widget.findChild<QTreeWidget *>("instanceTree");
        QCOMPARE(tree->topLevelItem(0)->text(0), "base");
        QCOMPARE(widget.createFolderAction()->text(), "新建分组…");
        QCOMPARE(widget.renameFolderAction()->text(), "重命名分组…");
        QCOMPARE(widget.moveNodeAction()->text(), "移至分组…");
        QCOMPARE(widget.removeEmptyFolderAction()->text(), "删除空分组");
        auto fillDialog = [this](const QString &value) {
            QTimer::singleShot(0, this, [value] {
                auto *dialog = qobject_cast<QInputDialog *>(QApplication::activeModalWidget());
                QVERIFY(dialog);
                const auto targets = dialog->comboBoxItems();
                dialog->setTextValue(value);
                dialog->accept();
                if (value.startsWith("所有实例"))
                    QCOMPARE(targets, QStringList{value});
            });
        };
        fillDialog("菜单目录");
        widget.createFolderAction()->trigger();
        QCOMPARE(minecraft->instanceFolderNames(), QStringList{"菜单目录"});
        fillDialog("重命名目录");
        widget.renameFolderAction()->trigger();
        QCOMPARE(minecraft->instanceFolderNames(), QStringList{"重命名目录"});
        auto *rootItem = tree->invisibleRootItem();
        for (int i = 0; i < rootItem->childCount(); ++i)
            if (rootItem->child(i)->text(0) == "base") tree->setCurrentItem(rootItem->child(i));
        fillDialog("所有实例 / 重命名目录");
        widget.moveNodeAction()->trigger();
        QCOMPARE(minecraft->instanceChildren("重命名目录"), QStringList{"base"});
        fillDialog("所有实例");
        widget.moveNodeAction()->trigger();
        QVERIFY(minecraft->instanceChildren().contains("base"));
    }

    void instanceFolders() {
        QCOMPARE(minecraft->instanceChildren(), (QStringList{"base", "child"}));
        QVERIFY(minecraft->createInstanceFolder("收藏"));
        QVERIFY(minecraft->createInstanceFolder("原版", "收藏"));
        QVERIFY(!minecraft->createInstanceFolder("base"));
        QVERIFY(!minecraft->createInstanceFolder("收藏"));
        QVERIFY(!minecraft->createInstanceFolder("错误", "base"));
        QVERIFY(!minecraft->createInstanceFolder("错误", "不存在"));
        minecraft->instanceNodes.append(InstanceNode{"原版", "base"});
        QVERIFY(minecraft->validateInstanceNodes());
        QCOMPARE(minecraft->instanceChildren(), (QStringList{"child", "收藏"}));
        QCOMPARE(minecraft->instanceChildren("收藏"), QStringList{"原版"});
        QCOMPARE(minecraft->instanceChildren("原版"), QStringList{"base"});
        QVERIFY(minecraft->writeInstanceNodes());
        const auto path = minecraft->instanceNodesConfigPath();
        const auto saved = read(path);
        const auto json = QJsonDocument::fromJson(saved).array();
        QCOMPARE(json.size(), 3);
        QCOMPARE(json.first().toObject().size(), 2);
        QCOMPARE(json.first().toObject()["child"].toString(), QStringLiteral("收藏"));
        QVERIFY(!QFileInfo::exists(minecraft->dotMinecraftDirectory.filePath("收藏")));
        auto reopened = DotMinecraft::open(minecraft->dotMinecraftDirectory, *context);
        QVERIFY(reopened);
        QCOMPARE(reopened->instanceChildren(), minecraft->instanceChildren());
        QCOMPARE(reopened->instanceChildren("原版"), QStringList{"base"});
        // 分组身份由存储目录识别，不随临时运行目录变化。
        reopened->instances.first().directory = QDir(root->filePath("temporary-run"));
        QVERIFY(reopened->validateInstanceNodes());
        QCOMPARE(reopened->instanceChildren("原版"), QStringList{"base"});
        // 没有列为子节点的集合自动位于根目录。
        reopened->instanceNodes = {{"游戏", "base"}, {"游戏", "子集合"}};
        QCOMPARE(reopened->instanceChildren(), (QStringList{"child", "游戏"}));
        QVERIFY(reopened->writeInstanceNodes());
        context->initializeInstances(*reopened);
        QCOMPARE(reopened->instanceChildren("游戏"), (QStringList{"base", "子集合"}));
        // 缺少配置时保持内存关系。
        QVERIFY(QFile::remove(path));
        QVERIFY(reopened->readInstanceNodes());
        QCOMPARE(reopened->instanceNodes.size(), 2);
        // 空游戏目录也能保存和恢复空集合。
        auto empty = DotMinecraft::create(QDir(root->filePath("empty-game")), *context);
        QVERIFY(empty.createInstanceFolder("空集合"));
        QVERIFY(empty.writeInstanceNodes());
        const auto emptyAgain = DotMinecraft::open(empty.dotMinecraftDirectory, *context);
        QVERIFY(emptyAgain);
        QCOMPARE(emptyAgain->instanceChildren(), QStringList{"空集合"});
    }

    void invalidInstanceFolders_data() {
        QTest::addColumn<QByteArray>("json");
        QTest::newRow("instance-as-folder") << QByteArray(R"([{"parent":"base","child":"folder"}])");
        QTest::newRow("duplicate-parent") << QByteArray(R"([{"parent":"one","child":"base"},{"parent":"two","child":"base"}])");
        QTest::newRow("duplicate-edge") << QByteArray(R"([{"parent":"one","child":"base"},{"parent":"one","child":"base"}])");
        QTest::newRow("self-cycle") << QByteArray(R"([{"parent":"one","child":"one"}])");
        QTest::newRow("cycle") << QByteArray(R"([{"parent":"one","child":"two"},{"parent":"two","child":"one"}])");
        QTest::newRow("disconnected-cycle") << QByteArray(R"([{"parent":"valid","child":"base"},{"parent":"one","child":"two"},{"parent":"two","child":"one"}])");
        QTest::newRow("non-object") << QByteArray(R"([false])");
        QTest::newRow("mixed-invalid-entry") << QByteArray(R"([{"parent":"folder","child":"base"},42])");
        QTest::newRow("wrong-parent-type") << QByteArray(R"([{"parent":42,"child":"base"}])");
        QTest::newRow("missing-parent") << QByteArray(R"([{"child":"base"}])");
        QTest::newRow("empty-child") << QByteArray(R"([{"parent":"folder","child":""}])");
        QTest::newRow("path-name") << QByteArray(R"([{"parent":"../folder","child":"base"}])");
        QTest::newRow("bad-json") << QByteArray("broken");
    }
    void invalidInstanceFolders() {
        QFETCH(QByteArray, json);
        QVERIFY(minecraft->createInstanceFolder("保留"));
        QVERIFY(minecraft->writeInstanceNodes());
        const auto saved = read(minecraft->instanceNodesConfigPath());
        QVERIFY(write(minecraft->instanceNodesConfigPath(), json));
        QVERIFY(!minecraft->readInstanceNodes());
        QVERIFY(minecraft->instanceNodes.isEmpty());
        QCOMPARE(minecraft->instanceChildren(), (QStringList{"base", "child"}));
        QCOMPARE(read(minecraft->instanceNodesConfigPath()), json);
        // 初始化也拒收非法文件，并清除此前仍留在内存中的关系。
        minecraft->instanceNodes = {{"", "旧集合"}};
        context->initializeInstances(*minecraft);
        QVERIFY(minecraft->instanceNodes.isEmpty());
        const auto reopened = DotMinecraft::open(minecraft->dotMinecraftDirectory, *context);
        QVERIFY(reopened);
        QVERIFY(reopened->instanceNodes.isEmpty());
        QCOMPARE(read(minecraft->instanceNodesConfigPath()), json);
        // 非法内存关系不能覆盖磁盘上的有效配置。
        QVERIFY(write(minecraft->instanceNodesConfigPath(), saved));
        minecraft->instanceNodes = {{"base", "冲突"}};
        QVERIFY(!minecraft->writeInstanceNodes());
        QCOMPARE(read(minecraft->instanceNodesConfigPath()), saved);
    }

    void gettingStarted_data() {
        QTest::addColumn<bool>("english");
        QTest::newRow("first-launch") << false;
#ifdef ZML_OFFLINE_TRANSLATIONS
        QTest::newRow("english") << true;
#endif
    }

    void gettingStarted() {
        QFETCH(bool, english);
        LauncherTranslations translations;
        if (english) translations.install("en");
        context->OnlineProfiles.clear();
        GameInstaller installer(pageDownloads, nullptr, false);
        installer.completedManifests.set();
        TabManager tabs;
        auto *home = registerLauncherPages(tabs, *context, pageDownloads, installer);
        MainWindow window(tabs);
        window.resize(1200, 800);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto *settings = window.findChild<SettingsPage *>("settingsPage");
        auto *progress = window.findChild<QLabel *>("guideProgress");
        auto *previous = window.findChild<QToolButton *>("guidePrevious");
        auto *next = window.findChild<QToolButton *>("guideNext");
        auto *action = window.findChild<QPushButton *>("guideAction");
        auto *open = window.findChild<QToolButton *>("showGettingStarted");
        auto *hide = window.findChild<QToolButton *>("hideGettingStarted");
        auto *sections = window.findChild<QTabWidget *>("managementTabs");
        QVERIFY(settings && progress && previous && next && action && open && hide && sections);
        home->openLauncherSettings();
        settings->findChild<QPushButton *>("deferLauncherSettings")->click();
        QVERIFY(context->requireInit && home->isVisible() && open->isVisible() && !progress->isVisible());
        home->openLauncherSettings();
        auto *folder = settings->findChild<QComboBox *>("defaultGameDirectory");
        folder->setEditText(root->filePath("empty/.minecraft"));
        settings->findChild<QPushButton *>("saveLauncherSettings")->click();
        QVERIFY(home->isVisible() && progress->isVisible() && !open->isVisible());
        QCOMPARE(progress->text(), "2 / 4");
        QCOMPARE(action->text(), english ? "New instance" : "新建实例");
        if (const auto path = qEnvironmentVariable("ZML_GUIDE_SCREENSHOT"); !path.isEmpty()) {
            QCoreApplication::processEvents();
            QVERIFY(window.grab().save(path + (english ? "-en.png" : ".png")));
        }
        window.resize(720, 480);
        const auto inWindow = [&window](QWidget *widget) {
            return widget->isVisible() &&
                   window.rect().contains(QRect(widget->mapTo(&window, QPoint{}), widget->size()));
        };
        QTRY_VERIFY(inWindow(previous) && inWindow(next) && inWindow(action) && inWindow(hide));
        QCOMPARE(previous->accessibleName(), english ? "Previous step" : "上一步");
        QCOMPARE(next->accessibleName(), english ? "Next step" : "下一步");
        QTest::mouseClick(previous, Qt::LeftButton);
        QCOMPARE(progress->text(), "1 / 4");
        QVERIFY(!previous->isEnabled() && next->isEnabled());
        QCOMPARE(action->text(), english ? "Set folder" : "设置目录");
        QTest::keyClick(next, Qt::Key_Space);
        QCOMPARE(progress->text(), "2 / 4");
        QCOMPARE(action->text(), english ? "New instance" : "新建实例");
        next->click();
        home->refreshLaunchOptions();
        QCOMPARE(progress->text(), "3 / 4");
        QCOMPARE(action->text(), english ? "Game accounts" : "游戏账号");
        QTRY_VERIFY(inWindow(action) && inWindow(hide));
        next->click();
        QCOMPARE(progress->text(), "4 / 4");
        QVERIFY(previous->isEnabled() && !next->isEnabled() && !action->isVisible());
        QCOMPARE(sections->currentIndex(), 0);
        QVERIFY(!window.findChild<QPushButton *>("launchGame")->isEnabled());
        hide->click();
        auto *toggle = window.findChild<QToolButton *>("sidebarToggle");
        QVERIFY(toggle && toggle->isChecked());
        toggle->click();
        QTRY_VERIFY(inWindow(open));
        open->click();
        QCOMPARE(progress->text(), "2 / 4");
        window.resize(1200, 800);
        action->click();
        auto *name = window.findChild<QLineEdit *>("managementInstanceName");
        QVERIFY(name && name->isVisible() && !action->isVisible());
        name->setText("First");
        next->click();
        previous->click();
        QVERIFY(name->isVisible() && !action->isVisible());
        QCOMPARE(name->text(), "First");
        sections->setCurrentIndex(0);
        action->click();
        QVERIFY(name->isVisible());
        QCOMPARE(name->text(), "First");
        hide->click();
        sections->setCurrentIndex(0);
        home->reloadDirectory(minecraft->dotMinecraftDirectory.path());
        QVERIFY(open->isVisible() && !progress->isVisible());
        open->click();
        QCOMPARE(action->text(), english ? "Choose instance" : "选择实例");
        action->click();
        auto *versions = window.findChild<QComboBox *>("versionSelector");
        QVERIFY(versions && versions->isVisible());
        QCOMPARE(versions->currentIndex(), -1);
        previous->click();
        QCOMPARE(progress->text(), "1 / 4");
        versions->setCurrentIndex(versions->findData("child"));
        QTRY_COMPARE(progress->text(), "3 / 4");
        QTRY_VERIFY(action->isVisible());
        action->click();
        QVERIFY(window.findChild<SettingsPage *>("accountCenter")->isVisible());
        tabs.selectTab(home);
        QVERIFY(!window.findChild<QPushButton *>("launchGame")->isEnabled());
        window.findChild<QLineEdit *>("gameDirectory")->setText(root->filePath("unloaded"));
        QCOMPARE(progress->text(), "1 / 4");
        next->click();
        QCOMPARE(progress->text(), "2 / 4");
        QVERIFY(!action->isVisible());
        previous->click();
        action->click();
        QCOMPARE(settings->currentPageKey(), "general");
        QVERIFY(!settings->findChild<QLabel *>("firstSetupWelcome")->isVisible());
        QVERIFY(pageDownloads.requests.isEmpty());
    }

    void launcherSettings() {
        QVERIFY(context->requireInit);
        context->jvmList = JvmScanner::scan({javaHome()});
        GameInstaller installer(pageDownloads, nullptr, false);
        installer.completedManifests.set();
        TabManager tabs;
        auto *home = registerLauncherPages(tabs, *context, pageDownloads, installer);
        MainWindow window(tabs);
        window.show();
        QSignalSpy changed(home, &HomePage::gameDirectorySaved);
        auto *page = window.findChild<SettingsPage *>("settingsPage");
        auto *resources = window.findChild<ResourceDownloadPage *>();
        QVERIFY(page && resources);
        home->openLauncherSettings();
        QTRY_VERIFY(page->isVisible());
        QCOMPARE(page->currentPageKey(), "general");
        QVERIFY(page->selectPage("cloud"));
        QVERIFY(!QFileInfo::exists(context->launcherProfileDir.filePath("storageAccounts.json")));
        QVERIFY(page->selectPage("downloads"));
        QVERIFY(!page->findChild<QLineEdit *>("downloadsSessionKey"));
        for (const QString &id : {"modrinth", "curseforge"}) {
            tabs.selectTab(resources);
            auto *picker = resources->findChild<QComboBox *>("resourceSourcePicker");
            picker->setCurrentIndex(picker->findData(id));
            resources->findChild<QPushButton *>("openMirrorSettings")->click();
            QTRY_VERIFY(page->isVisible());
            QCOMPARE(page->currentPageKey(), "mirrors");
            auto *bar = page->findChild<QTabBar *>("mirrorServices");
            QVERIFY(bar);
            QCOMPARE(bar->tabData(bar->currentIndex()).toString(), id);
            QCOMPARE(page->findChild<QLineEdit *>("downloadsSessionKey")->isVisible(), id == "curseforge");
        }
        if (const auto shot = qEnvironmentVariable("ZML_MIRROR_SCREENSHOT"); !shot.isEmpty()) {
            QCoreApplication::processEvents();
            QVERIFY(window.grab().save(shot));
        }
        QVERIFY(context->requireInit);
        QVERIFY(!QFileInfo::exists(context->launcherConfig));
        home->openLauncherSettings();
        auto *path = page->findChild<QComboBox *>("defaultGameDirectory");
        auto *save = page->findChild<QPushButton *>("saveLauncherSettings");
        QVERIFY(path && save);
        path->setEditText("relative/path");
        save->click();
        QVERIFY(page->isVisible());
        QVERIFY(context->requireInit);
        QCOMPARE(changed.size(), 0);
        const auto newPath = root->filePath("new game 中文");
        path->setEditText(newPath);
        page->findChild<QToolButton *>("setupOptions")->click();
        page->findChild<QComboBox *>("defaultLaunchMode")->setCurrentIndex(1);
        if (const auto screenshot = qEnvironmentVariable("ZML_SETUP_SCREENSHOT"); !screenshot.isEmpty()) {
            QCoreApplication::processEvents();
            QVERIFY(page->grab().save(screenshot));
        }
        save->click();
        QCOMPARE(changed.size(), 1);
        QVERIFY(!context->requireInit);
        QVERIFY(home->isVisible());
        QCOMPARE(window.findChild<QLineEdit *>("gameDirectory")->text(), newPath);
        QCOMPARE(window.findChild<QComboBox *>("backendSelector")->currentIndex(), 1);
        tabs.selectTab(page);
        QVERIFY(page->selectPage("java"));
        auto *java = page->findChild<QComboBox *>("defaultJavaSelector");
        auto *scan = page->findChild<QCheckBox *>("scanJavaOnStartup");
        auto *apply = page->findChild<QPushButton *>("settingsApply");
        QVERIFY(java && scan && apply);
        const auto selected = QDir(javaHome()).canonicalPath();
        QVERIFY(java->findData(selected) > 0);
        java->setCurrentIndex(java->findData(selected));
        QVERIFY(scan->isChecked());
        scan->click();
        apply->click();
        window.findChild<QToolButton *>("accountButton")->click();
        auto *accounts = window.findChild<QComboBox *>("defaultAccountSelector");
        QVERIFY(accounts && accounts->count() > 1);
        accounts->setCurrentIndex(1);
        window.findChild<QPushButton *>("saveDefaultAccount")->click();
        tabs.selectTab(page);
        QVERIFY(QDir(newPath).exists("instances"));
        QVERIFY(QDir(newPath).exists("versions"));
        const auto json = read(context->launcherConfig);
        QVERIFY(!json.contains("refreshToken") && !json.contains("mc-jwt-token"));
        QVERIFY(!QFileInfo::exists(context->launcherProfileDir.filePath("onlineProfiles.json")));
        AppContext restored(context->launcherProfileDir);
        QVERIFY(!restored.requireInit);
        QCOMPARE(restored.settings.defaultAccount, profile.uuid.toString(QUuid::Id128));
        QCOMPARE(restored.settings.preferredJava, selected);
        QCOMPARE(restored.initialGameDirectory(), newPath);
        QVERIFY(!restored.settings.scanJavaOnStartup);
        QVERIFY(!restored.jvmList.isEmpty());
        QCOMPARE(restored.settings.defaultLaunchMode, "jni");
        QCOMPARE(DotMinecraft::open(minecraft->dotMinecraftDirectory, restored)->launchMode, "process");
        QCOMPARE(DotMinecraft::create(QDir(root->filePath("third")), restored).launchMode, "jni");
        const auto matched = restored.findCompatibleJvm(8);
        QVERIFY(matched);
        QCOMPARE(matched->path.canonicalPath(), selected);
        QVERIFY(page->selectPage("java"));
        page->findChild<QPushButton *>("removeRuntime")->click();
        apply->click();
        QVERIFY(QDir(selected).exists());
        QVERIFY(context->settings.preferredJava.isEmpty());
        QVERIFY(std::none_of(context->jvmList.cbegin(), context->jvmList.cend(),
            [&](const jvmInfo &runtime) { return runtime.path.canonicalPath() == selected; }));
    }

    void assistantSettings() {
        using zml::agent::AssistantSettings;
        GameInstaller installer(pageDownloads, nullptr, false);
        installer.completedManifests.set();
        TabManager tabs;
        auto &page = *registerLauncherPages(tabs, *context, pageDownloads, installer);
        MainWindow window(tabs);
        window.show();
        auto *settings = window.findChild<SettingsPage *>("settingsPage");
        QVERIFY(settings);
        page.openLauncherSettings();
        auto &assistant = context->assistantSettings();
        QVERIFY(settings->selectPage("assistant"));
        auto *dialog = settings->findChild<QWidget *>("assistantSettingsSection");
        QVERIFY(dialog && dialog->isVisible());
        auto *save = dialog->findChild<QPushButton *>("saveAssistantSettings");
        QVERIFY(save && !save->isEnabled());
        auto *url = dialog->findChild<QLineEdit *>("assistantBaseUrl");
        auto *name = dialog->findChild<QLineEdit *>("assistantModelId");
        auto *stream = dialog->findChild<QCheckBox *>("assistantStream");
        auto *timeout = dialog->findChild<QSpinBox *>("assistantTimeout");
        QVERIFY(url && name && stream && timeout);
        dialog->findChild<QCheckBox *>("assistantNoKey")->setChecked(true);
        name->setText("test-model");
        url->setText("http://127.0.0.1:8080/v1/");
        stream->setChecked(false);
        timeout->setValue(25);
        QVERIFY(save->isEnabled());
        if (const auto path = qEnvironmentVariable("ZML_ASSISTANT_SCREENSHOT"); !path.isEmpty()) {
            QCoreApplication::processEvents();
            QVERIFY(dialog->grab().save(path));
        }
        save->click();
        auto *box = window.findChild<QMessageBox *>();
        QVERIFY(box);
        for (auto *button : box->buttons())
            if (box->buttonRole(button) == QMessageBox::AcceptRole) {
                button->click();
                break;
            }
        QTRY_VERIFY(assistant.configured());
        QCOMPARE(name->text(), "test-model");
        name->setText("unsaved");
        settings->findChild<QPushButton *>("settingsDiscard")->click();
        QCOMPARE(assistant.current().model.name, "test-model");
        QVERIFY(!QFileInfo::exists(context->launcherConfig));
        QVERIFY(!QFileInfo::exists(context->launcherProfileDir.filePath("onlineProfiles.json")));
        QVERIFY(context->requireInit);
        AppContext restored(context->launcherProfileDir);
        auto &saved = restored.assistantSettings();
        saved.ensureLoaded();
        QVERIFY(saved.configured());
        QCOMPARE(saved.current().model.baseUrl, QUrl("http://127.0.0.1:8080/v1"));
        QCOMPARE(saved.current().model.name, "test-model");
        QCOMPARE(saved.current().options().timeoutMs, 25000);
        QVERIFY(!saved.current().options().stream);
    }

    void editJvmArguments() {
        QVERIFY(write(minecraft->dotMinecraftDirectory.filePath("versions/child/zml/version.json"),
            R"({"jvmArgsDeny":["-Dfixture.blocked"],"jvmArgsOverride":["-Xmx2G","-XX:+UseSerialGC","-XX:-AlwaysPreTouch","-Dfixture.extra=123"]})"));
        context->initializeInstances(*minecraft);
        context->minecraftDirs.front() = *minecraft;
        HomePage page(*context, pageDownloads);
        page.show();
        configurePage(page);
        page.findChild<QTabWidget *>("managementTabs")->setCurrentIndex(2);
        page.findChild<QPushButton *>("editJvmArguments")->click();
        auto *editor = page.findChild<QWidget *>("jvmArgumentsPage");
        QVERIFY(editor && editor->isVisible());
        auto *args = editor->findChild<QPlainTextEdit *>("jvmArgumentText");
        auto *maximum = editor->findChild<QSpinBox *>("maximumHeap");
        auto *minimum = editor->findChild<QSpinBox *>("initialHeap");
        auto *save = editor->findChild<QPushButton *>("saveJvmArguments");
        auto *gc = editor->findChild<QComboBox *>("garbageCollector");
        QVERIFY(args && maximum && minimum && save && gc);
        auto *hint = editor->findChild<QLabel *>("maximumHeapHint");
        auto *mask = editor->findChild<QAction *>("maximumHeapBlock");
        auto *tabs = editor->findChild<QTabBar *>("jvmViews");
        auto *flags = editor->findChild<QTableWidget *>("jvmFlags");
        auto *properties = editor->findChild<QTableWidget *>("jvmProperties");
        auto *deny = editor->findChild<QTableWidget *>("jvmDenyList");
        auto *search = editor->findChild<QLineEdit *>("jvmSearch");
        QVERIFY(tabs && flags && properties && deny && search);
        QCOMPARE(tabs->count(), 5);
        tabs->setCurrentIndex(1);
        QTRY_VERIFY_WITH_TIMEOUT(flags->rowCount() > 50, 12000);
        search->setText("MaxHeapSize");
        const auto items = flags->findItems("MaxHeapSize", Qt::MatchExactly);
        QVERIFY(!items.isEmpty());
        QCOMPARE(flags->item(items.first()->row(), 3)->text(), "-Xmx2G");
        flags->setCurrentCell(items.first()->row(), 0);
        QTimer::singleShot(0, editor, [] {
            if (auto *input = qobject_cast<QInputDialog *>(QApplication::activeModalWidget())) {
                input->setTextValue("3072M");
                input->accept();
            }
        });
        editor->findChild<QPushButton *>("jvmFlagsEdit")->click();
        QCOMPARE(args->toPlainText(), "-Xmx3072M");
        QCOMPARE(maximum->value(), 3072);
        editor->findChild<QPushButton *>("jvmFlagsReset")->click();
        QVERIFY(args->toPlainText().isEmpty());
        search->clear();
        tabs->setCurrentIndex(0);
        QVERIFY(hint && mask);
        if (const auto screenshot = qEnvironmentVariable("ZML_JVM_SCREENSHOT"); !screenshot.isEmpty()) {
            QCoreApplication::processEvents();
            QVERIFY(editor->grab().save(screenshot + ".narrow.png"));
            page.resize(1180, 730);
            QCoreApplication::processEvents();
            QVERIFY(editor->grab().save(screenshot + ".defaults.png"));
        }
        QVERIFY2(hint->text().contains("-Xmx2G"), qPrintable(hint->text()));
        QVERIFY(editor->findChild<QLabel *>("garbageCollectorHint")->text().contains("-XX:+UseSerialGC"));
        QVERIFY(editor->findChild<QLabel *>("AlwaysPreTouchHint")->text().contains("-XX:-AlwaysPreTouch"));
        tabs->setCurrentIndex(2);
        const auto prop = properties->findItems("fixture.extra", Qt::MatchExactly);
        QVERIFY(!prop.isEmpty());
        properties->setCurrentCell(prop.first()->row(), 0);
        editor->findChild<QPushButton *>("jvmPropertiesBlock")->click();
        tabs->setCurrentIndex(0);
        minimum->setValue(4096);
        QVERIFY(!save->isEnabled());
        minimum->setValue(0);
        mask->trigger();
        QVERIFY(!hint->text().contains("-Xmx2G"));
        save->click();
        auto masked = chosen();
        masked.readJvmArgsConfig();
        const auto preview = masked.usingVersion->mergedJvmArguments(masked.getJvmArgs());
        QVERIFY(preview && preview->filter("-Xmx").isEmpty());
        QVERIFY(!preview->contains("-Dfixture.extra=123"));
        tabs->setCurrentIndex(3);
        QCOMPARE(deny->rowCount(), 3);
        for (const auto &key : {"-Dfixture.extra", "-Xmx"}) {
            const auto matches = deny->findItems(key, Qt::MatchExactly);
            QVERIFY(!matches.isEmpty());
            deny->setCurrentCell(matches.first()->row(), 0);
            editor->findChild<QPushButton *>("jvmDenyListReset")->click();
        }
        QCOMPARE(deny->rowCount(), 1);
        deny->setCurrentCell(0, 0);
        QCOMPARE(deny->item(0, 0)->text(), "-Dfixture.blocked");
        QVERIFY(!editor->findChild<QPushButton *>("jvmDenyListReset")->isEnabled());
        tabs->setCurrentIndex(4);
        args->setPlainText("-XX:MaxHeapSize=3072M");
        tabs->setCurrentIndex(0);
        QCOMPARE(maximum->value(), 3072);
        maximum->setValue(0);
        QVERIFY(hint->text().contains("-Xmx2G"));
        args->setPlainText("-Xmx2G\n-Xmx4096M");
        QVERIFY(!save->isEnabled());
        args->setPlainText("--add-opens");
        QVERIFY(!save->isEnabled());
        args->setPlainText("-XX:+UseSerialGC\n-XX:+UseG1GC");
        QVERIFY(!save->isEnabled());
        args->setPlainText("-XX:+UseConcMarkSweepGC\n-Dkeep=value");
        gc->setCurrentIndex(gc->findData("-XX:+UseParallelGC"));
        QVERIFY(save->isEnabled());
        QCOMPARE(args->toPlainText(), "-XX:+UseParallelGC\n-Dkeep=value");
        gc->setCurrentIndex(0);
        QCOMPARE(args->toPlainText(), "-Dkeep=value");
        args->setPlainText("-Xmx2G\n-Dfixture.value=Some path 中文\n--add-opens\njava.base/java.lang=ALL-UNNAMED");
        QCOMPARE(maximum->value(), 2048);
        minimum->setValue(4096);
        QVERIFY(!save->isEnabled());
        minimum->setValue(64);
        maximum->setValue(512);
        gc->setCurrentIndex(1);
        QVERIFY(save->isEnabled());
        QVERIFY(editor->findChild<QSpinBox *>("G1ReservePercent")->isVisible());
        QVERIFY(editor->findChild<QPlainTextEdit *>("jvmPreview")->toPlainText().contains("-Xmx512M"));
        if (const auto screenshot = qEnvironmentVariable("ZML_JVM_SCREENSHOT"); !screenshot.isEmpty()) {
            QCoreApplication::processEvents();
            QVERIFY(editor->grab().save(screenshot));
            for (int i = 1; i < 5; ++i) {
                tabs->setCurrentIndex(i);
                QCoreApplication::processEvents();
                QVERIFY(editor->grab().save(screenshot + QString(".%1.png").arg(i)));
            }
            tabs->setCurrentIndex(0);
        }
        save->click();
        QVERIFY(editor->isVisible());
        page.findChild<QPushButton *>("saveLaunchSettings")->click();
        auto instance = chosen();
        instance.readConfig();
        instance.readJvmArgsConfig();
        QCOMPARE(instance.selectedJvm, javaHome());
        QCOMPARE(instance.selectedOnlineAccount, profile.uuid.toString(QUuid::Id128));
        const auto tokens = instance.getJvmArgs().toArgs();
        QVERIFY(tokens.contains("-Xms64M") && tokens.contains("-Xmx512M") && !tokens.contains("-Xmx2G"));
        QVERIFY(tokens.contains("-XX:+UseG1GC"));
        QVERIFY(tokens.contains("-Dfixture.value=Some path 中文"));
        QCOMPARE(instance.jvmArguments.last().arguments, (QStringList{"--add-opens", "java.base/java.lang=ALL-UNNAMED"}));
        const auto plan = instance.generateBootArg(profile);
        QVERIFY(plan && plan->jvmArguments.contains("-Xmx512M"));
        auto *versions = page.findChild<QComboBox *>("versionSelector");
        maximum->setValue(1024);
        versions->setCurrentIndex(versions->findData("base"));
        QCOMPARE(maximum->value(), 0);
        QVERIFY(!hint->text().contains("-Xmx2G"));
        auto *java = page.findChild<QComboBox *>("javaSelector");
        QCOMPARE(java->currentText(), java->itemText(0));
        versions->setCurrentIndex(versions->findData("child"));
        QCOMPARE(maximum->value(), 1024);
        QCOMPARE(java->currentText(), javaHome());
    }


    void instancePrimeRun() {
        QVERIFY(context->saveGameDirectories());
        HomePage page(*context, pageDownloads);
        page.resize(1100, 700);
        page.show();
        auto *option = page.findChild<QCheckBox *>("usePrimeRun");
#ifndef Q_OS_LINUX
        QVERIFY(!option);
#else
        auto *save = page.findChild<QPushButton *>("saveLaunchSettings");
        auto *graal = page.findChild<QCheckBox *>("useGraalVM");
        auto *tabs = page.findChild<QTabWidget *>("managementTabs");
        auto *versions = page.findChild<QComboBox *>("versionSelector");
        QVERIFY(option && graal && save && tabs && versions);
        QCOMPARE(option->parentWidget(), graal->parentWidget());
        QCOMPARE(tabs->tabText(2), QStringLiteral("启动设置"));
        tabs->setCurrentIndex(2);
        QVERIFY(!option->isEnabled());
        configurePage(page);
        QTRY_VERIFY(save->isEnabled());
        QVERIFY(option->isVisible() && !option->isChecked());
        option->click();
        save->click();
        if (const auto path = qEnvironmentVariable("ZML_PRIME_RUN_SCREENSHOT"); !path.isEmpty()) {
            QCoreApplication::processEvents();
            QVERIFY(page.grab().save(path));
        }
        versions->setCurrentIndex(versions->findData("base"));
        QVERIFY(!option->isChecked());
        versions->setCurrentIndex(versions->findData("child"));
        QVERIFY(option->isChecked());
        auto instance = chosen();
        instance.readConfig();
        QVERIFY(instance.usePrimeRun);
        const auto inherited = qgetenv("__NV_PRIME_RENDER_OFFLOAD");
        const auto forceEgl = qgetenv("SDL_VIDEO_FORCE_EGL");
        LaunchDownloads downloads;
        GameInstaller installer(downloads, nullptr, false);
        for (const auto *mode : {"process", "jni"}) {
            minecraft->launchMode = mode;
            OfflineLaunchController controller(*context);
            QSignalSpy done(&controller, &OfflineLaunchController::finished);
            QByteArray output;
            connect(&controller, &OfflineLaunchController::sendLog, this,
                    [&](const QByteArray &bytes) { output += bytes; });
            minecraft->launchInstance(instance, profile, controller, installer);
            QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 10000);
            QCOMPARE(done.first().first().toInt(), 0);
            QVERIFY2(output.contains("prime=1,NVIDIA_only,nvidia"), output.constData());
            QVERIFY2(output.contains("forceEgl=" + (forceEgl.isNull() ? QByteArray("0") : forceEgl)), output.constData());
            QCOMPARE(qgetenv("SDL_VIDEO_FORCE_EGL"), forceEgl);
            QCOMPARE(qgetenv("__NV_PRIME_RENDER_OFFLOAD"), inherited);
        }
        option->click();
        save->click();
        instance.readConfig();
        QVERIFY(!instance.usePrimeRun);
#endif
    }

    void instanceGraalVM() {
        const auto game = minecraft->dotMinecraftDirectory;
        QVERIFY(write(context->launcherConfig, R"({"useGraalVM":true,"scanJavaOnStartup":false})"));
        QVERIFY(write(game.filePath("instances/other/zml/config.json"), R"({"minecraftVersion":"base"})"));
        QVERIFY(context->saveGameDirectories());
        AppContext restored(context->launcherProfileDir);
        restored.OnlineProfiles = {profile};
        HomePage page(restored, pageDownloads);
        page.resize(1100, 700);
        page.show();
        auto *versions = page.findChild<QComboBox *>("versionSelector");
        auto *option = page.findChild<QCheckBox *>("useGraalVM");
        auto *save = page.findChild<QPushButton *>("saveLaunchSettings");
        auto *tabs = page.findChild<QTabBar *>("homeTabs");
        auto *report = page.findChild<QPlainTextEdit *>("diagnosticReport");
        QVERIFY(versions && option && save && tabs && report);
        auto *sections = page.findChild<QTabWidget *>("managementTabs");
        const auto showTab = [tabs, sections](const QString &name) {
            if (name == "启动设置") {
                sections->setCurrentIndex(2);
                return;
            }
            sections->setCurrentIndex(0);
            for (int i = 0; i < tabs->count(); ++i)
                if (tabs->tabText(i) == name) {
                    tabs->setCurrentIndex(i);
                    return;
                }
            QFAIL(qPrintable(name));
        };
        showTab("启动设置");
        QVERIFY(!option->isEnabled());
        versions->setCurrentIndex(versions->findData("child"));
        QTRY_VERIFY(save->isEnabled());
        QVERIFY(option->isVisible() && option->isEnabled() && !option->isChecked());
        option->click();
        QVERIFY(page.findChild<QLabel *>("javaAutoHint")->text().contains("GraalVM"));
        if (const auto path = qEnvironmentVariable("ZML_GRAALVM_SCREENSHOT"); !path.isEmpty()) {
            QCoreApplication::processEvents();
            QVERIFY(page.grab().save(path));
        }
        showTab("启动诊断");
        QVERIFY(report->toPlainText().contains("已开启 GraalVM"));
        showTab("启动设置");
        save->click();
        const auto config = chosen().config;
        QVERIFY(QJsonDocument::fromJson(read(config)).object()["useGraalVM"].toBool());
        showTab("启动诊断");
        versions->setCurrentIndex(versions->findData("base"));
        QVERIFY(!report->toPlainText().contains("已开启 GraalVM"));
        showTab("启动设置");
        versions->setCurrentIndex(versions->findData("other"));
        QVERIFY(!option->isChecked());
        option->click();
        save->click();
        page.reloadDirectory(game.absolutePath());
        QCOMPARE(versions->currentData().toString(), "other");
        QVERIFY(option->isChecked());
        versions->setCurrentIndex(versions->findData("child"));
        QVERIFY(option->isChecked());

        // 测试环境禁用工具链搜索，确认启动会话确实走 Native Image 准备流程。
        auto *launch = page.findChild<QPushButton *>("launchGame");
        QVERIFY(launch && launch->isEnabled());
        launch->click();
        auto *session = page.runSessions().find(chosen().directory);
        QVERIFY(session && session->usesGraalVM());
        QTRY_VERIFY(!session->active());
        QVERIFY2(session->error().contains("GraalVM"), qPrintable(session->error()));
        option->click();
        page.findChild<QComboBox *>("javaSelector")->setEditText(javaHome());
        launch->click();
        QVERIFY(!session->usesGraalVM());
        QTRY_VERIFY_WITH_TIMEOUT(!session->active(), 10000);
        QCOMPARE(session->exitCode().value_or(-1), 0);
        QCOMPARE(QJsonDocument::fromJson(read(config)).object()["useGraalVM"], QJsonValue(false));
        versions->setCurrentIndex(versions->findData("other"));
        QVERIFY(option->isChecked());
    }

    void settingsPersistence() {
        auto instance = chosen();
        instance.selectedOfflineAccount = profile.launchAccount()->uuid.toString(QUuid::Id128);
        instance.jvmArguments = {JvmArgConfig{{"-Xmx1G"}}};
        instance.writeConfig();
        instance.writeJvmArgsConfig();
        QVERIFY(instance.jvmArgsConfigPath().contains("versions/child/zml/"));
        OfflineProfile legacy;
        legacy.username = "Steve";
        legacy.uuid = QUuid::createUuid(); // 已有自定义 UUID 必须保留。
        context->OfflineProfiles = {legacy};
        const auto onlinePath = context->launcherProfileDir.filePath("onlineProfiles.json");
        const QByteArray sentinel = "[]\n";
        QVERIFY(write(onlinePath, sentinel));
        MicrosoftOnlineProfile online;
        online.refreshToken = "must-not-be-written-by-offline-launch";
        context->OnlineProfiles.append(online);
        QVERIFY(context->saveOfflineProfiles());
        context->minecraftDirs.first().launchMode = "jni";
        QVERIFY(context->saveGameDirectories());
        QCOMPARE(read(onlinePath), sentinel);
        AppContext restored(context->launcherProfileDir);
        QCOMPARE(restored.OfflineProfiles.size(), 1);
        QCOMPARE(restored.OfflineProfiles.first().uuid, legacy.uuid);
        QVERIFY(!restored.OfflineProfiles.first().launchAccount());
        QVERIFY(!restored.minecraftDirs.isEmpty());
        QCOMPARE(restored.minecraftDirs.first().launchMode, "jni");
        QCOMPARE(DotMinecraft::open(minecraft->dotMinecraftDirectory, restored)->launchMode, "jni");
        const auto &instances = restored.minecraftDirs.first().instances;
        const auto found = std::find_if(instances.begin(), instances.end(), [](const Instance &value) {
            return value.versionDirectory.dirName() == "child";
        });
        QVERIFY(found != instances.end());
        QVERIFY(found->usingVersion);
        QCOMPARE(found->directory, found->versionDirectory);
        QCOMPARE(found->selectedJvm, javaHome());
        QCOMPARE(found->jvmArguments.first().arguments, QStringList{"-Xmx1G"});
    }

    void launchInstance_data() {
        QTest::addColumn<QString>("scenario");
        for (const auto &scenario : {"existing", "install", "independent-install", "custom-install", "fabric-install", "cancel-loader", "online-unavailable", "download-failure", "cancel", "cancel-early", "loader", "bad-mode", "corrupt"})
            QTest::newRow(scenario) << QString(scenario);
    }
    void launchInstance() {
        QFETCH(QString, scenario);
        LaunchDownloads downloads;
        GameInstaller installer(downloads, nullptr, false);
        OfflineLaunchController controller(*context);
        QSignalSpy done(&controller, &OfflineLaunchController::finished);
        QSignalSpy errors(&controller, &OfflineLaunchController::failed);
        QSignalSpy installed(&installer, &GameInstaller::installationFinished);
        QSignalSpy resolved(&controller, &OfflineLaunchController::instanceResolved);
        if (scenario == "cancel-early")
            connect(&controller, &OfflineLaunchController::phaseChanged, this, [&](auto phase) {
                if (phase == OfflineLaunchController::Phase::Resolving) controller.stop();
            });
        QByteArray output;
        connect(&controller, &OfflineLaunchController::sendLog, this, [&](const QByteArray &bytes) { output += bytes; });
        auto instance = chosen();
        if (scenario == "bad-mode") minecraft->launchMode = "invalid";
        if (scenario == "corrupt") QVERIFY(write(instance.versionDirectory.filePath("child.json"), "broken"));
        const bool missing = scenario != "existing" && scenario != "bad-mode" && scenario != "corrupt" && scenario != "online-unavailable";
        if (missing) {
            instance.versionAsInstance = false;
            auto json = metadata;
            auto client = descriptor(read(clientPath()));
            client.insert("url", "https://fixture.test/client");
            json.insert("downloads", QJsonObject{{"client", client}});
            auto index = json["assetIndex"].toObject();
            index.insert("url", "https://fixture.test/index");
            json.insert("assetIndex", index);
            const auto bytes = QJsonDocument(json).toJson();
            const auto digest = QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha1).toHex());
            downloads.responses.insert("https://fixture.test/json", bytes);
            downloads.responses.insert("https://fixture.test/client", read(clientPath()));
            downloads.responses.insert("https://fixture.test/index", read(minecraft->dotMinecraftDirectory.filePath("assets/indexes/offline.json")));
            const QJsonObject manifest{{"versions", QJsonArray{QJsonObject{{"id", "base"}, {"type", "release"},
                {"url", "https://fixture.test/json"}, {"sha1", digest}, {"releaseTime", "2026-01-01T00:00:00Z"}}}}};
            downloads.responses.insert("https://piston-meta.mojang.com/mc/game/version_manifest_v2.json", QJsonDocument(manifest).toJson());
            if (scenario != "independent-install") {
                QVERIFY(QDir(minecraft->dotMinecraftDirectory.filePath("versions/base")).removeRecursively());
                QVERIFY(QDir(minecraft->dotMinecraftDirectory.filePath("versions/child")).removeRecursively());
            }
            QVERIFY(QFile::remove(minecraft->dotMinecraftDirectory.filePath("assets/indexes/offline.json")));
            if (scenario == "download-failure") downloads.responses.remove("https://fixture.test/client");
            if (scenario == "fabric-install" || scenario == "cancel-loader") {
                if (scenario == "cancel-loader") {
                    connect(&installer, &GameInstaller::installationTaskAdded, &controller,
                            [&](const QString &, const DownloadTaskPtr &task) {
                        if (task->urls().first().startsWith("https://meta.fabricmc.net/")) controller.stop();
                    });
                }
                instance.requiredVersion.fabricVersion = "0.16.0";
                const QByteArray libBytes = QByteArrayLiteral("fabric-dummy-lib");
                const auto libSha1 = QString::fromLatin1(QCryptographicHash::hash(libBytes, QCryptographicHash::Sha1).toHex());
                const QJsonObject fabricProfile{
                    {"id", "fabric-loader-0.16.0-base"},
                    {"inheritsFrom", "base"},
                    {"mainClass", "OfflineFixture"},
                    {"libraries", QJsonArray{QJsonObject{
                        {"name", "net.fabricmc:dummy-loader:0.16.0"},
                        {"url", "https://fixture.test/maven/"},
                        {"sha1", libSha1},
                        {"size", libBytes.size()}}}}};
                downloads.responses.insert("https://meta.fabricmc.net/v2/versions/loader/base/0.16.0/profile/json",
                                           QJsonDocument(fabricProfile).toJson());
                downloads.responses.insert("https://fixture.test/maven/net/fabricmc/dummy-loader/0.16.0/dummy-loader-0.16.0.jar",
                                           libBytes);
            }
            if (scenario == "loader") instance.requiredVersion.optifineVersion = "HD_U_I6";
            if (scenario == "cancel") downloads.delay = 50;
        }
        if (scenario == "custom-install") {
            SnapshotProfile custom;
            const Profile &base = custom;
            minecraft->launchInstance(instance, base, controller, installer);
            // 任意自定义资料不能授权安装和启动。
            QVERIFY(downloads.requests.isEmpty());
        } else if (scenario == "online-unavailable") {
            MicrosoftOnlineProfile online;
            minecraft->launchInstance(instance, online, controller, installer);
        } else {
            minecraft->launchInstance(instance, profile, controller, installer);
        }
        if (scenario == "cancel") controller.stop();
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 15000);
        const bool success = scenario == "existing" || scenario == "install" || scenario == "independent-install" || scenario == "fabric-install";
        if (success) QVERIFY2(errors.isEmpty(), qPrintable(errors.isEmpty() ? QString::fromUtf8(output) : errors.first().first().toString()));
        QCOMPARE(done.first().first().toInt(), success ? 0 : -1);
        QCOMPARE(errors.count(), success || scenario.startsWith("cancel") ? 0 : 1);
        QVERIFY(!controller.isBusy());
        if (success) QVERIFY(output.contains("AUTH_OK Notch"));
        else QVERIFY(!output.contains("AUTH_OK"));
        if (!missing || scenario == "loader" || scenario == "cancel-early") QVERIFY(downloads.requests.isEmpty());
        QCOMPARE(resolved.size(), success && missing ? 1 : 0);
        if (scenario == "fabric-install" || scenario == "cancel-loader") {
            QTRY_COMPARE_WITH_TIMEOUT(installed.count(), 2, 10000);
            QCOMPARE(done.count(), 1);
            QVERIFY(!controller.isBusy());
            QCOMPARE(installed.last().first().toString(), "[Managed]base-Fabric-0.16.0");
            const auto path = minecraft->dotMinecraftDirectory.filePath("versions/[Managed]base-Fabric-0.16.0");
            QVERIFY(QFileInfo::exists(QDir(path).filePath("[Managed]base-Fabric-0.16.0.json")));
            const auto cfg = QJsonDocument::fromJson(read(QDir(path).filePath("zml/version.json"))).object();
            QCOMPARE(cfg["fabricVersion"].toString(), "0.16.0");
            QVERIFY(cfg["managed"].toBool());
            QVERIFY(QFileInfo::exists(minecraft->dotMinecraftDirectory.filePath("libraries/net/fabricmc/dummy-loader/0.16.0/dummy-loader-0.16.0.jar")));
        }
        if (scenario == "install" || scenario == "independent-install") {
            QCOMPARE(installed.count(), 1);
            QCOMPARE(installed.first().first().toString(), "[Managed]base");
            const auto path = minecraft->dotMinecraftDirectory.filePath("versions/[Managed]base");
            QVERIFY(QFileInfo::exists(QDir(path).filePath("[Managed]base.json")));
            QVERIFY(QFileInfo::exists(QDir(path).filePath("[Managed]base.jar")));
            QVERIFY(QJsonDocument::fromJson(read(QDir(path).filePath("zml/version.json"))).object()["managed"].toBool());
            if (scenario == "independent-install") QVERIFY(QFileInfo::exists(clientPath()));
            context->initializeInstances(*minecraft);
            QVERIFY(std::none_of(minecraft->instances.cbegin(), minecraft->instances.cend(), [](const Instance &entry) {
                return entry.versionDirectory.dirName() == "[Managed]base";
            }));
        }
        if (scenario == "download-failure") QVERIFY(!QFileInfo::exists(minecraft->dotMinecraftDirectory.filePath("versions/[Managed]base/[Managed]base.json")));
        if (scenario == "cancel") { QTest::qWait(100); QCOMPARE(done.count(), 1); }
    }

    void mmcLaunchRepair() {
        const QDir game = minecraft->dotMinecraftDirectory;
        const auto pack = root->filePath("MMC.zip");
        LaunchDownloads downloads;
        auto artifact = [&](QString file, QString path) {
            const auto bytes = read(file);
            auto item = descriptor(bytes);
            const auto url = "https://libraries.minecraft.net/" + path;
            downloads.responses.insert(url, bytes);
            item.insert("url", url);
            return item;
        };
        auto index = artifact(game.filePath("assets/indexes/offline.json"), "index");
        index.insert("id", "offline");
        const auto client = artifact(clientPath(), "client.jar");
        auto lib = metadata["libraries"].toArray().first().toObject();
        const auto native = artifact(game.filePath("libraries/test/native.jar"), "native.jar");
        lib["downloads"] = QJsonObject{{"classifiers", QJsonObject{{"natives-linux-64", native}, {"natives-windows-64", native}}}};
        const auto args = metadata["arguments"].toObject()["game"].toArray().toVariantList();
        QStringList tokens;
        for (const auto &arg : args) tokens.append(arg.toString());
        const QJsonObject patch{{"uid", "net.minecraft"}, {"version", "base"}, {"mainClass", "OfflineFixture"},
            {"minecraftArguments", tokens.join(' ')}, {"assetIndex", index}, {"libraries", QJsonArray{lib}},
            {"mainJar", QJsonObject{{"downloads", QJsonObject{{"artifact", client}}}}}};
        QVERIFY(write(pack, archiveFiles({{"mmc-pack.json", R"({"formatVersion":1,"components":[{"uid":"net.minecraft","version":"base"}]})"},
                                          {"patches/net.minecraft.json", QJsonDocument(patch).toJson()}})));
        auto plan = zml::lifecycle::previewImport(game, pack, "Modded");
        QVERIFY2(plan, qPrintable(plan ? QString() : plan.error()));
        QVERIFY(zml::lifecycle::restore(*plan));
        auto reopened = DotMinecraft::open(game, *context);
        QVERIFY(reopened);
        auto found = std::ranges::find_if(reopened->instances, [](const Instance &i) { return i.name() == "Modded"; });
        QVERIFY(found != reopened->instances.end());
        auto instance = *found;
        instance.selectedJvm = javaHome();
        const auto name = "[MMC]" + instance.requiredVersion.mmcPatchHash;
        const auto base = game.filePath("versions/" + name + "/" + name);
        const auto json = read(base + ".json");
        QVERIFY(!json.isEmpty() && !QFile::exists(base + ".jar"));
        QVERIFY(QFile::remove(game.filePath("assets/indexes/offline.json")));
        GameInstaller installer(downloads, nullptr, false);
        QSignalSpy installs(&installer, &GameInstaller::installationFinished);
        for (int pass = 0; pass < 2; ++pass) {
            OfflineLaunchController controller(*context);
            QSignalSpy done(&controller, &OfflineLaunchController::finished);
            QSignalSpy errors(&controller, &OfflineLaunchController::failed);
            reopened->launchInstance(instance, profile, controller, installer);
            QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 15000);
            QVERIFY2(errors.isEmpty(), qPrintable(errors.isEmpty() ? QString() : errors.first().first().toString()));
            QCOMPARE(done.first().first().toInt(), 0);
            QCOMPARE(installs.size(), 1);
            QCOMPARE(read(base + ".jar"), read(clientPath()));
            QCOMPARE(read(base + ".json"), json);
        }
    }

    void prismImport() {
        const auto game = minecraft->dotMinecraftDirectory;
        LaunchDownloads downloads;
        GameInstaller service(downloads, nullptr, false);
        service.completedManifests.set();
        InstanceManagementPage page(*context, service);
        page.show();
        QSignalSpy changed(&page, &InstanceManagementPage::instancesChanged);
        QSignalSpy tasks(&page, &InstanceManagementPage::taskAdded);
        const QByteArray pack = R"({"formatVersion":1,"components":[{"uid":"net.minecraft","version":"base"}]})";
        const auto file = root->filePath("prism.zip");
        QVERIFY(write(file, archiveFiles({{"GTNH/mmc-pack.json", pack}, {"GTNH/.minecraft/config/test", "zip"}})));
        const auto manifest = root->filePath("MultiMC/mmc-pack.json");
        QVERIFY(write(manifest, pack));
        QVERIFY(write(root->filePath("MultiMC/minecraft/config/test"), "folder"));
        QTimer timer;
        connect(&timer, &QTimer::timeout, this, [&] {
            auto *modal = QApplication::activeModalWidget();
            if (auto *picker = qobject_cast<QFileDialog *>(modal)) {
                picker->setDirectory(QFileInfo(file).absolutePath());
                picker->findChild<QLineEdit *>("fileNameEdit")->setText(QFileInfo(file).fileName());
                static_cast<QDialog *>(picker)->accept();
            } else if (auto *name = qobject_cast<QInputDialog *>(modal)) {
                name->setTextValue("FromZip");
                name->accept();
            } else if (modal && modal->objectName() == "lifecyclePreview") {
                modal->findChild<QPushButton *>("lifecycleApply")->click();
            }
        });
        timer.start(10);
        const bool nativeDisabled = QApplication::testAttribute(Qt::AA_DontUseNativeDialogs);
        QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
        page.findChild<QPushButton *>("importModpack")->click();
        QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, nativeDisabled);
        QTRY_COMPARE(changed.size(), 1);
        QCOMPARE(read(game.filePath("instances/FromZip/config/test")), "zip");
        page.importModpack(manifest, "FromDirectory");
        QTRY_COMPARE(changed.size(), 2);
        QCOMPARE(read(game.filePath("instances/FromDirectory/config/test")), "folder");
        QCOMPARE(DotMinecraft::open(game, *context)->selectedInstance, "FromDirectory");
        QCOMPARE(tasks.size(), 0);
    }

    void modpackImport() {
        const auto game = minecraft->dotMinecraftDirectory;
        const QDir base(game.filePath("versions/[Managed]base"));
        QVERIFY(write(base.filePath("[Managed]base.json"), QJsonDocument(metadata).toJson()));
        QVERIFY(write(base.filePath("[Managed]base.jar"), read(clientPath())));
        QVERIFY(write(base.filePath("zml/version.json"), R"({"managed":true,"minecraftVersion":"base"})"));

        const QString url = "https://cdn.modrinth.com/example.jar";
        const QJsonObject mod{{"path", "mods/example.jar"}, {"fileSize", 3}, {"hashes", descriptor("mod")},
                              {"downloads", QJsonArray{url}}};
        const QJsonObject server{{"env", QJsonObject{{"client", "unsupported"}}}};
        QJsonObject index{{"formatVersion", 1}, {"game", "minecraft"}, {"name", "Demo"},
                          {"dependencies", QJsonObject{{"minecraft", "base"}}}, {"files", QJsonArray{mod, server}}};
        const auto file = root->filePath("demo.mrpack");
        for (const QString path : {"overrides/../escape", "overrides/zml/config.json", "client-overrides/C:/bad"}) {
            QVERIFY(write(file, archiveFiles({{"modrinth.index.json", QJsonDocument(index).toJson()}, {path, "bad"}})));
            QVERIFY(!Modpack::unpack(file, game));
        }
        QVERIFY(write(file, archiveFiles({{"modrinth.index.json", QJsonDocument(index).toJson()},
            {"client-overrides/config/test", "client"}, {"overrides/config/test", "common"},
            {"server-overrides/other", "server"}})));
        LaunchDownloads downloads;
        GameInstaller service(downloads, nullptr, false);
        service.completedManifests.set();
        InstanceManagementPage page(*context, service);
        QSignalSpy changed(&page, &InstanceManagementPage::instancesChanged);
        QSignalSpy tasks(&page, &InstanceManagementPage::taskAdded);
        auto *button = page.findChild<QPushButton *>("importModpack");
        QVERIFY(button && button->isEnabled());
        const QDir target(game.filePath("instances/Demo"));
        downloads.responses[url] = "bad";
        page.importModpack(file, "Demo");
        QTRY_VERIFY(button->isEnabled());
        QCOMPARE(tasks.count(), 1);
        QVERIFY(!target.exists());
        QCOMPARE(changed.count(), 0);
        downloads.responses[url] = "mod";
        page.importModpack(file, "Demo");
        QTRY_VERIFY(button->isEnabled());
        QVERIFY2(changed.count() == 1, qPrintable(page.findChild<QLabel *>("instanceManagementStatus")->text()));
        QCOMPARE(read(target.filePath("mods/example.jar")), "mod");
        QCOMPARE(read(target.filePath("config/test")), "client");
        QVERIFY(!target.exists("other"));
        QVERIFY(target.exists("zml/config.json"));
        QCOMPARE(DotMinecraft::open(game, *context)->selectedInstance, "Demo");
        page.importModpack(file, "Demo");
        QTRY_VERIFY(button->isEnabled());
        QCOMPARE(tasks.count(), 2);
        QCOMPARE(changed.count(), 1);
    }

    void curseModPage() {
        ResourceScenarios::curseModPage(*context, *minecraft);
    }

    void cursePackImport() {
        ResourceScenarios::cursePackImport(*context, minecraft->dotMinecraftDirectory, QDir(root->path()), metadata);
    }

    void quiltInstall() {
        ResourceScenarios::quiltInstall(*context, minecraft->dotMinecraftDirectory, metadata, profile, javaHome());
    }

    void resourceCards() {
        ResourceScenarios::resourceCards(*context, *minecraft, QDir(root->path()));
    }

    void resourcePage() {
        ResourceScenarios::resourcePage(*context, *minecraft, QDir(root->path()));
    }

    void modpackSearch() {
        ResourceScenarios::modpackSearch(*context, minecraft->dotMinecraftDirectory, metadata);
    }

    void resourceStorage() {
        ResourceScenarios::resourceStorage(*minecraft, QDir(root->path()));
    }

    void installedMods() {
        const auto instance = chosen();
        const auto jar = [](QString id, QString name, const QByteArray &icon = {}) {
            QJsonObject metadata{{"id", id}, {"name", name}, {"version", "1.2.3"}};
            QList<QPair<QString, QByteArray>> entries;
            if (!icon.isEmpty()) {
                metadata.insert("icon", "assets/sample/star.png");
                entries.append({"assets/sample/star.png", icon});
            }
            entries.append({"fabric.mod.json", QJsonDocument(metadata).toJson()});
            return archiveFiles(entries);
        };
        const auto game = instance.directory;
        QImage star(64, 64, QImage::Format_ARGB32);
        star.fill(QColor("#252759"));
        QPainter painter(&star);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor("#ffdb80"));
        painter.drawPolygon(QPolygon{{31, 6}, {38, 25}, {57, 32}, {38, 39},
                                     {31, 58}, {24, 39}, {5, 32}, {24, 25}});
        painter.drawEllipse(QPoint(49, 13), 4, 4);
        painter.drawEllipse(QPoint(13, 46), 3, 3);
        painter.end();
        QBuffer icon;
        QVERIFY(icon.open(QIODevice::WriteOnly) && star.save(&icon, "PNG"));
        QVERIFY(write(game.filePath("mods/first.jar"), jar("zml_sample", "星空渲染", icon.data())));
        QVERIFY(write(game.filePath("mods/second.jar"), jar("demo_world", "World Tools")));
        QVERIFY(write(game.filePath("zml/disabled-mods/map.jar"), jar("demo_maps", "地图扩展")));
        QVERIFY(write(game.filePath("zml/disabled-mods/unknown.jar"), "unrecognized"));
        QVERIFY(minecraft->selectInstance("child"));
        GameInstaller service(pageDownloads, nullptr, false);
        service.completedManifests.set();
        TabManager tabs;
        auto *page = new InstanceManagementPage(*context, service);
        tabs.createTab("首页", new QWidget);
        tabs.createTab("实例管理", page);
        auto *resources = new ResourceDownloadPage(*context, pageDownloads, [](DownloadTaskPtr) {});
        tabs.createTab("资源下载", resources);
        connect(page, &InstanceManagementPage::downloadModsRequested, resources, [&](const QString &dir) {
            if (resources->selectInstance(dir)) tabs.selectTab(resources);
        });
        MainWindow window(tabs);
        window.show();
        tabs.selectTab(page);
        auto *sub = page->findChild<QTabWidget *>("managementTabs");
        auto *table = page->findChild<QTableView *>("installedModsTable");
        auto *search = page->findChild<QLineEdit *>("installedModsSearch");
        auto *filter = page->findChild<QComboBox *>("installedModsFilter");
        auto *widget = page->findChild<InstalledModsWidget *>();
        auto *refresh = page->findChild<QPushButton *>("refreshInstalledMods");
        auto *status = page->findChild<QLabel *>("installedModsStatus");
        QVERIFY(sub && table && search && filter && widget && refresh && status);
        QVERIFY(sub->isTabEnabled(1));
        sub->setCurrentIndex(1);
        QTRY_COMPARE(table->model()->rowCount(), 4);
        QVERIFY(table->isEnabled());
        const auto matches = table->model()->match(table->model()->index(0, InstalledModsModel::Name),
                                                   Qt::DisplayRole, "星空渲染", 1, Qt::MatchExactly);
        QCOMPARE(matches.size(), 1);
        QTRY_VERIFY(!matches.first().data(Qt::DecorationRole).value<QImage>().isNull());
        QCOMPARE(matches.first().data(Qt::DecorationRole).value<QImage>().pixelColor(48, 48), QColor("#ffdb80"));
        if (const auto path = qEnvironmentVariable("ZML_MODS_SCREENSHOT"); !path.isEmpty())
            QVERIFY(window.grab().save(path));
        filter->setCurrentIndex(3);
        QCOMPARE(table->model()->rowCount(), 1);
        filter->setCurrentIndex(1);
        QCOMPARE(table->model()->rowCount(), 2);
        table->sortByColumn(InstalledModsModel::Name, Qt::DescendingOrder);
        search->setText("ZML_SAMPLE");
        QCOMPARE(table->model()->rowCount(), 1);
        QCOMPARE(table->model()->index(0, InstalledModsModel::File).data().toString(), "first.jar");
        table->selectRow(0);
        page->findChild<QPushButton *>("disableMods")->click();
        QTRY_VERIFY(refresh->isEnabled());
        QVERIFY(game.exists("zml/disabled-mods/first.jar") && game.exists("mods/second.jar"));
        QCOMPARE(table->model()->rowCount(), 0);
        QVERIFY(!instance.mods.modIds().contains("zml_sample"));
        filter->setCurrentIndex(2);
        QCOMPARE(table->model()->rowCount(), 1);
        table->selectRow(0);
        table->setFocus();
        QTest::keyClick(table, Qt::Key_Space);
        QTRY_VERIFY(refresh->isEnabled());
        QVERIFY(game.exists("mods/first.jar"));
        filter->setCurrentIndex(1);
        search->clear();
        table->selectAll();
        page->findChild<QPushButton *>("disableMods")->click();
        QTRY_COMPARE(table->model()->rowCount(), 0);
        filter->setCurrentIndex(2);
        QCOMPARE(table->model()->rowCount(), 4);
        search->setText("second.jar");
        QVERIFY(table->model()->setData(table->model()->index(0, 0), Qt::Checked, Qt::CheckStateRole));
        QTRY_VERIFY(refresh->isEnabled());
        QVERIFY(game.exists("mods/second.jar") && !game.exists("mods/first.jar"));
        search->clear();
        filter->setCurrentIndex(0);

        const auto imported = root->filePath("added.jar");
        QVERIFY(write(imported, jar("added", "Added")));
        QMimeData mime;
        mime.setUrls({QUrl::fromLocalFile(imported)});
        QDragEnterEvent enter(QPoint(10, 10), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(widget, &enter);
        QVERIFY(enter.isAccepted());
        const auto reply = [](QMessageBox::StandardButton choice) {
            QTimer::singleShot(0, [choice] {
                if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget()))
                    box->button(choice)->click();
            });
        };
        QTimer acceptImport;
        connect(&acceptImport, &QTimer::timeout, this, [&] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                acceptImport.stop();
                box->button(QMessageBox::Ok)->click();
            }
        });
        acceptImport.start(10);
        QDropEvent drop({10, 10}, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(widget, &drop);
        QVERIFY(drop.isAccepted());
        QTRY_COMPARE(table->model()->rowCount(), 5);
        QVERIFY(game.exists("mods/added.jar") && QFile::exists(imported));
        search->setText("added");
        table->selectRow(0);
        auto *remove = page->findChild<QPushButton *>("uninstallMods");
        QVERIFY(remove->isEnabled());
        reply(QMessageBox::Cancel);
        remove->click();
        QVERIFY(game.exists("mods/added.jar"));
        reply(QMessageBox::Ok);
        remove->click();
        QTRY_COMPARE(table->model()->rowCount(), 0);
        QVERIFY(!game.exists("mods/added.jar") && QFile::exists(imported));
        QSignalSpy request(page, &InstanceManagementPage::downloadModsRequested);
        page->findChild<QPushButton *>("downloadMods")->click();
        QCOMPARE(request.size(), 1);
        QCOMPARE(request.first().first().toString(), game.absolutePath());
        QVERIFY(!page->isVisible() && resources->isVisible());
        auto *picker = resources->findChild<QComboBox *>("resourceInstancePicker");
        QVERIFY(picker && picker->currentText().contains("child"));
        tabs.selectTab(page);
        page->newInstance();
        QVERIFY(!sub->isTabEnabled(1));
        QCOMPARE(sub->currentIndex(), 0);
        QThreadPool::globalInstance()->waitForDone();
        QCoreApplication::processEvents();
        QCOMPARE(table->model()->rowCount(), 0);
    }

    void instanceManagement() {
        auto addManaged = [&](const QString &id) {
            const QDir path(minecraft->dotMinecraftDirectory.filePath("versions/[Managed]" + id));
            auto json = metadata; json.insert("id", id);
            return write(path.filePath(path.dirName() + ".json"), QJsonDocument(json).toJson()) &&
                write(path.filePath(path.dirName() + ".jar"), read(clientPath())) &&
                write(path.filePath("zml/version.json"), QJsonDocument(QJsonObject{{"managed", true}, {"minecraftVersion", id}}).toJson());
        };
        QVERIFY(addManaged("base"));
        QVERIFY(addManaged("other"));
        QVERIFY(minecraft->createInstanceFolder("Group"));
        QVERIFY(minecraft->writeInstanceNodes());
        GameInstaller service(pageDownloads, nullptr, false);
        service.completedManifests.set();
        service.release = {{"base", "release", {}, {}, {}}, {"other", "release", {}, {}, {}}};
        service.forge = {{"base", {"forge-old"}}, {"other", {"forge-new"}}};
        service.neoforge = {{"base", {"neo-old"}}, {"other", {"neo-new"}}};
        service.optifine = {{"base", {"optifine-old"}}};
        service.fabric = {{"base", {"fabric-old"}}};
        TabManager tabs;
        auto &page = *new InstanceManagementPage(*context, service);
        tabs.createTab("首页", new QWidget);
        tabs.createTab("实例管理", &page);
        MainWindow window(tabs);
        window.resize(1200, 800);
        window.show();
        tabs.selectTab(&page);
        auto *mc = page.findChild<QComboBox *>("managementMinecraftVersion");
        auto *forge = page.findChild<QComboBox *>("managementForge");
        auto *neo = page.findChild<QComboBox *>("managementNeoForge");
        auto *fabric = page.findChild<QComboBox *>("managementFabric");
        auto *name = page.findChild<QLineEdit *>("managementInstanceName");
        auto *versionMode = page.findChild<QCheckBox *>("managementAsVersion");
        auto *apply = page.findChild<QPushButton *>("applyInstanceManagement");
        auto *message = page.findChild<QLabel *>("instanceManagementStatus");
        QSignalSpy changed(&page, &InstanceManagementPage::instancesChanged);
        QVERIFY(mc && forge && neo && name && versionMode && apply);
        QCOMPARE(versionMode->text(), QStringLiteral("版本绑定实例"));
        auto *scroll = page.findChild<QScrollArea *>("managementSettingsScroll");
        auto *forgeCard = page.findChild<QWidget *>("managementForgeCard");
        auto *neoCard = page.findChild<QWidget *>("managementNeoForgeCard");
        QVERIFY(scroll && forgeCard && neoCard);
        for (const auto *id : {"Minecraft", "Forge", "NeoForge", "Fabric", "OptiFine",
                               "LiteLoader", "Rift", "CleanroomLoader", "Quilt"}) {
            const auto path = QStringLiteral(":/instance-icons/%1.png").arg(id);
            QVERIFY2(!QImage(path).isNull(), qPrintable(path));
        }
        QTRY_VERIFY(neoCard->x() > forgeCard->x());
        QTRY_COMPARE(scroll->verticalScrollBar()->maximum(), 0);
        auto *summary = forgeCard->findChild<QLabel *>("instanceSettingSummary");
        QVERIFY(summary);
        const auto available = summary->text();
        forge->setCurrentIndex(forge->findData("forge-old"));
        QVERIFY(!forge->currentData().toString().isEmpty());
        QVERIFY(summary->text() != available);
        QVERIFY(ResourceScenarios::capture(window, "settings"));
        window.resize(800, 800);
        QTRY_VERIFY(neoCard->y() > forgeCard->geometry().bottom());
        QTRY_VERIFY(scroll->verticalScrollBar()->maximum() > 0);
        QCOMPARE(scroll->horizontalScrollBar()->maximum(), 0);
        QVERIFY(ResourceScenarios::capture(window, "settings-narrow"));
        scroll->verticalScrollBar()->setValue(scroll->verticalScrollBar()->maximum());
        auto *quilt = page.findChild<QComboBox *>("managementQuilt");
        QVERIFY(quilt && scroll->viewport()->rect().contains(quilt->mapTo(scroll->viewport(), quilt->rect().center())));
        QVERIFY(apply->isVisible());
        window.resize(1200, 800);
        QTRY_VERIFY(neoCard->x() > forgeCard->x());
        QTRY_COMPARE(scroll->verticalScrollBar()->maximum(), 0);
        mc->setCurrentIndex(mc->findData("other"));
        QCOMPARE(summary->text(), available);
        QVERIFY(forge->currentData().toString().isEmpty());
        QVERIFY(neo->currentData().toString().isEmpty());
        QCOMPARE(forge->findData("forge-old"), -1);
        QVERIFY(forge->findData("forge-new") > 0);
        forge->setCurrentIndex(forge->findData("forge-new"));
        neo->setCurrentIndex(neo->findData("neo-new"));
        QVERIFY(forge->currentData().toString().isEmpty());
        mc->setCurrentIndex(mc->findData("base"));
        name->setText("Solo");
        QTest::mouseClick(apply, Qt::LeftButton);
        QCOMPARE(changed.count(), 1);
        const auto instanceConfig = minecraft->dotMinecraftDirectory.filePath("instances/Solo/zml/config.json");
        QVERIFY(QFileInfo::exists(instanceConfig));
        QVERIFY(!QFileInfo::exists(minecraft->dotMinecraftDirectory.filePath("versions/Solo/Solo.json")));
        QVERIFY(!versionMode->isVisible());
        QVERIFY(name->isReadOnly());
        // 编辑独立实例保留存档与其他配置字段。
        const auto sentinel = minecraft->dotMinecraftDirectory.filePath("instances/Solo/worlds/keep.txt");
        QVERIFY(write(sentinel, "world"));
        auto config = QJsonDocument::fromJson(read(instanceConfig)).object();
        config.insert("selectedJvm", javaHome());
        QVERIFY(write(instanceConfig, QJsonDocument(config).toJson()));
        mc->setCurrentIndex(mc->findData("other"));
        QTest::mouseClick(apply, Qt::LeftButton);
        QCOMPARE(changed.count(), 2);
        QCOMPARE(QJsonDocument::fromJson(read(instanceConfig)).object()["minecraftVersion"].toString(), "other");
        QCOMPARE(QJsonDocument::fromJson(read(instanceConfig)).object()["selectedJvm"].toString(), javaHome());
        QCOMPARE(read(sentinel), QByteArray("world"));
        auto reopened = DotMinecraft::open(minecraft->dotMinecraftDirectory, *context);
        QVERIFY(reopened);
        auto solo = std::find_if(reopened->instances.cbegin(), reopened->instances.cend(), [](const Instance &i) { return i.name() == "Solo"; });
        QVERIFY(solo != reopened->instances.cend());
        QVERIFY(!solo->versionAsInstance);
        QCOMPARE(solo->requiredVersion.minecraftVersion, "other");
        QVERIFY(solo->usingVersion);
        QVERIFY(solo->directory.path().endsWith("instances/Solo"));
        QVERIFY(solo->instanceDirectory.path().endsWith("instances/Solo"));
        QVERIFY(solo->generateBootArg(profile));
        page.newInstance();
        QVERIFY(versionMode->isVisible());
        name->setText("VersionEntry");
        mc->setCurrentIndex(mc->findData("base"));
        versionMode->setChecked(true);
        QTest::mouseClick(apply, Qt::LeftButton);
        QCOMPARE(changed.count(), 3);
        const auto entry = minecraft->dotMinecraftDirectory.filePath("versions/VersionEntry/VersionEntry.json");
        QVERIFY(QFileInfo::exists(entry));
        QCOMPARE(QJsonDocument::fromJson(read(entry)).object()["inheritsFrom"].toString(), "[Managed]base");
        QVERIFY(!QFileInfo::exists(minecraft->dotMinecraftDirectory.filePath("instances/VersionEntry")));
        // 已安装的版本只读，清单更新也不能重新启用编辑；模型拒绝改写，保留侵入式修改。
        QVERIFY(!mc->isEnabled());
        QVERIFY(!forge->isEnabled());
        QVERIFY(!apply->isVisible());
        QCoreApplication::processEvents();
        QVERIFY(ResourceScenarios::capture(window, "settings-readonly"));
        emit service.ready(GameInstaller::Forge);
        QVERIFY(!mc->isEnabled());
        QVERIFY(!forge->isEnabled());
        const auto originalEntry = read(entry);
        const auto customJar = QFileInfo(entry).dir().filePath("VersionEntry.jar");
        QVERIFY(write(customJar, "custom-patched-jar"));
        auto versionRoot = DotMinecraft::open(minecraft->dotMinecraftDirectory, *context);
        QVERIFY(versionRoot);
        auto dependency = std::find_if(versionRoot->versions.cbegin(), versionRoot->versions.cend(), [](const Version &v) {
            return v.canUseForIndependentInstance() && v.spec.minecraftVersion == "other";
        });
        QVERIFY(dependency != versionRoot->versions.cend());
        QVERIFY(!versionRoot->storeInstance("VersionEntry", dependency->spec, true, *dependency, false));
        QCOMPARE(read(entry), originalEntry);
        QCOMPARE(read(customJar), QByteArray("custom-patched-jar"));
        page.newInstance();
        name->setText("Group");
        QVERIFY(mc->isEnabled());
        QVERIFY(apply->isVisible());
        QTest::mouseClick(apply, Qt::LeftButton);
        QCOMPARE(changed.count(), 3);
        QVERIFY(!QFileInfo::exists(minecraft->dotMinecraftDirectory.filePath("instances/Group")));
        name->setText("Unsupported");
        auto *optifine = page.findChild<QComboBox *>("managementOptiFine");
        auto *choose = page.findChild<QPushButton *>("chooseOptiFineInstaller");
        QVERIFY(choose && !choose->isVisible());
        optifine->setCurrentIndex(optifine->findData("optifine-old"));
        QVERIFY(choose->isVisible());
        QCoreApplication::processEvents();
        QVERIFY(ResourceScenarios::capture(window, "settings-optifine"));
        forge->setCurrentIndex(forge->findData("forge-old"));
        QVERIFY(!choose->isVisible());
        optifine->setCurrentIndex(optifine->findData("optifine-old"));
        QTest::mouseClick(apply, Qt::LeftButton);
        QCOMPARE(changed.count(), 3);
        QVERIFY(message->text().contains(QStringLiteral("可信的本地安装包")));
        QVERIFY(pageDownloads.requests.isEmpty());
        AppContext restored(context->launcherProfileDir);
        auto persisted = DotMinecraft::open(minecraft->dotMinecraftDirectory, restored);
        QVERIFY(persisted);
        QVERIFY(std::any_of(persisted->instances.cbegin(), persisted->instances.cend(), [](const Instance &i) { return i.name() == "Solo"; }));
        QCOMPARE(InstanceManagementPage::defaultMinecraftDirectory().absolutePath(), QDir(QCoreApplication::applicationDirPath()).filePath(".minecraft"));
        QVERIFY(page.addMinecraftDirectory(QDir(root->filePath("second-root"))));
        QCOMPARE(page.findChild<QComboBox *>("managementMinecraftDirectory")->count(), 2);
        QVERIFY(QFileInfo::exists(root->filePath("second-root/instances")));
        if (const auto screenshot = qEnvironmentVariable("ZML_MANAGEMENT_SCREENSHOT"); !screenshot.isEmpty()) {
            auto *directories = page.findChild<QComboBox *>("managementMinecraftDirectory");
            directories->setCurrentIndex(0);
            QCoreApplication::processEvents();
            QVERIFY(page.grab().save(screenshot));
        }
    }

    void managementInstallation() {
        auto json = metadata;
        auto client = descriptor(read(clientPath())); client.insert("url", "https://fixture.test/client");
        json.insert("downloads", QJsonObject{{"client", client}});
        const auto bytes = QJsonDocument(json).toJson();
        const auto digest = [](const QByteArray &data) { return QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha1).toHex()); };
        pageDownloads.responses.insert("https://fixture.test/base.json", bytes);
        pageDownloads.responses.insert("https://fixture.test/client", read(clientPath()));
        const QJsonObject installProfile{{"spec", 1}, {"minecraft", "base"}, {"json", "/version.json"},
            {"libraries", QJsonArray{}}, {"processors", QJsonArray{}}, {"data", QJsonObject{}}};
        const QJsonObject loaderJson{{"id", "neo-base"}, {"mainClass", "OfflineFixture"}, {"arguments", QJsonObject{{"game", QJsonArray{}}}}};
        const auto archive = archiveFiles({{"install_profile.json", QJsonDocument(installProfile).toJson()}, {"version.json", QJsonDocument(loaderJson).toJson()}});
        QVERIFY(!archive.isEmpty());
        const QString url = "https://maven.neoforged.net/releases/net/neoforged/neoforge/neo-1/neoforge-neo-1-installer.jar";
        pageDownloads.responses.insert(url, archive);
        pageDownloads.responses.insert(url + ".sha1", digest(archive).toLatin1());
        GameInstaller service(pageDownloads, nullptr, false);
        service.completedManifests.set();
        service.release = {{"base", "release", QUrl("https://fixture.test/base.json"), digest(bytes), {}}};
        service.neoforge = {{"base", {"neo-1"}}};
        InstanceManagementPage page(*context, service);
        page.resize(1100, 700); page.show();
        QSignalSpy changed(&page, &InstanceManagementPage::instancesChanged);
        QSignalSpy tasks(&page, &InstanceManagementPage::taskAdded);
        page.findChild<QLineEdit *>("managementInstanceName")->setText("NeoSolo");
        page.findChild<QComboBox *>("managementNeoForge")->setCurrentIndex(1);
        auto *apply = page.findChild<QPushButton *>("applyInstanceManagement");
        QTest::mouseClick(apply, Qt::LeftButton);
        QVERIFY(!apply->isEnabled());
        QTRY_VERIFY_WITH_TIMEOUT(changed.count() == 1 || apply->isEnabled(), 15000);
        QVERIFY2(changed.count() == 1, qPrintable(page.findChild<QLabel *>("instanceManagementStatus")->text()));
        QVERIFY(tasks.count() >= 4);
        const auto configPath = minecraft->dotMinecraftDirectory.filePath("instances/NeoSolo/zml/config.json");
        QCOMPARE(QJsonDocument::fromJson(read(configPath)).object()["neoforgeVersion"].toString(), "neo-1");
        HomePage home(*context, pageDownloads);
        home.resize(1100, 700); home.show();
        auto *versions = home.findChild<QComboBox *>("versionSelector");
        QVERIFY(versions->findData("NeoSolo") >= 0);
        versions->setCurrentIndex(versions->findData("NeoSolo"));
        home.findChild<QComboBox *>("javaSelector")->setEditText(javaHome());
        auto *controller = home.findChild<OfflineLaunchController *>();
        QSignalSpy done(controller, &OfflineLaunchController::finished);
        QTest::mouseClick(home.findChild<QPushButton *>("launchGame"), Qt::LeftButton);
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 10000);
        QCOMPARE(done.first().first().toInt(), 0);
        QVERIFY(home.findChild<QPlainTextEdit *>("gameLog")->toPlainText().contains("AUTH_OK Notch"));
    }

    void managedVersions() {
        const auto jar = read(clientPath());
        const auto addVersion = [&](const QString &name, bool managed) {
            const QDir path(minecraft->dotMinecraftDirectory.filePath("versions/" + name));
            return write(path.filePath(name + ".json"), QJsonDocument(metadata).toJson()) &&
                write(path.filePath(name + ".jar"), jar) &&
                write(path.filePath("zml/version.json"), QJsonDocument(QJsonObject{{"managed", managed}}).toJson());
        };
        QVERIFY(addVersion("[Managed]fake", false));
        QVERIFY(addVersion("legacy-managed", true));
        Instance instance(*context);
        instance.minecraftDirectory = minecraft->dotMinecraftDirectory;
        instance.directory = QDir(minecraft->dotMinecraftDirectory.filePath("instance/standalone"));
        QVERIFY(instance.directory.mkpath("."));
        instance.selectedJvm = javaHome();
        instance.requiredVersion.minecraftVersion = "base";
        const auto ordinary = instance.associateVersion(QDir(minecraft->dotMinecraftDirectory.filePath("versions/base")));
        QVERIFY(!ordinary);
        QCOMPARE(ordinary.error().code, VersionErrorCode::UnmanagedVersion);
        QVERIFY(!instance.associateVersion(QDir(minecraft->dotMinecraftDirectory.filePath("versions/[Managed]fake"))));
        QVERIFY(instance.associateVersion(QDir(minecraft->dotMinecraftDirectory.filePath("versions/legacy-managed"))));
        QVERIFY(instance.generateBootArg(profile));
        // 手动塞入普通版本快照也不能绕过启动准备检查。
        instance.versionError.reset();
        instance.usingVersion = chosen().usingVersion;
        const auto bypass = instance.generateBootArg(profile);
        QVERIFY(!bypass);
        QCOMPARE(bypass.error().code, VersionErrorCode::UnmanagedVersion);
        // 自动查找只能命中没有前缀的托管版本。
        instance.versionDirectory = QDir(minecraft->dotMinecraftDirectory.filePath("versions/base"));
        LaunchDownloads downloads;
        GameInstaller installer(downloads, nullptr, false);
        OfflineLaunchController controller(*context);
        QSignalSpy done(&controller, &OfflineLaunchController::finished);
        QSignalSpy errors(&controller, &OfflineLaunchController::failed);
        minecraft->launchInstance(instance, profile, controller, installer);
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 10000);
        QCOMPARE(done.first().first().toInt(), 0);
        QVERIFY(errors.isEmpty());
        QVERIFY(downloads.requests.isEmpty());
        QVERIFY(addVersion("[Managed]base", true));
        QVERIFY(instance.associateVersion(QDir(minecraft->dotMinecraftDirectory.filePath("versions/[Managed]base"))));
        QVERIFY(instance.usingVersion->canUseForIndependentInstance());
        QVERIFY(instance.generateBootArg(profile));
        context->initializeInstances(*minecraft);
        QCOMPARE(minecraft->versions.size(), 5);
        QCOMPARE(minecraft->instances.size(), 3); // base、child 和只有前缀的普通版本。
        for (const auto &entry : minecraft->instances) {
            QVERIFY(entry.versionAsInstance);
            QVERIFY(!entry.usingVersion->IsManaged);
        }
    }

    void controllerLifecycle() {
        OfflineLaunchController controller(*context);
        QSignalSpy done(&controller, &OfflineLaunchController::finished);
        QSignalSpy errors(&controller, &OfflineLaunchController::failed);
        QByteArray output;
        connect(&controller, &OfflineLaunchController::sendLog, this, [&](const QByteArray &bytes) { output += bytes; });
        auto instance = chosen();
        controller.start(*minecraft, instance, profile);
        QCOMPARE(controller.phase(), OfflineLaunchController::Phase::Preparing);
        QVERIFY(!InstanceModLock::acquire(instance.directory));
        controller.start(*minecraft, instance, profile); // 重复启动不能创建第二个任务。
        instance.selectedJvm = "/missing";
        minecraft->instances.clear(); // 活动任务持有自己的实例和版本快照。
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 10000);
        QCOMPARE(done.first().first().toInt(), 0);
        QVERIFY(errors.isEmpty());
        QVERIFY(output.contains("AUTH_OK Notch"));
        QVERIFY(output.contains("version=child"));
        QVERIFY(output.contains("stderr-marker"));
        QVERIFY(!controller.isBusy());
        QVERIFY(InstanceModLock::acquire(instance.directory));
        auto arguments = metadata["arguments"].toObject();
        auto game = arguments["game"].toArray();
        game.replace(game.size() - 1, "wait");
        arguments.insert("game", game);
        metadata.insert("arguments", arguments);
        QVERIFY(saveMetadata());
        context->initializeInstances(*minecraft);
        instance = chosen();
        instance.selectedJvm = javaHome();
        output.clear();
        controller.start(*minecraft, instance, profile);
        QTRY_VERIFY_WITH_TIMEOUT(output.contains("READY"), 10000);
        QVERIFY(!InstanceModLock::acquire(instance.directory));
        controller.stop();
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 2, 10000);
        QVERIFY(done.last().first().toInt() != 0);
        QVERIFY(!controller.isBusy());

        QSignalSpy samples(&controller, &OfflineLaunchController::metricsUpdated);
        QSignalSpy snapshots(&controller, &OfflineLaunchController::threadSnapshotReady);
        QVERIFY(!controller.requestThreadSnapshot());
        output.clear();
        controller.start(*minecraft, instance, profile, OfflineLaunchController::Backend::Jni);
        QTRY_VERIFY_WITH_TIMEOUT(output.contains("READY") && !samples.isEmpty(), 10000);
        QVERIFY(controller.requestThreadSnapshot());
        QTRY_COMPARE_WITH_TIMEOUT(snapshots.size(), 1, 5000);
        QVERIFY(!snapshots.first().first().toJsonObject()["threads"].toArray().isEmpty());
        controller.stop();
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 3, 5000);
        QVERIFY(output.contains("INTERRUPTED"));
        QVERIFY(!controller.requestThreadSnapshot());
    }

    void refreshDuringPreparation() {
        const auto original = verified;
        authenticateFixture(true, {}, 62);
        const auto expiring = std::exchange(verified, original);
        QVERIFY(expiring.launchAccount());
        OfflineLaunchController retry(*context), cancel(*context), fail(*context), invalid(*context);
        QSignalSpy done(&retry, &OfflineLaunchController::finished);
        QSignalSpy stopped(&cancel, &OfflineLaunchController::finished);
        QSignalSpy failed(&fail, &OfflineLaunchController::failed);
        QSignalSpy rejected(&invalid, &OfflineLaunchController::failed);
        QSignalSpy refresh(&retry, &OfflineLaunchController::refreshRequired);
        QByteArray output;
        connect(&retry, &OfflineLaunchController::sendLog, this, [&](const QByteArray &bytes) { output += bytes; });
        connect(&cancel, &OfflineLaunchController::refreshRequired, &cancel, &OfflineLaunchController::stop);
        connect(&fail, &OfflineLaunchController::refreshRequired, &fail, [&] { fail.failRefresh("fixture denied"); });
        connect(&invalid, &OfflineLaunchController::refreshRequired, &invalid, [&] {
            MicrosoftOnlineProfile unavailable;
            invalid.resumeAfterRefresh(unavailable);
        });
        // 四条刷新路径同时准备，各用一个运行目录，避免先触发实例互斥锁。
        int index = 0;
        for (auto *controller : {&retry, &cancel, &fail, &invalid}) {
            auto instance = chosen();
            instance.directory = QDir(root->filePath(QStringLiteral("refresh-%1").arg(++index)));
            QVERIFY(instance.directory.mkpath("."));
            controller->start(*minecraft, instance, expiring);
            QCOMPARE(controller->phase(), OfflineLaunchController::Phase::Preparing);
        }
        // 模拟 GUI 忙于处理其它事件，直到令牌进入启动前 60 秒的刷新窗口。
        QTest::qSleep(2100);
        QTRY_COMPARE(refresh.count(), 1);
        QCOMPARE(refresh.first().first().toUuid(), original.uuid);
        QCOMPARE(retry.phase(), OfflineLaunchController::Phase::Refreshing);
        QVERIFY(done.isEmpty());
        QVERIFY(output.isEmpty());
        QTRY_COMPARE(stopped.count(), 1);
        QCOMPARE(stopped.first().first().toInt(), -1);
        QTRY_COMPARE(failed.count(), 1);
        QCOMPARE(failed.first().first().toString(), "fixture denied");
        QTRY_COMPARE(rejected.count(), 1);
        for (auto *controller : {&cancel, &fail, &invalid}) {
            controller->resumeAfterRefresh(original);
            QVERIFY(!controller->isBusy());
        }
        retry.resumeAfterRefresh(original);
        retry.resumeAfterRefresh(original);
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 10000);
        QCOMPARE(done.first().first().toInt(), 0);
        QCOMPARE(output.count("AUTH_OK"), 1);
        QCOMPARE(refresh.count(), 1);
    }

    void cancelOnlineLaunch() {
        QTcpServer waiting;
        QVERIFY(waiting.listen(QHostAddress::LocalHost, 0));
        context->OnlineProfiles.first().invalidateSession();
        HomePage page(*context, pageDownloads);
        configurePage(page);
        QPointer<MinecraftAuthSession> previous = page.findChild<MinecraftAuthSession *>();
        MinecraftAuthEndpoints endpoints;
        endpoints.msTokenUrl = QUrl(QString("http://127.0.0.1:%1/token").arg(waiting.serverPort()));
        previous->setEndpoints(endpoints);
        auto *launch = page.findChild<QPushButton *>("launchGame");
        auto *controller = page.findChild<OfflineLaunchController *>();
        QSignalSpy done(controller, &OfflineLaunchController::finished);
        launch->click();
        QTRY_VERIFY(waiting.hasPendingConnections());
        QVERIFY(previous->isBusy());
        QVERIFY(launch->isEnabled());
        launch->click();
        QTRY_VERIFY(previous.isNull());
        QVERIFY(launch->isEnabled());
        QVERIFY(!context->OnlineProfiles.first().launchAccount());
        QVERIFY(!QFile::exists(context->launcherProfileDir.filePath("onlineProfiles.json")));
        context->OnlineProfiles.first().refreshToken.clear();
        launch->click();
        QVERIFY(page.findChild<QLabel *>("launchError")->text().contains("重新登录"));
        QVERIFY(done.isEmpty());
        QVERIFY(pageDownloads.requests.isEmpty());
    }

    // keychain.py 只在临时 HOME 和独立 D-Bus 中使用模拟账号。
    void accountKeychain() {
        const auto mode = qEnvironmentVariable("ZML_ACCOUNT_KEYCHAIN");
        if (mode != "isolated" && mode != "unavailable") QSKIP("Use the isolated keychain test harness");
        QVERIFY(QFileInfo::exists(QDir::home().filePath("zml-test-home")));
        const auto file = context->launcherProfileDir.filePath("onlineProfiles.json");
        const auto id = profile.uuid.toString(QUuid::Id128);
        auto defaults = context->settings;
        defaults.defaultAccount = id;
        QVERIFY(context->saveLauncherSettings(defaults));
        QVERIFY(context->saveGameDirectories());
        context->OnlineProfiles.first().invalidateSession();
        context->OnlineProfiles.first().refreshToken = "test-refresh-before-restart";
        if (mode == "unavailable") {
            HomePage page(*context, pageDownloads);
            configurePage(page);
            QTcpServer server;
            mockAuthentication(server, *page.findChild<MinecraftAuthSession *>(), true);
            QSignalSpy done(page.findChild<OfflineLaunchController *>(), &OfflineLaunchController::finished);
            page.findChild<QPushButton *>("launchGame")->click();
            QTRY_VERIFY(page.findChild<QLabel *>("launchError")->text().contains("钥匙串"));
            QVERIFY(!QFileInfo::exists(file));
            QVERIFY(!context->OnlineProfiles.first().launchAccount());
            QCOMPARE(context->OnlineProfiles.first().refreshToken, "test-refresh-before-restart");
            QVERIFY(done.isEmpty());
            return;
        }
        int saves = 0;
        context->saveOnlineProfiles([&](bool ok, const QString &error) {
            ++saves;
            QVERIFY2(ok, qPrintable(error));
        });
        QTRY_COMPARE(saves, 1);
        const auto bytes = read(file);
        QVERIFY(bytes.contains("Notch"));
        QVERIFY(!bytes.contains("refreshToken") && !bytes.contains("test-refresh-before-restart"));

        AppContext restored(context->launcherProfileDir);
        GameInstaller installer(pageDownloads, nullptr, false);
        installer.completedManifests.set();
        TabManager tabs;
        auto &page = *registerLauncherPages(tabs, restored, pageDownloads, installer);
        MainWindow window(tabs);
        window.show();
        auto *settings = window.findChild<SettingsPage *>("settingsPage");
        QVERIFY(settings);
        configurePage(page);
        QTcpServer server;
        mockAuthentication(server, *page.findChild<MinecraftAuthSession *>(), true);
        auto *launch = page.findChild<QPushButton *>("launchGame");
        QTRY_VERIFY(launch->isEnabled());
        QCOMPARE(restored.OnlineProfiles.size(), 1);
        QCOMPARE(restored.OnlineProfiles.first().refreshToken, "test-refresh-before-restart");
        QVERIFY(!restored.OnlineProfiles.first().launchAccount());
        QCOMPARE(window.findChild<QComboBox *>("onlineAccountSelector")->currentData().toString(), id);
        QSignalSpy done(page.findChild<OfflineLaunchController *>(), &OfflineLaunchController::finished);
        launch->click();
        QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 10000);
        QCOMPARE(done.first().first().toInt(), 0);
        QVERIFY(restored.OnlineProfiles.first().launchAccount());
        QVERIFY(!read(file).contains("ms-refresh-rotated") && !read(file).contains("mc-jwt-token"));
        AppContext refreshed(context->launcherProfileDir);
        QTRY_COMPARE(refreshed.OnlineProfiles.size(), 1);
        QCOMPARE(refreshed.OnlineProfiles.first().refreshToken, "ms-refresh-rotated");
        QVERIFY(!refreshed.OnlineProfiles.first().launchAccount());

        tabs.selectTab(settings);
        window.findChild<QToolButton *>("accountButton")->click();
        auto *remove = window.findChild<QPushButton *>("removeMicrosoft");
        QVERIFY(remove && remove->isEnabled());
        QTimer::singleShot(0, settings, [] {
            auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            QVERIFY(box);
            box->button(QMessageBox::Yes)->click();
        });
        remove->click();
        QTRY_VERIFY(restored.OnlineProfiles.isEmpty());
        QTRY_VERIFY(restored.settings.defaultAccount.isEmpty());
        QTRY_VERIFY(!launch->isEnabled());
        QCOMPARE(QJsonDocument::fromJson(read(file)).array().size(), 0);
        // 保留测试元数据验证已清理测试钥匙串中的对应字段。
        QVERIFY(write(file, bytes));
        AppContext removed(context->launcherProfileDir);
        QTRY_COMPARE(removed.OnlineProfiles.size(), 1);
        QVERIFY(removed.OnlineProfiles.first().refreshToken.isEmpty());
        QVERIFY(removed.settings.defaultAccount.isEmpty());
    }

    void cancelPreparation() {
        OfflineLaunchController controller(*context);
        QSignalSpy done(&controller, &OfflineLaunchController::finished);
        QByteArray output;
        connect(&controller, &OfflineLaunchController::sendLog, this, [&](const QByteArray &bytes) { output += bytes; });
        controller.start(*minecraft, chosen(), profile);
        controller.stop();
        QCOMPARE(controller.phase(), OfflineLaunchController::Phase::Stopping);
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 10000);
        QCOMPARE(done.first().first().toInt(), -1);
        QVERIFY(!output.contains("AUTH_OK"));
        QVERIFY(!controller.isBusy());
        controller.start(*minecraft, chosen(), profile);
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 2, 10000);
        QCOMPARE(done.last().first().toInt(), 0);
    }

    void preparationErrors() {
        OfflineLaunchController controller(*context);
        QSignalSpy done(&controller, &OfflineLaunchController::finished);
        QSignalSpy errors(&controller, &OfflineLaunchController::failed);
        QVERIFY(QFile::remove(clientPath()));
        controller.start(*minecraft, chosen(), profile);
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 10000);
        QCOMPARE(done.first().first().toInt(), -1);
        QCOMPARE(errors.count(), 1);
        QCOMPARE(errors.first().at(1).toString(), QFileInfo(clientPath()).absoluteFilePath());
        profile.username = "bad name";
        controller.start(*minecraft, chosen(), profile);
        QCOMPARE(done.count(), 2);
        QCOMPARE(errors.count(), 2);
        profile = verified;
        auto instance = chosen();
        instance.jvmArguments = {JvmArgConfig{{"-cp"}}};
        controller.start(*minecraft, instance, profile);
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 3, 10000);
        QCOMPARE(errors.count(), 3);
        QVERIFY(!controller.isBusy());
    }

    void nestedTabs() {
        QWidget host;
        QTabBar bar(&host);
        QStackedWidget stack(&host);
        TabManager manager;
        auto *first = new QLabel("one");
        auto *second = new QLabel("two");
        manager.createTab("one", first);
        manager.createTab("two", second);
        manager.setupTabView(&bar, &stack);
        QCOMPARE(stack.currentWidget(), first);
        bar.setCurrentIndex(1);
        QCOMPARE(stack.currentWidget(), second);
        stack.setCurrentIndex(0);
        QCOMPARE(bar.currentIndex(), 0);
    }

    void runtimeMonitor() {
        auto arguments = metadata["arguments"].toObject();
        auto game = arguments["game"].toArray();
        game.replace(game.size() - 1, "wait");
        arguments.insert("game", game);
        metadata.insert("arguments", arguments);
        QVERIFY(saveMetadata());
        context->initializeInstances(*minecraft);
        auto instance = chosen();
        instance.selectedJvm = javaHome();
        HomePage page(*context, pageDownloads);
        configurePage(page);
        page.resize(1100, 700);
        page.show();
        auto *tabs = page.findChild<QTabBar *>("homeTabs");
        auto *controller = page.findChild<OfflineLaunchController *>();
        auto *capture = page.findChild<QPushButton *>("runtimeCapture");
        auto *threads = page.findChild<QTreeWidget *>("runtimeThreads");
        auto *frames = page.findChild<QPlainTextEdit *>("runtimeFrames");
        auto *heap = page.findChild<QLabel *>("runtimeHeapUsed");
        auto *search = page.findChild<QLineEdit *>("runtimeThreadSearch");
        auto *status = page.findChild<QLabel *>("runtimeStatus");
        QVERIFY(tabs && controller && capture && threads && frames && heap && search && status);
        QCOMPARE(tabs->tabText(1), QStringLiteral("运行监控"));
        QTest::mouseClick(tabs, Qt::LeftButton, Qt::NoModifier, tabs->tabRect(1).center());
        QVERIFY(capture->isVisible() && !capture->isEnabled());
        QSignalSpy samples(controller, &OfflineLaunchController::metricsUpdated);
        controller->start(*minecraft, instance, profile, OfflineLaunchController::Backend::Jni);
        QTRY_VERIFY_WITH_TIMEOUT(samples.size() >= 2 && capture->isEnabled(), 10000);
        QVERIFY(heap->text() != "—");
        QTest::mouseClick(capture, Qt::LeftButton);
        QVERIFY(!capture->isEnabled());
        QTRY_VERIFY_WITH_TIMEOUT(threads->topLevelItemCount() > 0 && capture->isEnabled(), 5000);
        search->setText("ZML game main");
        QVERIFY(frames->toPlainText().contains("OfflineFixture.main"));
        search->clear();
        tabs->setCurrentIndex(1);
        tabs->setCurrentIndex(2);
        QVERIFY(frames->toPlainText().contains("OfflineFixture.main"));
        const auto screenshot = qEnvironmentVariable("ZML_MONITOR_SCREENSHOT");
        if (!screenshot.isEmpty()) QVERIFY(page.grab().save(screenshot));
        search->setText("no_matching_thread_name");
        QVERIFY(frames->toPlainText().isEmpty());
        search->clear();
        controller->stop();
        QTRY_VERIFY_WITH_TIMEOUT(!controller->isBusy(), 5000);
        QVERIFY(!capture->isEnabled() && threads->topLevelItemCount() > 0);
        controller->start(*minecraft, instance, profile);
        QTRY_COMPARE_WITH_TIMEOUT(controller->phase(), OfflineLaunchController::Phase::Running, 5000);
        QVERIFY(!capture->isEnabled() && threads->topLevelItemCount() == 0);
        QVERIFY(status->text().contains("ZML Host"));
        QCOMPARE(heap->text(), QStringLiteral("—"));
        controller->stop();
        QTRY_VERIFY_WITH_TIMEOUT(!controller->isBusy(), 5000);
    }

    void homeLayout() {
        QVERIFY(minecraft->createInstanceFolder("收藏"));
        QVERIFY(minecraft->moveInstanceNode("child", "收藏"));
        QVERIFY(minecraft->writeInstanceNodes());
        GameInstaller installer(pageDownloads, nullptr, false);
        installer.completedManifests.set();
        context->settings.checkLauncherUpdates = false;
        TabManager navigation;
        auto &page = *registerLauncherPages(navigation, *context, pageDownloads, installer);
        MainWindow window(navigation);
        window.resize(1200, 800);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto *top = window.findChild<QTabBar *>("launcherTabs");
        auto *sections = window.findChild<QTabWidget *>("managementTabs");
        auto *sidebar = window.findChild<QScrollArea *>("instanceSidebar");
        auto *content = window.findChild<QWidget *>("homeContent");
        auto *tabs = window.findChild<QTabBar *>("homeTabs");
        auto *stack = window.findChild<QStackedWidget *>("homeStack");
        auto *panel = window.findChild<QWidget *>("homeInstancePanel");
        auto *button = window.findChild<QPushButton *>("launchGame");
        QVERIFY(top && sections && sidebar && content && tabs && stack && panel && button);
        auto *loadDirectory = sidebar->findChild<QPushButton *>("loadGameDirectory");
        QVERIFY(loadDirectory);
        const int originalMinimum = loadDirectory->minimumWidth();
        loadDirectory->setMinimumWidth(180);
        QTRY_VERIFY(sidebar->viewport()->width() >= sidebar->widget()->minimumSizeHint().width());
        QTRY_COMPARE(sidebar->horizontalScrollBar()->maximum(), 0);
        loadDirectory->setMinimumWidth(originalMinimum);
        QCOMPARE(window.findChildren<InstanceTreeWidget *>().size(), 1);
        QVERIFY(!window.findChild<QComboBox *>("instanceResourceKind"));
        const QStringList titles{"首页", "实例管理", "运行管理", "资源管理", "下载中心", "资源下载", "助手", "设置", "账户中心"};
        QCOMPARE(top->count(), titles.size());
        for (int i = 0; i < top->count(); ++i) QCOMPARE(top->tabText(i), titles[i]);
        const QStringList names{"基本设置", "启动设置", "JVM 参数", "复制、备份与存档", "跨版本迁移"};
        auto *resources = window.findChild<QTabWidget *>("resourceManagementTabs");
        QVERIFY(resources && !resources->isEnabled());
        navigation.selectTab(resources);
        auto *emptyMods = resources->findChild<QLabel *>("installedModsEmpty");
        QVERIFY(emptyMods && emptyMods->isVisible() && emptyMods->text().contains("实例库"));
        const QStringList kinds{"模组管理", "资源包", "光影包", "数据包", "地图"};
        QCOMPARE(resources->count(), kinds.size());
        for (int i = 0; i < kinds.size(); ++i) QCOMPARE(resources->tabText(i), kinds[i]);
        auto *lifecycle = content->findChild<QScrollArea *>("manageInstanceLifecycle");
        auto *migration = content->findChild<QScrollArea *>("packMigration");
        QVERIFY(lifecycle && migration);
        QVERIFY(!sidebar->findChild<QPushButton *>("manageInstanceLifecycle"));
        QVERIFY(!sidebar->findChild<QPushButton *>("packMigration"));
        QCOMPARE(sections->count(), names.size());
        QCOMPARE(sections->currentIndex(), 0);
        for (int i = 0; i < sections->count(); ++i) {
            QCOMPARE(sections->tabText(i), names[i]);
            QCOMPARE(sections->isTabEnabled(i), i <= 2 || sections->widget(i) == lifecycle);
        }
        navigation.selectTab(page.instancePanel());
        sections->setCurrentWidget(lifecycle);
        QVERIFY(!lifecycle->findChild<QPushButton *>("lifecycleImport"));
        auto *imports = window.findChild<QPushButton *>("importModpack");
        QVERIFY(imports && imports->isVisible() && imports->isEnabled());
        QVERIFY(!lifecycle->findChild<QPushButton *>("lifecycleCopy")->isEnabled());
        sections->setCurrentIndex(0);
        QVERIFY(sidebar->mapTo(&window, QPoint()).x() > content->mapTo(&window, QPoint()).x());
        navigation.selectTab(navigation.tabContents.at(2));
        QVERIFY(sidebar->isVisible() && tabs->isVisible());
        QVERIFY(tabs->geometry().bottom() < stack->geometry().top());
        navigation.selectTab(&page);
        QVERIFY(button->isVisible() && sidebar->isVisible());
        auto *toggle = window.findChild<QToolButton *>("sidebarToggle");
        QVERIFY(toggle && toggle->isVisible());
        toggle->click();
        QVERIFY(!sidebar->isVisible());
        toggle->click();
        QVERIFY(sidebar->isVisible());
        QCOMPARE(tabs->shape(), QTabBar::RoundedNorth);
        QCOMPARE(tabs->count(), 4);
        QCOMPARE(stack->count(), tabs->count());
        QVERIFY(!button->isEnabled());
        auto *instancePath = window.findChild<QLabel *>("gameWorkingDirectory");
        QVERIFY(instancePath && instancePath->isHidden());
        auto *tree = window.findChild<QTreeWidget *>("instanceTree");
        QVERIFY(tree);
        auto *search = sidebar->findChild<QLineEdit *>("instanceSearch");
        QVERIFY(search);
        search->setText("CHILD");
        auto *folder = tree->findItems("收藏", Qt::MatchRecursive).value(0);
        auto *base = tree->findItems("base", Qt::MatchRecursive).value(0);
        QVERIFY(folder && base && !folder->isHidden() && folder->isExpanded() && base->isHidden());
        search->clear();
        QVERIFY(!base->isHidden());
        tree->expandAll();
        {
            QTreeWidgetItemIterator it(tree);
            while (*it && (*it)->data(0, Qt::UserRole).toString() != "child") ++it;
            QVERIFY(*it);
            tree->scrollToItem(*it);
            QTest::qWait(10);
            const auto position = tree->visualItemRect(*it).center();
            QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier, position);
            QTest::mouseDClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier, position);
        }
        QCOMPARE(window.findChild<QComboBox *>("versionSelector")->currentData().toString(), "child");
        window.findChild<QComboBox *>("javaSelector")->setEditText(javaHome());
        QVERIFY(button->isEnabled());
        auto *mode = window.findChild<QComboBox *>("backendSelector");
        auto *note = window.findChild<QLabel *>("backendNote");
        auto *graal = window.findChild<QCheckBox *>("useGraalVM");
        auto *javaHint = window.findChild<QLabel *>("javaAutoHint");
        QVERIFY(mode && note && graal && javaHint);
        graal->setChecked(false);
        QVERIFY(javaHint->isHidden());
        mode->setCurrentIndex(mode->findData("process"));
        QVERIFY(note->text().contains("CPU"));
        mode->setCurrentIndex(mode->findData("jni"));
        QCOMPARE(mode->currentText(), QStringLiteral("ZML Host"));
        QVERIFY(note->text().contains("垃圾回收"));
        graal->setChecked(true);
        QVERIFY(!javaHint->isHidden() && javaHint->text().contains("GraalVM"));
        QVERIFY(note->text().contains("GraalVM") && !note->text().contains("垃圾回收"));
        mode->setCurrentIndex(mode->findData("process"));
        QVERIFY(note->text().contains("GraalVM"));
        graal->setChecked(false);
        QVERIFY(!note->text().contains("GraalVM"));
        QVERIFY(javaHint->isHidden());
        // 版本绑定实例允许复制和备份，不能直接跨版本迁移。
        QVERIFY(!sections->isTabEnabled(sections->indexOf(migration)));
        navigation.selectTab(page.instancePanel());
        sections->setCurrentWidget(lifecycle);
        auto *copy = lifecycle->findChild<QPushButton *>("lifecycleCopy");
        QVERIFY(copy && copy->isVisible() && copy->isEnabled());
        QVERIFY(lifecycle->findChild<QPushButton *>("lifecycleClose")->isHidden());
        navigation.selectTab(resources);
        QVERIFY(resources->isVisible() && resources->isEnabled() && sidebar->isVisible());
        for (int i = 0; i < resources->count(); ++i) {
            QTest::mouseClick(resources->tabBar(), Qt::LeftButton, {}, resources->tabBar()->tabRect(i).center());
            QCOMPARE(resources->currentIndex(), i);
        }
        auto *world = ResourceScenarios::resourceTab(resources, ResourceKind::World);
        QVERIFY(world && world->isVisible());
        auto *download = world->findChild<QPushButton *>("instanceResourceDownload");
        QVERIFY(download);
        QTRY_VERIFY(download->isEnabled());
        download->click();
        auto *store = window.findChild<ResourceDownloadPage *>();
        QVERIFY(store && store->isVisible());
        QCOMPARE(store->findChild<QComboBox *>("resourceKindPicker")->currentData().toInt(), int(ResourceKind::World));
        QVERIFY(store->findChild<QComboBox *>("resourceInstancePicker")->currentText().startsWith("child"));
        navigation.selectTab(&page);
        QCOMPARE(resources->currentWidget(), world);
        auto *versions = window.findChild<QComboBox *>("versionSelector");
        auto *name = window.findChild<QLineEdit *>("managementInstanceName");
        QVERIFY(name && versions);
        QCOMPARE(name->text(), "child");
        auto *options = window.findChild<QToolButton *>("openLaunchSettings");
        QVERIFY(options && options->isVisible());
        options->click();
        QVERIFY(sections->isVisible());
        QCOMPARE(sections->currentIndex(), 1);
        QVERIFY(window.findChild<QWidget *>("launchSettingsPage")->isVisible());
        QVERIFY(instancePath->isVisible() && !instancePath->text().isEmpty());
        tree = sidebar->findChild<QTreeWidget *>("instanceTree");
        QVERIFY(tree && tree->isVisible());
        base = tree->findItems("base", Qt::MatchRecursive).value(0);
        QVERIFY(base);
        tree->setCurrentItem(base);
        QTest::keyClick(tree, Qt::Key_Return);
        QCOMPARE(versions->currentData().toString(), "base");
        QCOMPARE(name->text(), "base");
        versions->setCurrentIndex(versions->findData("child"));
        QCOMPARE(name->text(), "child");
        window.findChild<QComboBox *>("javaSelector")->setEditText(javaHome());
        navigation.selectTab(navigation.tabContents.at(2));
        QTest::mouseClick(tabs, Qt::LeftButton, Qt::NoModifier, tabs->tabRect(0).center());
        QCOMPARE(stack->currentIndex(), 0);
        auto *logs = window.findChild<QPlainTextEdit *>("gameLog");
        QVERIFY(logs && logs->isVisible());
        QVERIFY(sidebar->isVisible() && sidebar->findChild<QTreeWidget *>("instanceTree")->isVisible());
        navigation.selectTab(&page);
        page.showGettingStarted();
        auto *progress = window.findChild<QLabel *>("guideProgress");
        QVERIFY(progress && progress->isVisible());
        QCOMPARE(progress->text(), "4 / 4");
        QSignalSpy done(&page.runSessions(), &RunSessionManager::sessionFinished);
        QTest::mouseClick(button, Qt::LeftButton);
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 10000);
        QVERIFY(!progress->isVisible());
        QCOMPARE(done.first().at(1).toInt(), 0);
        QVERIFY(logs->toPlainText().contains("AUTH_OK Notch"));
        navigation.selectTab(navigation.tabContents.at(2));
        QTest::mouseClick(window.findChild<QPushButton *>("clearGameLog"), Qt::LeftButton);
        QVERIFY(logs->toPlainText().isEmpty());
        navigation.selectTab(&page);
        QPointer<InstanceTreeWidget> oldTree = window.findChild<InstanceTreeWidget *>();
        QTest::mouseClick(window.findChild<QPushButton *>("loadGameDirectory"), Qt::LeftButton);
        QVERIFY(!oldTree);
        QVERIFY(window.findChild<InstanceTreeWidget *>());
        QTRY_VERIFY(window.findChild<InstanceTreeWidget *>()->isVisible());
        QCOMPARE(window.findChild<QComboBox *>("versionSelector")->currentData().toString(), "child");
        if (const auto screenshot = qEnvironmentVariable("ZML_HOME_SCREENSHOT"); !screenshot.isEmpty()) {
            QCoreApplication::processEvents();
            QVERIFY(window.grab().save(screenshot));
        }
        window.findChild<QPushButton *>("newManagedInstance")->click();
        QCOMPARE(sections->currentIndex(), 0);
        for (int i = 1; i < sections->count(); ++i)
            QCOMPARE(sections->isTabEnabled(i), i <= 2 || sections->widget(i) == lifecycle);
        QVERIFY(!resources->isEnabled());
        navigation.selectTab(resources);
        auto *emptyWorlds = world->findChild<QLabel *>("instanceResourceEmpty");
        QVERIFY(emptyWorlds && emptyWorlds->isVisible() && emptyWorlds->text().contains("实例库"));
        navigation.selectTab(page.instancePanel());
        QVERIFY(page.instancePanel()->addMinecraftDirectory(QDir(root->filePath("empty-minecraft"))));
        QVERIFY(page.selectedInstanceDirectory().isEmpty());
        QVERIFY(instancePath->isHidden());
        QVERIFY(!button->isEnabled());
        auto *directories = window.findChild<QComboBox *>("managementMinecraftDirectory");
        const int original = directories->findData(minecraft->dotMinecraftDirectory.absolutePath());
        QVERIFY(original >= 0);
        directories->setCurrentIndex(original);
        QCOMPARE(versions->currentData().toString(), "child");
        QCOMPARE(name->text(), "child");
        for (int i = 1; i < sections->count(); ++i)
            QCOMPARE(sections->isTabEnabled(i), sections->widget(i) != migration);
    }

    void serverBookmarks() {
        for (const QString &bad : {"", "http://example.com", "user@example.net", "a/b", "a..b", ".",
                                  "a:0", "a:", "a:65536", "a:abc", "-host", "999.1.1.1", "a --flag",
                                  "a\nx", "[::1]:70000", "[::1]bad", "[::1", "[]", "[127.0.0.1]", "[ ::1 ]"})
            QVERIFY2(!ServerBookmark::normalizeAddress(bad), qPrintable(bad));
        QCOMPARE(*ServerBookmark::normalizeAddress(" LocalHost "), "localhost");
        QCOMPARE(*ServerBookmark::normalizeAddress("127.0.0.1:25565"), "127.0.0.1:25565");
        QCOMPARE(*ServerBookmark::normalizeAddress("::1"), "[::1]");
        QCOMPARE(*ServerBookmark::normalizeAddress("[2001:db8::1]:12345"), "[2001:db8::1]:12345");
        QVERIFY(ServerBookmark::normalizeAddress("测试.example")->startsWith("xn--"));
        ServerBookmarks bookmarks(context->launcherProfileDir);
        QVERIFY(bookmarks.load());
        QVERIFY(bookmarks.entries().isEmpty());
        QVERIFY(bookmarks.save({{"测试", "Example.test:25565"}}));
        QVERIFY(!bookmarks.save({{"测试", "example.test:25565"}, {"重复", "EXAMPLE.test:25565"}}));
        QCOMPARE(bookmarks.entries().size(), 1);
        ServerBookmarks restored(context->launcherProfileDir);
        QVERIFY(restored.load());
        QCOMPARE(restored.entries().first().address, "example.test:25565");
        const auto path = context->launcherProfileDir.filePath("servers.json");
        QVERIFY(write(path, R"([{"name":"ok","address":"example.test"},false])"));
        QVERIFY(!restored.load());
        QCOMPARE(restored.entries().first().address, "example.test:25565");
        QVERIFY(write(path, "bad"));
        QVERIFY(!restored.load());
        QCOMPARE(restored.entries().size(), 1);
        HomePage page(*context, pageDownloads);
        configurePage(page);
        page.findChild<QTabBar *>("homeTabs")->setCurrentIndex(2);
        auto *dialog = page.findChild<ServerDialog *>();
        QVERIFY(dialog);
        QVERIFY(!dialog->findChild<QPushButton *>("saveServer")->isEnabled());
        QVERIFY(dialog->findChild<QLabel *>("emptyServerBookmarks")->isHidden());
        QVERIFY(!dialog->findChild<QPushButton *>("joinServer")->isEnabled());
        QCOMPARE(read(path), "bad");
        auto instance = chosen();
        instance.quickPlayMultiplayer = "example.test";
        const auto plan = instance.generateBootArg(profile);
        QVERIFY(!plan);
        QVERIFY(plan.error().message.contains("快速加入"));
    }

    void quickPlay() {
        auto game = metadata["arguments"].toObject()["game"].toArray();
        const QJsonObject rule{{"action", "allow"}, {"features", QJsonObject{{"is_quick_play_multiplayer", true}}}};
        game.append(QJsonObject{{"rules", QJsonArray{rule}}, {"value", QJsonArray{"--quickPlayMultiplayer", "${quickPlayMultiplayer}"}}});
        metadata.insert("arguments", QJsonObject{{"game", game}});
        QVERIFY(saveMetadata());
        HomePage page(*context, pageDownloads);
        configurePage(page);
        page.findChild<QTabBar *>("homeTabs")->setCurrentIndex(2);
        auto *dialog = page.findChild<ServerDialog *>();
        QVERIFY(dialog);
        auto *name = dialog->findChild<QLineEdit *>("serverName");
        auto *address = dialog->findChild<QLineEdit *>("serverAddress");
        auto *join = dialog->findChild<QPushButton *>("joinServer");
        QVERIFY(join->isEnabled());
        auto *empty = dialog->findChild<QLabel *>("emptyServerBookmarks");
        auto *save = dialog->findChild<QPushButton *>("saveServer");
        QVERIFY(empty && !empty->isHidden() && empty->text().contains("临时加入"));
        QCOMPARE(save->text(), "添加到收藏");
        name->setText("测试服务器");
        address->setText("test.EXAMPLE:1234");
        save->click();
        QVERIFY(empty->isHidden());
        QCOMPARE(save->text(), "保存更改");
        QCOMPARE(dialog->findChild<QListWidget *>("serverList")->count(), 1);
        QCOMPARE(address->text(), "test.example:1234");
        dialog->findChild<QPushButton *>("newServer")->click();
        QVERIFY(name->text().isEmpty() && address->text().isEmpty());
        QCOMPARE(save->text(), "添加到收藏");
        QCOMPARE(dialog->findChild<QListWidget *>("serverList")->count(), 1);
        name->setText("第二个");
        address->setText("localhost");
        dialog->findChild<QPushButton *>("saveServer")->click();
        address->setText("[::1]:9000");
        dialog->findChild<QPushButton *>("saveServer")->click();
        ServerBookmarks stored(context->launcherProfileDir);
        QVERIFY(stored.load());
        QCOMPARE(stored.entries().size(), 2);
        QCOMPARE(stored.entries().last().address, "[::1]:9000");
        for (auto choice : {QMessageBox::No, QMessageBox::Yes}) {
            QTimer::singleShot(0, dialog, [choice] {
                auto *question = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
                QVERIFY(question);
                question->button(choice)->click();
            });
            dialog->findChild<QPushButton *>("removeServer")->click();
            QVERIFY(stored.load());
            QCOMPARE(stored.entries().size(), choice == QMessageBox::Yes ? 1 : 2);
        }
        QCOMPARE(address->text(), "test.example:1234");
        if (qEnvironmentVariableIsSet("ZML_SERVER_SCREENSHOT"))
            QVERIFY(dialog->grab().save(qEnvironmentVariable("ZML_SERVER_SCREENSHOT")));
        auto *controller = page.findChild<OfflineLaunchController *>();
        auto *logs = page.findChild<QPlainTextEdit *>("gameLog");
        QSignalSpy done(controller, &OfflineLaunchController::finished);
        join->click();
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 10000);
        QCOMPARE(done.first().first().toInt(), 0);
        QVERIFY(logs->toPlainText().contains("JOIN=test.example:1234"));
        page.findChild<QPushButton *>("launchGame")->click();
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 2, 10000);
        QCOMPARE(done.last().first().toInt(), 0);
        QVERIFY(!logs->toPlainText().contains("JOIN="));
        QVERIFY(!read(chosen().config).contains("test.example"));
        QVERIFY(!QFileInfo::exists(chosen().directory.filePath("servers.dat")));
        QVERIFY(pageDownloads.requests.isEmpty());
    }

    void instanceLifecycleUi() {
        namespace lc = zml::lifecycle;
        const auto game = chosen().directory;
        QVERIFY(write(game.filePath("saves/Survival/level.dat"), "world"));
        QVERIFY(lc::createConfigurationVersion(game, "settings"));
        QVERIFY(lc::createSnapshot(game, "instance"));
        QVERIFY(lc::createWorldSnapshot(game, "Survival", "world"));
        InstanceLifecycleDialog dialog(minecraft->dotMinecraftDirectory, game);
        auto *tabs = dialog.findChild<QTabWidget *>("lifecycleTabs");
        auto *history = dialog.findChild<QTreeWidget *>("lifecycleHistory");
        auto *timeline = dialog.findChild<QTreeWidget *>("lifecycleVersions");
        QVERIFY(tabs && history && timeline);
        tabs->setCurrentIndex(1);
        QCOMPARE(tabs->tabText(tabs->currentIndex()), QStringLiteral("实例与世界快照"));
        QTRY_COMPARE(history->topLevelItemCount(), 2);
        QCOMPARE(history->findItems("实例快照", Qt::MatchExactly, 1).size(), 1);
        QCOMPARE(history->findItems("世界快照 · Survival", Qt::MatchExactly, 1).size(), 1);
        tabs->setCurrentIndex(3);
        QCOMPARE(tabs->tabText(tabs->currentIndex()), QStringLiteral("配置时间线"));
        QTRY_COMPARE(timeline->topLevelItemCount(), 1);
        QCOMPARE(timeline->headerItem()->text(0), QStringLiteral("修订版"));
        QCOMPARE(timeline->topLevelItem(0)->text(2), QStringLiteral("settings"));
    }

    void uiLaunch() {
        HomePage page(*context, pageDownloads);
        page.resize(1100, 700);
        page.show();
        configurePage(page);
        auto *button = page.findChild<QPushButton *>("launchGame");
        auto *controller = page.findChild<OfflineLaunchController *>();
        auto *logs = page.findChild<QPlainTextEdit *>("gameLog");
        QVERIFY(button->isEnabled());
        QSignalSpy done(controller, &OfflineLaunchController::finished);
        QTest::mouseClick(button, Qt::LeftButton);
        QVERIFY(button->isEnabled());
        QVERIFY(button->text().contains("取消") || button->text().contains("停止"));
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 10000);
        QCOMPARE(done.first().first().toInt(), 0);
        QVERIFY(logs->toPlainText().contains("AUTH_OK Notch"));
        QVERIFY(button->isEnabled());
        QVERIFY(context->OfflineProfiles.isEmpty());
        const auto started = controller->lastProcessStartedMs();
        QVERIFY(started > 0);
        auto restored = chosen();
        restored.readConfig();
        QCOMPARE(restored.lastOpenedMs, started);
        auto *tree = page.findChild<QTreeWidget *>("instanceTree");
        QVERIFY(tree && tree->topLevelItemCount() == 2);
        QCOMPARE(tree->topLevelItem(0)->text(0), "child");
        // UTF-8 跨日志信号时不能插入额外换行或损坏字符。
        logs->clear();
        const auto unicode = QString::fromUtf8("中文😀").toUtf8();
        controller->sendLog(unicode.first(2));
        controller->sendLog(unicode.mid(2));
        QCOMPARE(logs->toPlainText(), QString::fromUtf8(unicode));
        page.findChild<QComboBox *>("versionSelector")->setCurrentIndex(-1);
        QVERIFY(!button->isEnabled());
    }

    void launchDiagnostics() {
        LaunchDownloads downloads;
        const QString url = "https://fixture.test/repair-base.jar";
        const auto client = read(clientPath());
        auto file = descriptor(client);
        file.insert("url", url);
        metadata.insert("downloads", QJsonObject{{"client", file}});
        QVERIFY(saveMetadata());
        const auto child = minecraft->dotMinecraftDirectory.filePath("versions/child/child.json");
        const auto original = read(child);
        HomePage page(*context, downloads);
        page.resize(1100, 700);
        page.show();
        configurePage(page);
        QVERIFY(QFile::remove(clientPath()));
        auto *controller = page.findChild<OfflineLaunchController *>();
        auto *launch = page.findChild<QPushButton *>("launchGame");
        auto *diagnose = page.findChild<QTabBar *>("homeTabs");
        QSignalSpy done(controller, &OfflineLaunchController::finished);
        launch->click();
        QTRY_COMPARE(done.count(), 1);
        controller->sendLog("access_token=fixture-secret java.lang.OutOfMemory");
        controller->sendLog("Error: Java heap space\norg.example.Incompatible mods found");
        page.findChild<QLineEdit *>("gameLogFilter")->setText("nothing-visible");
        for (int attempt = 0; attempt < 3; ++attempt) {
            diagnose->setCurrentIndex(3);
            auto *dialog = page.findChild<LaunchDiagnosticsDialog *>();
            QVERIFY(dialog);
            auto *report = dialog->findChild<QPlainTextEdit *>("diagnosticReport");
            auto *check = dialog->findChild<QPushButton *>("checkVersionFiles");
            auto *repair = dialog->findChild<QPushButton *>("repairVersionFiles");
            QVERIFY(report->toPlainText().contains("内存耗尽"));
            QVERIFY(report->toPlainText().contains("模组冲突"));
            QVERIFY(report->toPlainText().contains("上次游戏退出码    -1"));
            QVERIFY(!report->toPlainText().contains("fixture-secret"));
            QVERIFY(!report->toPlainText().contains("mc-jwt-token"));
            QVERIFY(!repair->isEnabled());
            check->click();
            QTRY_VERIFY(check->isEnabled());
            QCOMPARE(downloads.requests.size(), attempt);
            if (attempt == 2) {
                QVERIFY(!repair->isEnabled());
                QVERIFY(report->toPlainText().contains("未发现缺失"));
                diagnose->setCurrentIndex(0);
                break;
            }
            QVERIFY2(repair->isEnabled(), qPrintable(report->toPlainText()));
            QVERIFY(report->toPlainText().contains("versions/base/base.jar"));
            if (attempt == 0 && qEnvironmentVariableIsSet("ZML_DIAGNOSTICS_SCREENSHOT"))
                QVERIFY(dialog->grab().save(qEnvironmentVariable("ZML_DIAGNOSTICS_SCREENSHOT")));
            downloads.responses[url] = attempt ? client : QByteArray("corrupt");
            QTimer::singleShot(0, dialog, [] {
                auto *question = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
                QVERIFY(question);
                question->button(QMessageBox::Yes)->click();
            });
            repair->click();
            QVERIFY(!launch->isEnabled());
            diagnose->setCurrentIndex(0);
            QTRY_VERIFY_WITH_TIMEOUT(launch->isEnabled(), 10000);
            QCOMPARE(downloads.requests.last(), url);
            QCOMPARE(read(child), original);
            if (!attempt) {
                QVERIFY(!QFile::exists(clientPath()));
                QVERIFY(page.findChild<QLabel *>("launchStatus")->text().contains("失败"));
            } else QCOMPARE(read(clientPath()), client);
        }
        launch->click();
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 2, 10000);
        QCOMPARE(done.last().first().toInt(), 0);
        QCOMPARE(downloads.requests.size(), 2);
    }

    void uiMissingFiles() {
        HomePage page(*context, pageDownloads);
        page.resize(1100, 700);
        page.show();
        configurePage(page);
        QVERIFY(QFile::remove(clientPath()));
        auto *controller = page.findChild<OfflineLaunchController *>();
        QSignalSpy done(controller, &OfflineLaunchController::finished);
        auto *button = page.findChild<QPushButton *>("launchGame");
        QTest::mouseClick(button, Qt::LeftButton);
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 10000);
        QCOMPARE(done.first().first().toInt(), -1);
        auto *error = page.findChild<QLabel *>("launchError");
        QVERIFY(error->isVisible());
        QVERIFY(error->text().contains("base.jar"));
        QVERIFY(button->isEnabled());
        QVERIFY(write(clientPath(), read(QStringLiteral(ZML_OFFLINE_JAR))));
        QTest::mouseClick(button, Qt::LeftButton);
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 2, 10000);
        QCOMPARE(done.last().first().toInt(), 0);
        QVERIFY(!error->isVisible());
        QVERIFY(context->OfflineProfiles.isEmpty());
    }

    void uiInstanceDirectory_data() {
        QTest::addColumn<bool>("independent");
        QTest::newRow("version") << false;
        QTest::newRow("independent") << true;
    }
    void uiInstanceDirectory() {
        QFETCH(bool, independent);
        QString name = "child";
        if (independent) {
            const QDir managed(minecraft->dotMinecraftDirectory.filePath("versions/[Managed]base"));
            QVERIFY(write(managed.filePath("[Managed]base.json"), QJsonDocument(metadata).toJson()));
            QVERIFY(write(managed.filePath("[Managed]base.jar"), read(clientPath())));
            QVERIFY(write(managed.filePath("zml/version.json"), "{\"managed\":true}"));
            Version dependency(*context);
            dependency.directory = managed;
            QVERIFY(dependency.loadJson());
            name = "Solo";
            QVERIFY(minecraft->storeInstance(name, dependency.spec, false, dependency, true));
        }
        const QDir runtime(minecraft->dotMinecraftDirectory.filePath((independent ? "instances/" : "versions/") + name));
        const auto configPath = runtime.filePath("zml/config.json");
        // 旧配置不能把版本实例或独立实例重新切换到共享 gameDir。
        auto legacy = QJsonDocument::fromJson(read(configPath)).object();
        legacy.insert("isolateGameDirectory", false);
        QVERIFY(write(configPath, QJsonDocument(legacy).toJson()));
        QVERIFY(minecraft->selectInstance(name));
        QVERIFY(context->saveGameDirectories());
        const auto sharedOptions = minecraft->dotMinecraftDirectory.filePath("options.txt");
        const auto instanceOptions = runtime.filePath("options.txt");
        QVERIFY(write(sharedOptions, "shared-options"));
        QVERIFY(write(instanceOptions, "instance-options"));
        HomePage page(*context, pageDownloads);
        page.resize(1100, 700);
        page.show();
        QVERIFY(!page.findChild<QCheckBox *>("isolateVersion"));
        auto *versions = page.findChild<QComboBox *>("versionSelector");
        QVERIFY(versions->findData(name) >= 0);
        versions->setCurrentIndex(versions->findData(name));
        page.findChild<QComboBox *>("javaSelector")->setEditText(javaHome());
        QCOMPARE(page.findChild<QLabel *>("gameWorkingDirectory")->text(), runtime.absolutePath());
        auto *controller = page.findChild<OfflineLaunchController *>();
        QSignalSpy done(controller, &OfflineLaunchController::finished);
        QTest::mouseClick(page.findChild<QPushButton *>("launchGame"), Qt::LeftButton);
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 10000);
        QCOMPARE(done.first().first().toInt(), 0);
        const auto log = page.findChild<QPlainTextEdit *>("gameLog")->toPlainText();
        QVERIFY(log.contains("cwd=" + runtime.absolutePath()));
        QCOMPARE(read(sharedOptions), QByteArray("shared-options"));
        QCOMPARE(read(instanceOptions), QByteArray("instance-options"));
        QVERIFY(!QJsonDocument::fromJson(read(configPath)).object().contains("isolateGameDirectory"));
        AppContext restored(context->launcherProfileDir);
        auto reopened = DotMinecraft::open(minecraft->dotMinecraftDirectory, restored);
        QVERIFY(reopened);
        const auto found = std::find_if(reopened->instances.cbegin(), reopened->instances.cend(), [&](const Instance &i) { return i.name() == name; });
        QVERIFY(found != reopened->instances.cend());
        QCOMPARE(found->directory, runtime);
        QVERIFY(restored.OfflineProfiles.isEmpty());
        QCOMPARE(found->selectedOnlineAccount, profile.uuid.toString(QUuid::Id128));
    }

    void modDependencyCards() {
        const QDir game(minecraft->dotMinecraftDirectory.filePath("versions/child"));
        QVERIFY(write(game.filePath("zml/version.json"), R"({"minecraftVersion":"base","quiltVersion":"0.28.1"})"));
        context->initializeInstances(*minecraft);
        context->minecraftDirs[0] = *minecraft;
        MockApi api;
        QVERIFY(api.listen(QHostAddress::LocalHost));
        CurseForgeSource::setFixturePort(api.serverPort());
        QVERIFY(CurseForgeSource::setSessionKey("mock-token"));
        const auto cleanup = qScopeGuard([] {
            CurseForgeSource::setSessionKey({});
            CurseForgeSource::setFixturePort(0);
        });
        LaunchDownloads downloads;
        auto artifact = [&](int project, int release, const QString &id, const QString &version) {
            const auto json = QJsonDocument(QJsonObject{{"quilt_loader", QJsonObject{{"id", id}, {"version", version}}}});
            const auto jar = archiveFiles({{"quilt.mod.json", json.toJson()}});
            auto file = MockApi::file(id + "-" + version + ".jar", jar, "base");
            downloads.responses[file["downloadUrl"].toString()] = jar;
            file["id"] = release;
            file["modId"] = project;
            file["displayName"] = version;
            return file;
        };
        auto main = artifact(81, 93, "lumen", "3.2.1");
        main["dependencies"] = QJsonArray{QJsonObject{{"modId", 82}, {"relationType", 3}},
                                           QJsonObject{{"modId", 83}, {"relationType", 2}}};
        const QJsonArray required{artifact(82, 94, "quartz", "1.8.4"), artifact(82, 95, "quartz", "1.8.3")};
        const QJsonArray optional{artifact(83, 96, "terrain", "2.4.0")};
        api.respond = [&](const MockApi::Request &request) {
            const auto path = request.url.path();
            auto project = MockApi::project();
            project["name"] = "Lumen Core";
            if (!path.startsWith("/v1/mods/82") && !path.startsWith("/v1/mods/83"))
                return MockApi::curse(request, project, main);
            const bool core = path.startsWith("/v1/mods/82");
            project["id"] = core ? 82 : 83;
            project["name"] = core ? "Quartz API" : "Terrain Cache";
            if (path.endsWith("/files"))
                return QJsonDocument(QJsonObject{{"data", core ? required : optional}});
            return QJsonDocument(QJsonObject{{"data", project}});
        };

        TabManager tabs;
        auto *page = new ResourceDownloadPage(*context, downloads, [](DownloadTaskPtr) {});
        tabs.createTab("资源下载", page);
        MainWindow window(tabs);
        window.show();
        QVERIFY(page->selectInstance(game.absolutePath()));
        auto *source = page->findChild<QComboBox *>("resourceSourcePicker");
        source->setCurrentIndex(source->findData("curseforge"));
        auto *search = page->findChild<QPushButton *>("resourceSearch");
        auto *install = page->findChild<QPushButton *>("installResource");
        auto *projects = page->findChild<QListWidget *>("resourceProjects");
        auto *confirm = page->findChild<QCheckBox *>("confirmModDependencies");
        const QSignalBlocker block(confirm);
        confirm->setChecked(true);
        search->click();
        QTRY_COMPARE(projects->count(), 1);
        projects->setCurrentRow(0);
        QTRY_VERIFY(install->isEnabled());
        auto view = [&] { return page->findChild<QDialog *>("modDependencyView"); };
        install->click();
        QTRY_VERIFY(view());
        view()->findChild<QPushButton *>("dependencyCancel")->click();
        QTRY_VERIFY(!view() && !page->hasActiveWork());
        QVERIFY(downloads.requests.isEmpty());

        install->click();
        QTRY_VERIFY(view());
        const auto boxes = view()->findChildren<QCheckBox *>("dependencyDownload");
        QCOMPARE(boxes.size(), 3);
        QVERIFY(boxes[0]->isChecked() && !boxes[0]->isEnabled());
        QVERIFY(boxes[1]->isChecked() && !boxes[1]->isEnabled());
        QVERIFY(!boxes[2]->isChecked() && boxes[2]->isEnabled());
        const auto versions = view()->findChildren<QComboBox *>("dependencyVersion");
        QCOMPARE(versions.size(), 3);
        QVERIFY(!versions[0]->isEnabled());
        QCOMPARE(versions[1]->count(), 2);
        versions[1]->setCurrentIndex(versions[1]->findData("95"));
        boxes[2]->click();
        QCOMPARE(view()->findChild<QLabel *>("dependencySelectionCount")->text(), "已选 3 项，共 3 项");
        QPointer<QDialog> previous = view();
        previous->findChild<QPushButton *>("dependencyConfirm")->click();
        QTRY_VERIFY(!previous && view());
        QVERIFY(downloads.requests.isEmpty());
        QCOMPARE(view()->findChildren<QComboBox *>("dependencyVersion")[1]->currentData().toString(), "95");
        const auto screenshot = qEnvironmentVariable("ZML_DEPENDENCY_SCREENSHOT");
        if (!screenshot.isEmpty()) QVERIFY(view()->grab().save(screenshot));
        view()->findChild<QPushButton *>("dependencyConfirm")->click();
        QTRY_VERIFY(!page->hasActiveWork());
        QCOMPARE(downloads.requests.size(), 3);
        QVERIFY(game.exists("mods/lumen-3.2.1.jar"));
        QVERIFY(game.exists("mods/quartz-1.8.3.jar"));
        QVERIFY(!game.exists("mods/quartz-1.8.4.jar"));
        QVERIFY(game.exists("mods/terrain-2.4.0.jar"));
    }

    void windowControls() {
        TabManager tabs;
        auto *home = new HomePage(*context, pageDownloads);
        configurePage(*home);
        tabs.createTab("首页", home);
        auto *other = new QLabel("下载预览");
        tabs.createTab("下载预览", other);
        for (int i = 2; i < 10; ++i)
            tabs.createTab(QString::number(i), new QWidget, TabManager::Entry::Button);
        MainWindow window(tabs);
        QVERIFY(window.findChild<QLabel *>("brandDisclaimer")->text().contains("Mojang"));
        window.show();
        QTest::qWait(30);
        auto *tabBar = window.findChild<QTabBar *>("launcherTabs");
        QVERIFY(tabBar && tabBar->isHidden());
        const auto dock = window.findChildren<QToolButton *>("dockButton");
        QCOMPARE(dock.size(), 2);
        auto *stack = window.findChild<QStackedLayout *>();
        QVERIFY(stack);
        QCOMPARE(stack->currentWidget(), home);
        QTest::keyClick(&window, Qt::Key_0, Qt::ControlModifier);
        QCOMPARE(stack->currentWidget(), tabs.tabContents.at(9));
        QTest::mouseClick(dock.at(1), Qt::LeftButton);
        QCOMPARE(stack->currentWidget(), other);
        QTest::mouseClick(dock.at(0), Qt::LeftButton);
        QCOMPARE(stack->currentWidget(), home);
        QVERIFY(window.grab().save(root->filePath("home.png")));
        const auto screenshot = qEnvironmentVariable("ZML_OFFLINE_SCREENSHOT");
        if (!screenshot.isEmpty()) QVERIFY(window.grab().save(screenshot));
        auto *top = window.findChild<TopBar *>();
        QVERIFY(top);
        const QList<QToolButton *> buttons{top->findChild<QToolButton *>("windowMinimizeButton"),
                                           top->findChild<QToolButton *>("windowMaximizeButton"),
                                           top->findChild<QToolButton *>("windowCloseButton")};
        for (auto *control : buttons) QVERIFY(control && control->isVisible());
        QCOMPARE(buttons.at(1)->accessibleName(), "最大化");
        QCOMPARE(buttons.first()->accessibleName(), "最小化");
        QCOMPARE(buttons.last()->accessibleName(), "关闭");
        const auto minimizeIcon = buttons.first()->icon().pixmap(16, 16);
        const auto closeIcon = buttons.last()->icon().pixmap(16, 16);
        QVERIFY(!minimizeIcon.isNull() && !closeIcon.isNull());
        QVERIFY(minimizeIcon.toImage() != closeIcon.toImage());
        QTest::mouseClick(buttons.first(), Qt::LeftButton);
        QVERIFY(window.isMinimized());
        window.showNormal();
        QTest::qWait(20);
        // offscreen 没有窗口管理器，检查手动拖动路径。
        const auto beforeDrag = window.pos();
        QTest::mousePress(top, Qt::LeftButton, Qt::NoModifier, QPoint(700, 24));
        const QPoint delta(22, 12);
        const QPoint next = QPoint(700, 24) + delta;
        QMouseEvent move(QEvent::MouseMove, next, top->mapToGlobal(next), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(top, &move);
        QTest::mouseRelease(top, Qt::LeftButton, Qt::NoModifier, QPoint(700, 24));
        if (QGuiApplication::platformName() == "offscreen") QCOMPARE(window.pos(), beforeDrag + delta);
        QTest::mouseClick(buttons.last(), Qt::LeftButton);
        QVERIFY(!window.isVisible());
    }





private:
    void createGraalVM(const QDir &home, int major) {
        // 只检查准备结果，不执行占位工具或镜像。
#ifdef Q_OS_WIN
        const auto files = {"bin/java.exe", "bin/native-image.exe", "bin/native-image-agent.dll"};
#else
        const auto files = {"bin/java", "bin/native-image", "lib/libnative-image-agent.so"};
#endif
        QVERIFY(write(home.filePath("release"), "JAVA_VERSION=\"" + QByteArray::number(major) + "\"\n"));
        for (const auto *name : files) {
            QVERIFY(write(home.filePath(name), "fixture"));
            QVERIFY(QFile::setPermissions(home.filePath(name), QFile::ReadOwner | QFile::ExeOwner));
        }
    }

private slots:
    void nativeImageDependencies() {
        const auto instance = chosen();
        const auto original = instance.generateBootArg(*profile.launchAccount(), LaunchTarget::NativeImage);
        QVERIFY(original);
        const auto joml = root->filePath("lib 中文/joml-1.10.9.jar");
        const auto netty = root->filePath("netty-codec-http-4.2.16.Final.jar");
        const auto log4j = root->filePath("log4j-slf4j2-impl-2.26.0.jar");
        const auto old = QByteArray::fromHex("cafebabe0000002e") + "annotations";
        const auto fixed = QByteArray::fromHex("cafebabe00000031") + "annotations";
        const auto jar = archiveFiles({{"org/joml/package-info.class", old},
                                       {"org/joml/sampling/package-info.class", old},
                                       {"org/joml/experimental/package-info.class", fixed},
                                       {"org/joml/Vector3f.class", old}});
        QVERIFY(!jar.isEmpty() && write(joml, jar));
        QVERIFY(write(netty, "fixture") && write(log4j, "fixture"));
        for (int major : {21, 25}) {
            const QDir home(root->filePath("graal-" + QString::number(major)));
            createGraalVM(home, major);
            auto plan = *original;
            QStringList paths{clientPath(), netty};
            if (major == 25) paths << joml << log4j;
            const auto cp = paths.join(QDir::listSeparator());
            plan.jvmArguments = {"-cp", cp};
            const auto image = NativeImagePlan::prepare(plan, LaunchModes::Backend::Process,
                context->launcherProfileDir, *instance.usingVersion, GraalVMSearch(*context, home.absolutePath()));
            if (!image) QFAIL(qPrintable(image.error().message));
            QCOMPARE(plan.jvmArguments.last(), cp);
            QCOMPARE((*image)->classPath, paths);
            const auto &stage = (*image)->staging;
            QVERIFY(write(stage->filePath("metadata/reflect-config.json"), "[]"));
            const auto args = (*image)->compilerArguments();
            QVERIFY(args);
            QCOMPARE(args->contains("--no-fallback"), major == 21);
            QCOMPARE(args->contains("--exclude-config"), major == 25);
            if (major == 25) {
                paths.insert(2, "joml-packages");
                QCOMPARE(read(stage->filePath("joml-packages/org/joml/package-info.class")), fixed);
                QCOMPARE(read(stage->filePath("joml-packages/org/joml/sampling/package-info.class")), fixed);
                QVERIFY(!QFileInfo::exists(stage->filePath("joml-packages/org/joml/experimental/package-info.class")));
                QVERIFY(!QFileInfo::exists(stage->filePath("joml-packages/org/joml/Vector3f.class")));
                QCOMPARE(read(joml), jar);
            }
            QCOMPARE(read(stage->filePath("classpath.args")), ("-cp\n\"" + paths.join(QDir::listSeparator()) + "\"\n").toUtf8());
        }
    }

    void nativeImageNetty_data() {
        QTest::addColumn<QString>("version");
        QTest::addColumn<bool>("withLog4j");
        QTest::addColumn<bool>("exclude");
        for (const auto *v : {"4.1.118", "4.2.7", "4.2.15", "4.2.16", "4.2.19"}) {
            QTest::newRow(v) << QString::fromLatin1(v) << true << true;
            QTest::addRow("%s-no-log4j", v) << QString::fromLatin1(v) << false << false;
        }
        QTest::newRow("other-4.1") << QStringLiteral("4.1.119") << true << false;
        QTest::newRow("other-4.2") << QStringLiteral("4.2.17") << true << false;
    }

    void nativeImageNetty() {
        QFETCH(QString, version);
        QFETCH(bool, withLog4j);
        QFETCH(bool, exclude);
        const auto instance = chosen();
        auto plan = instance.generateBootArg(*profile.launchAccount(), LaunchTarget::NativeImage);
        QVERIFY(plan);
        const QDir home(root->filePath("graal-netty"));
        createGraalVM(home, 25);
        const auto netty = root->filePath("netty-codec-http-" + version + ".Final.jar");
        QVERIFY(write(netty, "fixture"));
        QStringList paths{clientPath(), netty};
        if (withLog4j) {
            paths << root->filePath("log4j-slf4j2-impl-2.24.1.jar");
            QVERIFY(write(paths.last(), "fixture"));
        }
        plan->jvmArguments = {"-cp", paths.join(QDir::listSeparator())};
        const auto image = NativeImagePlan::prepare(*plan, LaunchModes::Backend::Process,
            context->launcherProfileDir, *instance.usingVersion, GraalVMSearch(*context, home.absolutePath()));
        if (!image) QFAIL(qPrintable(image.error().message));
        const auto &args = (*image)->compilerOptions;
        QCOMPARE(args.count("--exclude-config"), exclude ? 1 : 0);
        if (!exclude) return;
        const auto pos = args.indexOf("--exclude-config");
        const QRegularExpression jar(args.value(pos + 1));
        QVERIFY(jar.match(netty).hasMatch());
        QVERIFY(!jar.match("netty-codec-http-4.2.17.Final.jar").hasMatch());
        QCOMPARE(args.value(pos + 2), R"(META-INF/native-image/io\.netty/netty-codec-http/native-image\.properties)");
    }

    void nativeImageNeoForge() {
        const auto instance = chosen();
        const auto original = instance.generateBootArg(*profile.launchAccount(), LaunchTarget::NativeImage);
        QVERIFY(original);
        const QDir home(root->filePath("graal-neo"));
        createGraalVM(home, 25);
        const GraalVMSearch search(*context, home.absolutePath());
        const auto lwjgl = root->filePath("lib 中文/lwjgl-3.4.3-mojang.jar");
        const auto base = QByteArray::fromHex("cafebabe00000034");
        const auto jar = archiveFiles({{"org/lwjgl/system/JNI.class", base + "jni"},
                                       {"org/lwjgl/system/Upcalls.class", base + "upcalls"},
                                       {"META-INF/versions/25/org/lwjgl/system/JNI.class", base + "ffm"}});
        QVERIFY(!jar.isEmpty() && write(lwjgl, jar));
        const auto loader = root->filePath("loader-13.0.0.jar");
        QVERIFY(write(loader, "fixture"));
        const QStringList paths{lwjgl, loader, clientPath()};
        const auto cp = paths.join(QDir::listSeparator());
        for (bool neoForge : {false, true}) {
            auto plan = *original;
            if (neoForge) plan.mainClass = "net/neoforged/fml/startup/Client";
            plan.jvmArguments = {"--add-opens", "java.base/java.lang.invoke=ALL-UNNAMED",
                                 "--add-exports=java.base/jdk.internal.misc=ALL-UNNAMED",
                                 "--add-opens=java.base/java.io=ALL-UNNAMED", "--class-path=" + cp};
            const auto image = NativeImagePlan::prepare(plan, LaunchModes::Backend::Jni,
                context->launcherProfileDir, *instance.usingVersion, search);
            if (!image) QFAIL(qPrintable(image.error().message));
            const auto &stage = (*image)->staging;
            QCOMPARE((*image)->classPath, paths);
            QCOMPARE(plan.jvmArguments.last(), "--class-path=" + cp);
            QCOMPARE(read(lwjgl), jar);
            QVERIFY(write(stage->filePath("metadata/reachability-metadata.json"), "{}"));
            const auto args = (*image)->compilerArguments();
            QVERIFY(args);
            QCOMPARE(args->contains("-H:+RuntimeClassLoading"), neoForge);
            QCOMPARE(args->contains("--add-opens=java.base/java.lang.invoke=ALL-UNNAMED"), neoForge);
            QCOMPARE(args->contains("--add-exports=java.base/jdk.internal.misc=ALL-UNNAMED"), neoForge);
            QVERIFY(!args->contains("--add-opens=java.base/java.io=ALL-UNNAMED"));
            QVERIFY(!args->contains("--add-exports=jdk.naming.dns/com.sun.jndi.dns=java.naming"));
            QCOMPARE(args->filter("-H:IncludeResourceBundles=joptsimple.ExceptionMessages").size(), neoForge ? 1 : 0);
            const auto preserved = args->filter("-H:Preserve=").join(',');
            for (const auto &item : {"java.util", "java.nio.charset", "io.netty.util"})
                QCOMPARE(preserved.contains("package=" + QString::fromLatin1(item) + ","), neoForge);
            QCOMPARE(args->filter("-H:ExcludeResources=").size(), neoForge ? 1 : 0);
            QCOMPARE(read(stage->filePath("classpath.args")).contains("lwjgl-jni"), neoForge);
            if (neoForge) {
                QCOMPARE(read(stage->filePath("lwjgl-jni/org/lwjgl/system/JNI.class")), base + "jni");
                QCOMPARE(read(stage->filePath("lwjgl-jni/org/lwjgl/system/Upcalls.class")), base + "upcalls");
                const QRegularExpression exclusions(args->filter("-H:ExcludeResources=").first().section('=', 1));
                for (const auto &marker : {"net/minecraft/DetectedVersion.class", "net/minecraft/client/Minecraft.class",
                                           "assets/.mcassetsroot", "data/.mcassetsroot"})
                    QVERIFY(exclusions.match(QString::fromLatin1(marker)).hasMatch());
                QVERIFY(!exclusions.match("assets/minecraft/textures/gui/title/mojangstudios.png").hasMatch());
                QVERIFY(write((*image)->program, "image"));
                QVERIFY(write(stage->filePath("game.h"), "int run_main("));
                const auto hash = (*image)->verifyBuild();
                QVERIFY(hash && (*image)->publish(*hash));
            }
        }
        auto plan = *original;
        plan.mainClass = "net.neoforged.fml.startup.Client";
        plan.jvmArguments = {"-cp", cp};
        const auto changed = NativeImagePlan::prepare(plan, LaunchModes::Backend::Jni,
            context->launcherProfileDir, *instance.usingVersion, search);
        QVERIFY(changed && (*changed)->firstLaunch());
    }

    void nativeImageModes() {
        context->settings.scanJavaOnStartup = false;
        const QDir home(root->filePath("graal"));
        createGraalVM(home, 25);
        const auto instance = chosen();
        const GraalVMSearch search(*context, home.absolutePath());
        const auto original = instance.generateBootArg(*profile.launchAccount(), LaunchTarget::NativeImage);
        QVERIFY(original);
        JavaRequirement allowed;
        allowed.allowedMajors = {17, 21, 26};
        QVERIFY(!search.find(allowed));
        allowed.allowedMajors = {17, 25};
        QVERIFY(search.find(allowed));
        for (const auto backend : {LaunchModes::Backend::Process, LaunchModes::Backend::Jni}) {
            auto plan = *original;
            const auto prepare = [&] {
                plan = *original;
                return NativeImagePlan::prepare(plan, backend, context->launcherProfileDir,
                                                *instance.usingVersion, search);
            };
            QString program;
            {
                auto first = prepare();
                QVERIFY(first && (*first)->firstLaunch());
                QVERIFY(plan.jvmArguments.first().startsWith("-agentlib:native-image-agent="));
                program = (*first)->program;
                QVERIFY(write(program, "image"));
                QVERIFY(QFile::setPermissions(program, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
                if ((*first)->embedded) QVERIFY(write((*first)->staging->filePath("game.h"), "int run_main("));
                const auto hash = (*first)->verifyBuild();
                QVERIFY(hash && (*first)->publish(*hash));
            }
            {
                auto cached = prepare();
                QVERIFY(cached && !(*cached)->firstLaunch());
                QCOMPARE((*cached)->program, program);
                QVERIFY(plan.jvmArguments.filter("native-image-agent").isEmpty());
                QCOMPARE(plan.jvmArguments.filter("-Djava.class.path="),
                         QStringList{"-Djava.class.path=" + (*cached)->classPath.join(QDir::listSeparator())});
                QVERIFY(!plan.jvmArguments.contains("-cp"));
            }
            QVERIFY(write(program, "damaged"));
            {
                auto damaged = prepare();
                QVERIFY(damaged && (*damaged)->firstLaunch());
                QVERIFY((*damaged)->program != program);
            }
            QVERIFY(QFile::remove(program));
            auto missing = prepare();
            QVERIFY(missing && (*missing)->firstLaunch());
        }
    }

    void nativeImageErrors() {
        auto instance = chosen();
        instance.useGraalVM = true;
        instance.selectedJvm.clear();
        context->settings.scanJavaOnStartup = false;
        context->jvmList.clear();
        OfflineLaunchController controller(*context);
        QSignalSpy done(&controller, &OfflineLaunchController::finished);
        QSignalSpy errors(&controller, &OfflineLaunchController::failed);
        for (const auto mode : {LaunchModes::Backend::Jni, LaunchModes::Backend::Process}) {
            controller.start(*minecraft, instance, profile, mode);
            QTRY_COMPARE(done.size(), 1);
            QCOMPARE(done.takeFirst().first().toInt(), -1);
            QCOMPARE(errors.size(), 1);
            const auto message = errors.takeFirst().first().toString();
            QVERIFY2(message.contains("GraalVM") && message.contains("native-image"), qPrintable(message));
        }
    }

    void nativeImageRoundTrip_data() {
        QTest::addColumn<bool>("jni");
        QTest::newRow("process") << false;
        QTest::newRow("jni") << true;
    }

    void nativeImageRoundTrip() {
        QFETCH(bool, jni);
        const auto graal = qEnvironmentVariable("ZML_GRAALVM_HOME");
        if (graal.isEmpty()) QSKIP("Set ZML_GRAALVM_HOME to test Native Image");
        QVERIFY(!JvmScanner::nativeImageBuilder(QDir(graal)).isEmpty());
        context->settings.scanJavaOnStartup = false;
        context->jvmList.clear();
        auto instance = chosen();
        instance.useGraalVM = true;
        instance.selectedJvm = graal;
        instance.jvmArguments = {JvmArgConfig{{"-Dzml.reflect=OfflineFixture$DynamicFeature"}}};
        const auto mode = jni ? LaunchModes::Backend::Jni : LaunchModes::Backend::Process;
        QByteArray output;
        OfflineLaunchController controller(*context);
        connect(&controller, &OfflineLaunchController::sendLog, this,
                [&](const QByteArray &data) { output += data; });
        connect(&controller, &OfflineLaunchController::failed, this,
                [&](const QString &message) { output += message.toUtf8(); });
        QSignalSpy done(&controller, &OfflineLaunchController::finished);
        using Phase = OfflineLaunchController::Phase;
        bool cancelBuild = true;
        int builds = 0;
        connect(&controller, &OfflineLaunchController::phaseChanged, this, [&](Phase phase) {
            if (phase != Phase::Building) return;
            ++builds;
            if (cancelBuild) controller.stop();
        });
        // 首次采集后取消构建，下次启动必须再次采集。
        controller.start(*minecraft, instance, profile, mode);
        QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 30000);
        QCOMPARE(done.takeFirst().first().toInt(), -1);
        QVERIFY2(builds == 1 && output.contains("首次启动模式"), output.constData());
        cancelBuild = false;
        output.clear();
        controller.start(*minecraft, instance, profile, mode);
        QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 480000);
        QVERIFY2(done.takeFirst().first().toInt() == 0, output.constData());
        QCOMPARE(builds, 2);
        QVERIFY(output.contains("首次启动模式") && output.contains("image=jvm"));
        QVERIFY(!output.contains("mc-jwt-token"));

        // 已发布的镜像应能脱离工具链直接运行。
        output.clear();
        instance.selectedJvm.clear();
        controller.start(*minecraft, instance, profile, mode);
        QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 20000);
        QVERIFY2(done.takeFirst().first().toInt() == 0, output.constData());
        QCOMPARE(builds, 2);
        QVERIFY2(output.contains("image=runtime") && output.contains("REFLECTION_OK"), output.constData());
        QVERIFY(!output.contains("首次启动模式"));
    }

    void jniLaunch() {
        LaunchDownloads downloads;
        GameInstaller installer(downloads, nullptr, false);
        minecraft->launchMode = "jni";
        OfflineLaunchController controller(*context);
        QSignalSpy done(&controller, &OfflineLaunchController::finished);
        QByteArray output;
        connect(&controller, &OfflineLaunchController::sendLog, this, [&](const QByteArray &bytes) { output += bytes; });
        minecraft->launchInstance(chosen(), profile, controller, installer);
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 15000);
        QCOMPARE(done.first().first().toInt(), 0);
        QVERIFY(output.contains("AUTH_OK Notch"));
        minecraft->launchInstance(chosen(), profile, controller, installer);
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 2, 15000);
        QCOMPARE(done.last().first().toInt(), 0);
        QCOMPARE(output.count("AUTH_OK Notch"), 2);
        QVERIFY(!controller.isBusy());
    }

};

int main(int argc, char *argv[]) {
    if (NativeImageGameRunner::isHost(argc, argv))
        return NativeImageGameRunner::runHost(argc, argv);
    if (JniProcessGameRunner::isHost(argc, argv))
        return JniProcessGameRunner::runHost(argc, argv);
    QApplication app(argc, argv);
    OfflineTest test;
    return QTest::qExec(&test, argc, argv);
}
#include "OfflineTest.moc"
