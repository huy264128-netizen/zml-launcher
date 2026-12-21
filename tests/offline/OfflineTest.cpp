#include "Account/OAuth.hpp"
#include "AppContext/AppContext.hpp"
#include "AppContext/JvmScanner.hpp"
#include <QTcpServer>
#include <QTcpSocket>
#include "GameRunner/OfflineLaunchController.hpp"
#include "Download/DownloadManager.hpp"
#include "InstallVersion/GameInstaller.hpp"
#include <QTimer>
#include "Gui/HomePage.hpp"
#include "Gui/InstanceManagementPage.hpp"
#include "Gui/InstanceTreeWidget.hpp"
#include "Gui/DownloadListWidget.hpp"
#include <QStackedWidget>
#include <QDialog>
#include <QAction>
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
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalSpy>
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
        auto *versions = page.findChild<QComboBox *>("versionSelector");
        QVERIFY(versions);
        QVERIFY(versions->findText("child") >= 0);
        versions->setCurrentIndex(versions->findText("child"));
        page.findChild<QComboBox *>("javaSelector")->setEditText(javaHome());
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
    void authenticateFixture(bool ownsGame, const QUuid &expectedId = {}) {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));
        connect(&server, &QTcpServer::newConnection, &server, [&] {
            while (auto *socket = server.nextPendingConnection()) {
                auto buffer = std::make_shared<QByteArray>();
                connect(socket, &QTcpSocket::readyRead, socket, [socket, buffer, &ownsGame] {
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
                        body = R"({"access_token":"mc-jwt-token","expires_in":86400})";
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
        MinecraftAuthSession session;
        session.setEndpoints({QUrl(base + "/token"), QUrl(base + "/xbl"), QUrl(base + "/xsts"),
                              QUrl(base + "/mclogin"), QUrl(base + "/entitlements"), QUrl(base + "/profile")});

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

    void instanceTreeWidget() {
        InstanceTreeWidget widget(*minecraft);
        widget.resize(650, 500);
        widget.show();
        auto *tree = widget.findChild<QTreeWidget *>("instanceTree");
        auto *error = widget.findChild<QLabel *>("instanceTreeError");
        QVERIFY(tree);
        QCOMPARE(tree->topLevelItemCount(), 1);
        QCOMPARE(tree->topLevelItem(0)->childCount(), 2);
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
        QVERIFY(find("游戏"));
        QVERIFY(!find("收藏"));
        QCOMPARE(find("子目录")->parent(), find("游戏"));
        QCOMPARE(find("base")->parent(), find("子目录"));
        tree->setCurrentItem(find("base"));
        QVERIFY(!widget.renameFolderAction()->isEnabled());
        QVERIFY(widget.moveNodeAction()->isEnabled());
        tree->setCurrentItem(tree->topLevelItem(0));
        QVERIFY(!widget.moveNodeAction()->isEnabled());
        const auto saved = read(minecraft->instanceNodesConfigPath());
        QVERIFY(!widget.createFolder("base"));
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
        QCOMPARE(find("base")->parent(), tree->topLevelItem(0));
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
        QVERIFY(!tree->topLevelItem(0)->flags().testFlag(Qt::ItemIsDragEnabled));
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
        auto foreign = std::unique_ptr<QMimeData>(otherTree->model()->mimeData({otherTree->indexFromItem(otherTree->topLevelItem(0)->child(0))}));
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
        QCOMPARE(find("base")->parent(), tree->topLevelItem(0));
        mime = mimeFor("two");
        QVERIFY(drop(mime.get(), QString{}));
        QCOMPARE(find("two")->parent(), tree->topLevelItem(0));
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
        auto fillDialog = [this](const QString &value) {
            QTimer::singleShot(0, this, [value] {
                auto *dialog = qobject_cast<QInputDialog *>(QApplication::activeModalWidget());
                QVERIFY(dialog);
                dialog->setTextValue(value);
                dialog->accept();
            });
        };
        fillDialog("菜单目录");
        widget.createFolderAction()->trigger();
        QCOMPARE(minecraft->instanceFolderNames(), QStringList{"菜单目录"});
        fillDialog("重命名目录");
        widget.renameFolderAction()->trigger();
        QCOMPARE(minecraft->instanceFolderNames(), QStringList{"重命名目录"});
        auto *rootItem = tree->topLevelItem(0);
        for (int i = 0; i < rootItem->childCount(); ++i)
            if (rootItem->child(i)->text(0) == "base") tree->setCurrentItem(rootItem->child(i));
        fillDialog("/重命名目录");
        widget.moveNodeAction()->trigger();
        QCOMPARE(minecraft->instanceChildren("重命名目录"), QStringList{"base"});
        fillDialog("/");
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
        for (const auto &scenario : {"existing", "install", "independent-install", "custom-install", "fabric-install", "online-unavailable", "download-failure", "cancel", "loader", "bad-mode", "corrupt"})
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
            if (scenario == "fabric-install") {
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
        QCOMPARE(errors.count(), success || scenario == "cancel" ? 0 : 1);
        QVERIFY(!controller.isBusy());
        if (success) QVERIFY(output.contains("AUTH_OK Notch"));
        else QVERIFY(!output.contains("AUTH_OK"));
        if (!missing || scenario == "loader") QVERIFY(downloads.requests.isEmpty());
        if (scenario == "fabric-install") {
            QCOMPARE(installed.count(), 2);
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
        InstanceManagementPage page(*context, service);
        page.resize(1100, 700); page.show();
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
        forge->setCurrentIndex(forge->findData("forge-old"));
        QVERIFY(!forge->currentData().toString().isEmpty());
        mc->setCurrentIndex(mc->findData("other"));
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
        optifine->setCurrentIndex(optifine->findData("optifine-old"));
        QTest::mouseClick(apply, Qt::LeftButton);
        QCOMPARE(changed.count(), 3);
        QVERIFY(message->text().contains(QStringLiteral("尚未实现")));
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
        QVERIFY(addVersion("[Managed]base", true));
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
        QVERIFY(!instance.associateVersion(QDir(minecraft->dotMinecraftDirectory.filePath("versions/legacy-managed"))));
        // 手动塞入普通版本快照也不能绕过启动准备检查。
        instance.versionError.reset();
        instance.usingVersion = chosen().usingVersion;
        const auto bypass = instance.generateBootArg(profile);
        QVERIFY(!bypass);
        QCOMPARE(bypass.error().code, VersionErrorCode::UnmanagedVersion);
        // 自动查找会跳过普通版本和不完整的托管标记。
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
        controller.stop();
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 2, 10000);
        QVERIFY(done.last().first().toInt() != 0);
        QVERIFY(!controller.isBusy());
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

    void homeLayout() {
        QVERIFY(minecraft->createInstanceFolder("收藏"));
        QVERIFY(minecraft->moveInstanceNode("child", "收藏"));
        QVERIFY(minecraft->writeInstanceNodes());
        HomePage page(*context, pageDownloads);
        page.resize(1100, 700);
        page.show();
        QTest::qWait(20);
        auto *sidebar = page.findChild<QWidget *>("homeSidebar");
        auto *content = page.findChild<QWidget *>("homeContent");
        auto *tabs = page.findChild<QTabBar *>("homeTabs");
        auto *stack = page.findChild<QStackedWidget *>("homeStack");
        auto *list = page.findChild<DownloadListWidget *>("homeDownloads");
        auto *panel = page.findChild<QWidget *>("homeInstancePanel");
        auto *button = page.findChild<QPushButton *>("launchGame");
        QVERIFY(sidebar && content && tabs && stack && list && panel);
        QVERIFY(sidebar->geometry().right() < content->geometry().left());
        QVERIFY(tabs->geometry().top() > stack->geometry().bottom());
        QVERIFY(button->geometry().top() > panel->geometry().bottom());
        QVERIFY(panel->height() > 250);
        QCOMPARE(tabs->shape(), QTabBar::RoundedSouth);
        QCOMPARE(tabs->count(), 2);
        QCOMPARE(tabs->tabText(0), QStringLiteral("下载管理"));
        QCOMPARE(stack->count(), 2);
        QCOMPARE(stack->currentWidget(), list);
        QVERIFY(!button->isEnabled());
        auto *tree = page.findChild<QTreeWidget *>("instanceTree");
        QVERIFY(tree);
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
        QCOMPARE(page.findChild<QComboBox *>("versionSelector")->currentData().toString(), "child");
        page.findChild<QComboBox *>("javaSelector")->setEditText(javaHome());
        QVERIFY(button->isEnabled());
        QTest::mouseClick(page.findChild<QPushButton *>("launchSettings"), Qt::LeftButton);
        auto *settingsDialog = page.findChild<QDialog *>("launchSettingsDialog");
        QVERIFY(settingsDialog->isVisible());
        settingsDialog->hide();
        QCOMPARE(tabs->tabText(1), QStringLiteral("游戏日志"));
        QTest::mouseClick(tabs, Qt::LeftButton, Qt::NoModifier, tabs->tabRect(1).center());
        QCOMPARE(stack->currentIndex(), 1);
        auto *logs = page.findChild<QPlainTextEdit *>("gameLog");
        QVERIFY(logs->isVisible());
        QVERIFY(page.findChild<QLabel *>("gameLogNotice")->text().contains(QStringLiteral("临时实现")));
        QVERIFY(!page.findChild<QDialog *>("gameLogDialog"));
        auto *controller = page.findChild<OfflineLaunchController *>();
        QSignalSpy done(controller, &OfflineLaunchController::finished);
        QTest::mouseClick(button, Qt::LeftButton);
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 10000);
        QCOMPARE(done.first().first().toInt(), 0);
        QVERIFY(logs->toPlainText().contains("AUTH_OK Notch"));
        QTest::mouseClick(page.findChild<QPushButton *>("clearGameLog"), Qt::LeftButton);
        QVERIFY(logs->toPlainText().isEmpty());
        QTest::mouseClick(tabs, Qt::LeftButton, Qt::NoModifier, tabs->tabRect(0).center());
        QCOMPARE(stack->currentWidget(), list);
        auto *installer = page.findChild<GameInstaller *>();
        QVERIFY(installer);
        auto task = DownloadTaskPtr::create(QStringList{"https://fixture.test/client.jar"}, root->path(), "client.jar");
        installer->installationTaskAdded("child", task);
        QCOMPARE(list->taskCount(), 1);
        QPointer<InstanceTreeWidget> oldTree = page.findChild<InstanceTreeWidget *>();
        QTest::mouseClick(page.findChild<QPushButton *>("loadGameDirectory"), Qt::LeftButton);
        QVERIFY(!oldTree);
        QVERIFY(page.findChild<InstanceTreeWidget *>());
        QTRY_VERIFY(page.findChild<InstanceTreeWidget *>()->isVisible());
        QCOMPARE(page.findChild<QComboBox *>("versionSelector")->currentData().toString(), "child");
        if (const auto screenshot = qEnvironmentVariable("ZML_HOME_SCREENSHOT"); !screenshot.isEmpty()) {
            QCoreApplication::processEvents();
            QVERIFY(page.grab().save(screenshot));
        }
    }

    void uiLaunch() {
        HomePage page(*context, pageDownloads);
        page.resize(1100, 700);
        page.show();
        configurePage(page);
        auto *button = page.findChild<QPushButton *>("launchGame");
        auto *stop = page.findChild<QPushButton *>("stopGame");
        auto *controller = page.findChild<OfflineLaunchController *>();
        auto *logs = page.findChild<QPlainTextEdit *>("gameLog");
        QVERIFY(button->isEnabled());
        QVERIFY(!stop->isEnabled());
        QSignalSpy done(controller, &OfflineLaunchController::finished);
        QTest::mouseClick(button, Qt::LeftButton);
        QVERIFY(!button->isEnabled());
        QVERIFY(stop->isEnabled());
        QVERIFY(!page.findChild<QComboBox *>("versionSelector")->isEnabled());
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 10000);
        QCOMPARE(done.first().first().toInt(), 0);
        QVERIFY(logs->toPlainText().contains("AUTH_OK Notch"));
        QVERIFY(button->isEnabled());
        QVERIFY(!stop->isEnabled());
        QVERIFY(context->OfflineProfiles.isEmpty());
        // UTF-8 跨日志信号时不能插入额外换行或损坏字符。
        logs->clear();
        const auto unicode = QString::fromUtf8("中文😀").toUtf8();
        controller->sendLog(unicode.first(2));
        controller->sendLog(unicode.mid(2));
        QCOMPARE(logs->toPlainText(), QString::fromUtf8(unicode));
        auto *directory = page.findChild<QLineEdit *>("gameDirectory");
        directory->setText(root->filePath("not-loaded"));
        QVERIFY(!button->isEnabled());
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

    void windowControls() {
        TabManager tabs;
        auto *home = new HomePage(*context, pageDownloads);
        configurePage(*home);
        tabs.createTab("首页", home);
        auto *other = new QLabel("下载预览");
        tabs.createTab("下载预览", other);
        MainWindow window(tabs);
        QVERIFY(window.findChild<QLabel *>("brandDisclaimer")->text().contains("Mojang"));
        window.show();
        QTest::qWait(30);
        auto *tabBar = window.findChild<QTabBar *>("launcherTabs");
        QVERIFY(tabBar);
        auto *stack = window.findChild<QStackedLayout *>();
        QVERIFY(stack);
        QCOMPARE(stack->currentWidget(), home);
        QTest::mouseClick(tabBar, Qt::LeftButton, Qt::NoModifier, tabBar->tabRect(1).center());
        QCOMPARE(stack->currentWidget(), other);
        QTest::mouseClick(tabBar, Qt::LeftButton, Qt::NoModifier, tabBar->tabRect(0).center());
        QCOMPARE(stack->currentWidget(), home);
        QVERIFY(window.grab().save(root->filePath("home.png")));
        const auto screenshot = qEnvironmentVariable("ZML_OFFLINE_SCREENSHOT");
        if (!screenshot.isEmpty()) QVERIFY(window.grab().save(screenshot));
        auto *top = window.findChild<TopBar *>();
        QVERIFY(top);
        const auto buttons = top->findChildren<QToolButton *>(QString{}, Qt::FindDirectChildrenOnly);
        QCOMPARE(buttons.size(), 2);
        QTest::mouseClick(buttons.first(), Qt::LeftButton);
        QVERIFY(window.isMinimized());
        window.showNormal();
        QTest::qWait(20);
        // offscreen 只能检查拖动入口不崩溃，实际系统移动需桌面环境验证。
        QTest::mousePress(top, Qt::LeftButton, Qt::NoModifier, QPoint(700, 24));
        QTest::mouseRelease(top, Qt::LeftButton, Qt::NoModifier, QPoint(700, 24));
        QTest::mouseClick(buttons.last(), Qt::LeftButton);
        QVERIFY(!window.isVisible());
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
        QCOMPARE(done.last().first().toInt(), -1);
        QVERIFY(output.contains("Only one JVM creation attempt"));
        QVERIFY(!controller.isBusy());
    }

};

QTEST_MAIN(OfflineTest)
#include "OfflineTest.moc"
