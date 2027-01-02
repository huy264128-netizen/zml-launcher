#include "Account/OAuth.hpp"
#include "AppContext/AppContext.hpp"
#include "AppContext/JvmScanner.hpp"
#include "Download/DownloadManager.hpp"
#include "GameRunner/JniProcessGameRunner.hpp"
#include "GameRunner/NativeImageGameRunner.hpp"
#include "GameRunner/RunSessionManager.hpp"
#include "Gui/HomePage.hpp"
#include "Gui/MainWindow.hpp"
#include "Gui/RunSessionsWidget.hpp"
#include "Gui/TabManager.hpp"
#include "InstallVersion/GameInstaller.hpp"
#include "Main/JniHostCli.hpp"
#include "../player-services/TestHttpServer.hpp"
#include <QTabWidget>

#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QCryptographicHash>
#include <QLabel>
#include <QLineEdit>
#include <QLockFile>
#include <QMessageBox>
#include <QNetworkProxy>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSaveFile>
#include <QScrollArea>
#include <QScrollBar>
#include <QStackedWidget>
#include <QTabBar>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <QToolButton>
#include <QtTest>

namespace {
using Phase = RunSession::Phase;

QString javaHome() {
    return qEnvironmentVariable("ZML_RUN_TEST_JAVA", QString::fromUtf8(ZML_OFFLINE_JAVA));
}

bool write(const QString &path, const QByteArray &bytes) {
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) return false;
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
}

QByteArray read(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

QByteArray json(const QJsonObject &object) { return QJsonDocument(object).toJson(QJsonDocument::Compact); }

QString sha1(const QByteArray &bytes) {
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha1).toHex());
}

class Downloads final : public DownloadManager {
public:
    QStringList requests;
    QHash<QString, QByteArray> responses;
    int delay = 0;
    int failures = 0;
    DownloadTaskPtr download(QStringList urls, QString directory, QString name) override {
        const auto url = urls.value(0);
        requests.append(url);
        auto task = DownloadTaskPtr::create(urls, directory, name);
        QTimer::singleShot(delay, this, [this, task, url] {
            if (url.endsWith("/client") && failures > 0) {
                --failures;
                updateTask(task, DownloadTask::State::Failed, 0, 0, "fixture download failed");
                return;
            }
            const auto bytes = responses.value(url);
            if (bytes.isEmpty() || !write(QDir(task->directory()).filePath(task->fileName()), bytes))
                updateTask(task, DownloadTask::State::Failed, 0, 0, "unexpected fixture request");
            else updateTask(task, DownloadTask::State::Complete, bytes.size(), bytes.size());
        });
        return task;
    }
    void refreshTask(const DownloadTaskPtr &) override {}
};

MinecraftAuthEndpoints endpoints(TestHttpServer &server) {
    return {server.url("/token"), server.url("/xbl"), server.url("/xsts"), server.url("/login"),
            server.url("/entitlements"), server.url("/profile")};
}

void mockService(TestHttpServer &server, const QString &user, const QUuid &uuid, int lifetime = 3600, int delay = 0) {
    server.respond = [=](const ApiRequest &request) -> ApiResponse {
        if (request.path == "/token")
            return {200, R"({"access_token":"ms-test","refresh_token":"rotated-test"})", "application/json", {}, delay};
        if (request.path == "/xbl" || request.path == "/xsts")
            return {200, R"({"Token":"test","NotAfter":"2099-01-01T00:00:00.000Z","DisplayClaims":{"xui":[{"uhs":"fixture","xid":"222"}]}})"};
        if (request.path == "/login")
            return {200, json({{"access_token", "fixture-token-" + user}, {"expires_in", lifetime}})};
        if (request.path == "/entitlements") return {200, R"({"items":[{"name":"game_minecraft"}]})"};
        if (request.path == "/profile") return {200, json({{"name", user}, {"id", uuid.toString(QUuid::Id128)}})};
        return {404, "{}"};
    };
}

void authenticate(MicrosoftOnlineProfile &result, const QString &user, const QUuid &uuid, int lifetime = 3600) {
    TestHttpServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    mockService(server, user, uuid, lifetime);
    MinecraftAuthSession auth;
    auth.setEndpoints(endpoints(server));
    QSignalSpy ok(&auth, &MinecraftAuthSession::authenticated);
    QSignalSpy errors(&auth, &MinecraftAuthSession::failed);
    MicrosoftOnlineProfile seed;
    seed.uuid = uuid;
    seed.refreshToken = "fixture-refresh";
    auth.refresh(seed);
    QTRY_VERIFY_WITH_TIMEOUT(!ok.isEmpty() || !errors.isEmpty(), 5000);
    QVERIFY2(errors.isEmpty(), qPrintable(errors.value(0).value(0).toString()));
    result = ok.first().first().value<MicrosoftOnlineProfile>();
    QVERIFY(result.launchAccount());
}

void selectInstance(HomePage &page, const QString &name, int account = 0, const QString &mode = "process") {
    auto *tree = page.findChild<QTreeWidget *>("instanceTree");
    QVERIFY(tree && tree->isEnabled());
    QTreeWidgetItemIterator it(tree);
    while (*it && (*it)->data(0, Qt::UserRole).toString() != name) ++it;
    QVERIFY(*it);
    tree->setCurrentItem(*it);
    QTest::keyClick(tree, Qt::Key_Return);
    QCOMPARE(page.findChild<QComboBox *>("versionSelector")->currentData().toString(), name);
    auto *backend = page.findChild<QComboBox *>("backendSelector");
    backend->setCurrentIndex(backend->findData(mode));
    page.findChild<QComboBox *>("onlineAccountSelector")->setCurrentIndex(account);
    page.findChild<QComboBox *>("javaSelector")->setEditText(javaHome());
}

QString logText(HomePage &page) {
    auto *tabs = page.findChild<QStackedWidget *>("sessionLogs");
    return tabs->currentWidget()->findChild<QPlainTextEdit *>("gameLog")->toPlainText();
}

void answer(QWidget &window, const QString &name, QMessageBox::StandardButton choice) {
    QPointer<QMessageBox> box = window.findChild<QMessageBox *>(name);
    QVERIFY(box && box->isVisible());
    QTest::mouseClick(box->button(choice), Qt::LeftButton);
    QTRY_VERIFY(!box);
}
} // namespace

class RunSessionTest final : public QObject {
    Q_OBJECT
    MicrosoftOnlineProfile alpha, beta;
    std::unique_ptr<QTemporaryDir> room;
    std::unique_ptr<AppContext> context;
    std::optional<DotMinecraft> game;
    std::unique_ptr<Downloads> downloads;
    QByteArray jar, metadata;
    const QByteArray index = R"({"objects":{}})";

    void createGame(QDir root) {
        QVERIFY(write(root.filePath("versions/base/base.jar"), jar));
        QVERIFY(write(root.filePath("versions/base/base.json"), metadata));
        QVERIFY(write(root.filePath("assets/indexes/test.json"), index));
        for (QString name : {"Alpha", "Beta", "Gamma"})
            QVERIFY(write(root.filePath("versions/" + name + "/" + name + ".json"),
                          json({{"id", name}, {"inheritsFrom", "base"}})));
    }

    Instance instance(const QString &name, const DotMinecraft &world) {
        for (auto item : world.instances) {
            if (item.name() != name) continue;
            item.selectedJvm = javaHome();
            return item;
        }
        return Instance(*context);
    }

    Instance independent(const QString &name) {
        Instance item(*context);
        item.minecraftDirectory = game->dotMinecraftDirectory;
        item.directory = item.instanceDirectory = QDir(item.minecraftDirectory.filePath("instances/" + name));
        item.config = item.directory.filePath("zml/config.json");
        item.selectedJvm = javaHome();
        item.requiredVersion.minecraftVersion = "base";
        return item;
    }

private slots:
    void initTestCase() {
        authenticate(alpha, "FirstUser", QUuid::createUuid());
        authenticate(beta, "SecondUser", QUuid::createUuid());
        jar = read(ZML_OFFLINE_JAR);
        QVERIFY(!jar.isEmpty());
        const QJsonObject client{{"url", "https://fixture.test/client"}, {"sha1", sha1(jar)}, {"size", jar.size()}};
        const QJsonObject assets{{"id", "test"}, {"url", "https://fixture.test/index"},
                                 {"sha1", sha1(index)}, {"size", index.size()}};
        const QJsonObject rule{{"action", "allow"}, {"features", QJsonObject{{"is_quick_play_multiplayer", true}}}};
        QJsonArray args{"--username", "${auth_player_name}", "--accessToken", "${auth_access_token}",
                        "--gameDir", "${game_directory}"};
        args.append(QJsonObject{{"rules", QJsonArray{rule}},
                                {"value", QJsonArray{"--quickPlayMultiplayer", "${quickPlayMultiplayer}"}}});
        metadata = json({{"id", "base"}, {"mainClass", "RunFixture"}, {"libraries", QJsonArray{}},
                         {"javaVersion", QJsonObject{{"majorVersion", 8}}}, {"assetIndex", assets},
                         {"downloads", QJsonObject{{"client", client}}},
                         {"arguments", QJsonObject{{"game", args}}}});
    }

    void init() {
        room = std::make_unique<QTemporaryDir>();
        QVERIFY(room->isValid());
        context = std::make_unique<AppContext>(QDir(room->filePath("ZML Launcher")));
        context->settings.scanJavaOnStartup = false;
        context->settings.autoInstallJava = false;
        context->settings.checkLauncherUpdates = false;
        context->OnlineProfiles = {alpha, beta};
        const QDir root(room->filePath("测试 game"));
        createGame(root);
        game = DotMinecraft::open(root, *context);
        QVERIFY(game);
        QCOMPARE(game->instances.size(), 4);
        context->minecraftDirs = {*game};
        downloads = std::make_unique<Downloads>();
    }

    void cleanup() {
        QThreadPool::globalInstance()->waitForDone();
        game.reset();
        downloads.reset();
        context.reset();
        room.reset();
    }

    void exportLaunchCommands() {
        const auto root = game->dotMinecraftDirectory;
        const auto special = QStringLiteral("玩家's $World & Co");
        for (const auto &name : {special, QStringLiteral("--invalid")})
            QVERIFY(write(root.filePath("instances/" + name + "/zml/config.json"), R"({"minecraftVersion":"base"})"));
        context->initializeInstances(context->minecraftDirs.first());
        TabManager navigation;
        auto *home = new HomePage(*context, *downloads);
        navigation.createTab("首页", home);
        MainWindow window(navigation);
        window.show();
        auto *versions = home->findChild<QComboBox *>("versionSelector");
        auto *shell = home->findChild<QPushButton *>("exportLaunchCommand");
        auto *status = home->findChild<QLabel *>("launchSettingsStatus");
        auto *tabs = home->findChild<QTabWidget *>("managementTabs");
        QVERIFY(versions && shell && status && tabs);
        for (int i = 0; i < tabs->count(); ++i)
            if (tabs->tabText(i) == "启动设置") tabs->setCurrentIndex(i);
        QTRY_VERIFY(shell->isVisible());
        QVERIFY(!shell->isEnabled());
        versions->setCurrentIndex(versions->findData("Beta"));
        QTRY_VERIFY(shell->isEnabled());
        auto *clipboard = QApplication::clipboard();
        auto *java = home->findChild<QComboBox *>("javaSelector");
        java->setEditText("unsaved-java");
        const auto path = instance("Beta", *game).config;
        const auto saved = read(path);
        QTest::mouseClick(shell, Qt::LeftButton);
        QVERIFY(clipboard->text().contains(" --launch --instance 'Beta' --root "));
        QVERIFY(status->text().contains("已复制启动命令"));
        for (auto size : {QSize(1200, 800), QSize(720, 480)}) {
            window.resize(size);
            QTest::qWait(40);
            // 整个实例管理面板在窄窗下可横向滚动，先把右侧设置移入视野。
            for (auto *parent = shell->parentWidget(); parent; parent = parent->parentWidget())
                if (auto *scroll = qobject_cast<QScrollArea *>(parent))
                    scroll->horizontalScrollBar()->setValue(scroll->horizontalScrollBar()->maximum());
            shell->click();
            QTest::qWait(30);
            QVERIFY(shell->width() >= shell->minimumSizeHint().width());
            QVERIFY(!shell->visibleRegion().isEmpty());
            QVERIFY(!status->visibleRegion().isEmpty());
            if (const auto file = qEnvironmentVariable("ZML_COMMAND_SCREENSHOT"); !file.isEmpty())
                QVERIFY(window.grab().save(file + QString::number(size.width()) + ".png"));
        }
        versions->setCurrentIndex(versions->findData(special));
        QCOMPARE(versions->currentData().toString(), special);
        QTest::mouseClick(shell, Qt::LeftButton);
        const auto command = clipboard->text();
        QVERIFY(!command.contains("fixture-token") && !command.contains("FirstUser"));
#ifdef Q_OS_LINUX
        // 用本地 shell 检查引用规则，只打印 argv，不执行导出的命令。
        QProcess split;
        split.start("/bin/sh", {"-c", "printf '%s\\0' " + command});
        QVERIFY(split.waitForFinished());
        QCOMPARE(split.exitCode(), 0);
        const QList<QByteArray> expected{QCoreApplication::applicationFilePath().toUtf8(), "--launch",
                                        "--instance", special.toUtf8(), "--root", root.absolutePath().toUtf8(), ""};
        QCOMPARE(split.readAllStandardOutput().split('\0'), expected);
#else
        QVERIFY(command.startsWith("& '") && command.contains("玩家''s"));
#endif
        versions->setCurrentIndex(versions->findData("--invalid"));
        QCOMPARE(versions->currentData().toString(), QStringLiteral("--invalid"));
        shell->click();
        QCOMPARE(clipboard->text(), command);
        QVERIFY(status->text().contains("剪贴板未更改"));
        QCOMPARE(read(path), saved);
        QCOMPARE(home->runSessions().activeCount(), 0);
        versions->setCurrentIndex(-1);
        QVERIFY(!shell->isEnabled());
    }

    void parallelUi_data() {
        QTest::addColumn<QString>("firstMode");
        QTest::addColumn<QString>("secondMode");
        QTest::newRow("two-processes") << QString("process") << QString("process");
        QTest::newRow("two-jni-hosts") << QString("jni") << QString("jni");
        QTest::newRow("mixed") << QString("process") << QString("jni");
    }

    void parallelUi() {
        QFETCH(QString, firstMode);
        QFETCH(QString, secondMode);
        TabManager navigation;
        auto *home = new HomePage(*context, *downloads);
        navigation.createTab("首页", home);
        MainWindow window(navigation);
        window.resize(1160, 780);
        window.show();
        QTest::qWait(30);
        auto &sessions = home->runSessions();
        QSignalSpy started(&sessions, &RunSessionManager::gameStarted);
        QSignalSpy exited(&sessions, &RunSessionManager::gameExited);
        bool locksReleased = true;
        connect(&sessions, &RunSessionManager::gameExited, home, [&](const QString &path) {
            locksReleased &= bool(RunSessionManager::reserve(game->dotMinecraftDirectory, QDir(path)));
        });
        auto *launch = home->findChild<QPushButton *>("launchGame");
        auto *tabs = home->findChild<QTabBar *>("homeTabs");
        auto *selector = home->findChild<QComboBox *>("runSessionSelector");
        auto *action = home->findChild<QPushButton *>("runSessionAction");
        QVERIFY(launch && selector && action && tabs);
        tabs->setCurrentIndex(0);
        const auto first = instance("Alpha", *game);
        const auto second = instance("Beta", *game);
        selectInstance(*home, "Alpha", 0, firstMode);
        QVERIFY(launch->isEnabled());
        QTest::mouseClick(launch, Qt::LeftButton);
        QVERIFY(launch->isEnabled() && launch->property("stopMode").toBool());
        auto *a = sessions.find(first.directory);
        QVERIFY(a && a->active());
        QTRY_VERIFY_WITH_TIMEOUT(logText(*home).contains("secret=[redacted]") || !a->active(), 10000);
        QVERIFY2(a->active(), qPrintable(a->error() + logText(*home)));
        QCOMPARE(launch->text(), QStringLiteral("停止游戏"));
        QVERIFY(logText(*home).contains("Alpha:READY FirstUser"));
        QVERIFY(!logText(*home).contains("fixture-token-"));
        QVERIFY(!home->canModifyGlobalSettings());
        QVERIFY(!sessions.start(*game, first, alpha));
        QVERIFY(!InstanceModLock::acquire(first.directory));
        QCOMPARE(sessions.activeCount(), 1);
        auto *panel = home->findChild<QTabWidget *>("managementTabs");
        QVERIFY(panel);
        panel->setCurrentIndex(2);
        QVERIFY(home->findChild<QTreeWidget *>("instanceTree")->isEnabled());
        panel->setCurrentIndex(0);
        home->reloadDirectory(game->dotMinecraftDirectory.absolutePath());
        selectInstance(*home, "Beta", 1, secondMode);
        QVERIFY(launch->isEnabled() && !launch->property("stopMode").toBool());
        QCOMPARE(launch->text(), QStringLiteral("启动游戏"));
        QTest::mouseClick(launch, Qt::LeftButton);
        auto *b = sessions.find(second.directory);
        QVERIFY(b && b != a && &a->controller() != &b->controller());
        const auto oldB = b->id();
        QTRY_VERIFY_WITH_TIMEOUT(logText(*home).contains("secret=[redacted]") || !b->active(), 10000);
        QVERIFY2(b->active(), qPrintable(b->error() + logText(*home)));
        QCOMPARE(sessions.activeCount(), 2);
        QCOMPARE(selector->count(), 2);
        QCOMPARE(started.count(), 2);
        QVERIFY(a->processId() > 0 && b->processId() > 0 && a->processId() != b->processId());
        QCOMPARE(selector->currentData().toUuid(), b->id());
        QVERIFY(selector->currentText().contains(secondMode == "jni" ? "ZML Host" : "标准启动"));
        QVERIFY(logText(*home).contains("Beta:READY SecondUser"));
        QVERIFY(logText(*home).contains("Beta:stderr"));
        QVERIFY(!logText(*home).contains("FirstUser") && !logText(*home).contains("Alpha:"));
        QVERIFY(!logText(*home).contains("fixture-token-"));
        auto *details = home->findChild<QLabel *>("runSessionDetails");
        QVERIFY(details->text().contains(QString::number(b->processId())));
#ifdef Q_OS_LINUX
        QTRY_VERIFY(details->text().contains("CPU") && details->text().contains("物理内存"));
#endif
        if (secondMode == "process") {
            tabs->setCurrentIndex(1);
            auto *stack = home->findChild<QStackedWidget *>("sessionMonitors");
            auto *monitor = stack->currentWidget();
            QCOMPARE(monitor->objectName(), "sessionProcessMonitor");
#ifdef Q_OS_LINUX
            QTRY_VERIFY(monitor->findChild<QLabel *>("sessionCpu")->text().contains('%'));
            QVERIFY(!monitor->findChild<QLabel *>("sessionResidentMemory")->text().contains("—"));
#endif
            selector->setCurrentIndex(selector->findData(a->id()));
            QVERIFY(stack->currentWidget() != monitor);
#ifdef Q_OS_LINUX
            QTRY_VERIFY(stack->currentWidget()->findChild<QLabel *>("sessionCpu")->text().contains('%'));
#endif
            selector->setCurrentIndex(selector->findData(b->id()));
            QCOMPARE(stack->currentWidget(), monitor);
            if (qEnvironmentVariableIsSet("ZML_SESSION_SCREENSHOT")) {
                QCoreApplication::processEvents();
                QVERIFY(window.grab().save(qEnvironmentVariable("ZML_SESSION_SCREENSHOT") + ".process.png"));
            }
            tabs->setCurrentIndex(0);
        } else {
            tabs->setCurrentIndex(1);
            auto *stack = home->findChild<QStackedWidget *>("sessionMonitors");
            auto *monitor = stack->currentWidget();
            auto *capture = monitor->findChild<QPushButton *>("runtimeCapture");
            auto *threads = monitor->findChild<QTreeWidget *>("runtimeThreads");
            QTRY_VERIFY_WITH_TIMEOUT(monitor->findChild<QLabel *>("runtimeHeapUsed")->text() != "—", 8000);
            QVERIFY(b->controller().runtimeMonitorActive());
            QTest::mouseClick(capture, Qt::LeftButton);
            QTRY_VERIFY_WITH_TIMEOUT(threads->topLevelItemCount() > 0, 5000);
            QCOMPARE(threads->findItems("Beta:[redacted]", Qt::MatchExactly).size(), 1);
            QVERIFY(threads->findItems("fixture-token", Qt::MatchContains).isEmpty());
            selector->setCurrentIndex(selector->findData(a->id()));
            QVERIFY(stack->currentWidget() != monitor);
            QCOMPARE(a->controller().runtimeMonitorActive(), firstMode == "jni");
            if (firstMode == "process") {
                QCOMPARE(stack->currentWidget()->objectName(), "sessionProcessMonitor");
                QVERIFY(!stack->currentWidget()->findChild<QTreeWidget *>("runtimeThreads"));
            } else {
                QCOMPARE(stack->currentWidget()->findChild<QTreeWidget *>("runtimeThreads")->topLevelItemCount(), 0);
                auto *other = stack->currentWidget();
                QTRY_VERIFY_WITH_TIMEOUT(other->findChild<QLabel *>("runtimeHeapUsed")->text() != "—", 8000);
                QTest::mouseClick(other->findChild<QPushButton *>("runtimeCapture"), Qt::LeftButton);
                auto *otherThreads = other->findChild<QTreeWidget *>("runtimeThreads");
                QTRY_VERIFY_WITH_TIMEOUT(otherThreads->topLevelItemCount() > 0, 5000);
                QCOMPARE(otherThreads->findItems("Alpha:[redacted]", Qt::MatchExactly).size(), 1);
                QVERIFY(otherThreads->findItems("Beta:", Qt::MatchContains).isEmpty());
            }
            selector->setCurrentIndex(selector->findData(b->id()));
            QCOMPARE(stack->currentWidget(), monitor);
            QVERIFY(threads->topLevelItemCount() > 0);
            if (qEnvironmentVariableIsSet("ZML_SESSION_SCREENSHOT")) {
                QCoreApplication::processEvents();
                QVERIFY(window.grab().save(qEnvironmentVariable("ZML_SESSION_SCREENSHOT")));
            }
            tabs->setCurrentIndex(0);
        }

        // 查看 A 不改变左侧 B。取消确认、停止 A、B 的后续 ping 依次验证路由。
        selector->setCurrentIndex(selector->findData(a->id()));
        QCOMPARE(home->findChild<QComboBox *>("versionSelector")->currentData().toString(), "Beta");
        QCOMPARE(home->findChild<QComboBox *>("onlineAccountSelector")->currentIndex(), 1);
        QVERIFY(logText(*home).contains("Alpha:") && !logText(*home).contains("Beta:"));
        QTest::mouseClick(action, Qt::LeftButton);
        answer(window, "confirmStopSession", QMessageBox::Cancel);
        QCOMPARE(sessions.activeCount(), 2);
        QTest::mouseClick(action, Qt::LeftButton);
        answer(window, "confirmStopSession", QMessageBox::Yes);
        QTRY_VERIFY_WITH_TIMEOUT(!a->active(), 8000);
        QCOMPARE(exited.count(), 1);
        QCOMPARE(exited.first().at(1).toUuid(), a->id());
        QVERIFY(exited.first().at(3).toBool());
        QVERIFY(a->stopped() && b->active());
        QVERIFY(locksReleased);
        QVERIFY(!InstanceModLock::acquire(second.directory));
        QTest::mouseClick(home->findChild<QStackedWidget *>("sessionLogs")->currentWidget()
                              ->findChild<QPushButton *>("clearGameLog"), Qt::LeftButton);
        QVERIFY(logText(*home).isEmpty());
        selector->setCurrentIndex(selector->findData(b->id()));
        QVERIFY(write(second.directory.filePath("ping"), {}));
        QTRY_VERIFY(logText(*home).contains("Beta:PONG"));
        QVERIFY(write(second.directory.filePath("exit"), "27"));
        QTRY_VERIFY_WITH_TIMEOUT(!b->active(), 8000);
        QCOMPARE(exited.count(), 2);
        QCOMPARE(exited.last().at(2).toInt(), 27);
        QVERIFY(!exited.last().at(3).toBool());
        QVERIFY(details->text().contains("退出码 27"));
        QVERIFY(launch->isEnabled());
        QVERIFY(locksReleased);
        QVERIFY(home->canModifyGlobalSettings());

        // 复用同一目录再次启动，旧 ID 的 stop 和晚到的续跑结果都应无效。
        QVERIFY(QFile::remove(second.directory.filePath("exit")));
        QTest::mouseClick(launch, Qt::LeftButton);
        QVERIFY(b->id() != oldB && !sessions.find(oldB));
        sessions.stop(oldB);
        sessions.resumeAfterRefresh(oldB, alpha);
        sessions.resumeAfterJava(oldB, "stale");
        QTRY_VERIFY_WITH_TIMEOUT(logText(*home).contains("Beta:READY") || !b->active(), 10000);
        QVERIFY(b->active());
        QVERIFY(!logText(*home).contains("Beta:PONG"));
        QVERIFY(write(second.directory.filePath("failure"), {}));
        QTRY_VERIFY_WITH_TIMEOUT(!b->active(), 8000);
        QVERIFY(b->exitCode() && *b->exitCode() != 0);
        QVERIFY(logText(*home).contains("Beta:fixture-failure"));
        QCOMPARE(exited.count(), 3);
        QVERIFY(locksReleased);
        QTest::mouseClick(action, Qt::LeftButton);
        QCOMPARE(selector->count(), 1);
        QCOMPARE(selector->currentData().toUuid(), a->id());
        QTest::mouseClick(action, Qt::LeftButton);
        QCOMPARE(selector->count(), 0);
        QVERIFY(!selector->isVisible());
        QVERIFY(!read(second.config).contains("fixture-token"));
    }

    void locksAndAliases() {
        auto first = instance("Alpha", *game);
        const QDir root = game->dotMinecraftDirectory;
        const QDir otherRoot(room->filePath("other"));
        createGame(otherRoot);
        auto other = DotMinecraft::open(otherRoot, *context);
        QVERIFY(other);
        const auto sameName = instance("Alpha", *other);
        RunSessionManager sessions(*context, *downloads);
        QSignalSpy started(&sessions, &RunSessionManager::gameStarted);
        QSignalSpy exits(&sessions, &RunSessionManager::gameExited);
        QVERIFY(root.mkpath("zml"));
        QLockFile install(root.filePath("zml/install.lock"));
        QVERIFY(install.tryLock(0));
        auto id = sessions.start(*game, first, alpha);
        QVERIFY(id);
        auto *queued = sessions.find(*id);
        QVERIFY(queued && queued->phase() == Phase::Queued);
        QVERIFY(!InstanceModLock::acquire(first.directory));
        QVERIFY(!sessions.start(*game, first, alpha));
#ifdef Q_OS_UNIX
        const QDir alias(room->filePath("alias"));
        QVERIFY(QFile::link(root.absolutePath(), alias.absolutePath()));
        auto aliased = first;
        aliased.directory = QDir(alias.filePath("versions/Alpha"));
        QCOMPARE(sessions.find(aliased.directory), queued);
        QVERIFY(!sessions.start(*game, aliased, alpha));
        QVERIFY(sessions.hasActiveInRoot(alias));
#endif
        const auto parallel = sessions.start(*other, sameName, beta);
        QVERIFY(parallel);
        QTRY_COMPARE_WITH_TIMEOUT(started.count(), 1, 8000);
        QCOMPARE(started.first().at(1).toUuid(), *parallel);
        QVERIFY(queued->active() && !queued->processId());
        QVERIFY(sessions.hasActiveInRoot(root));
        sessions.stop(*id);
        QVERIFY(!queued->active());
        QVERIFY(InstanceModLock::acquire(first.directory));
        QCOMPARE(exits.count(), 0);
        id = sessions.start(*game, first, alpha);
        QVERIFY(id);
        install.unlock();
        QTRY_COMPARE_WITH_TIMEOUT(started.count(), 2, 8000);
        QCOMPARE(sessions.activeCount(), 2);
        QVERIFY(install.tryLock(0)); // 游戏进程不会一直占用共享安装锁。
        install.unlock();
        QVERIFY(write(first.directory.filePath("exit"), "0"));
        QTRY_COMPARE_WITH_TIMEOUT(exits.count(), 1, 8000);
        QVERIFY(sessions.isActive(sameName.directory));
        QVERIFY(!sessions.hasActiveInRoot(root));
        sessions.stopAll();
        QTRY_COMPARE_WITH_TIMEOUT(sessions.activeCount(), 0, 8000);
        QCOMPARE(exits.count(), 2);

        const auto relative = root.relativeFilePath(first.directory.absolutePath());
        const auto hash = QCryptographicHash::hash(relative.toUtf8(), QCryptographicHash::Sha256).toHex();
        QLockFile lifecycle(root.filePath("zml/.lifecycle-" + hash + ".lock"));
        QVERIFY(lifecycle.tryLock(0));
        QVERIFY(!sessions.start(*game, first, alpha));
        lifecycle.unlock();
        QLockFile sync(first.directory.filePath("zml/cloud-sync.lock"));
        QVERIFY(sync.tryLock(0));
        QVERIFY(!sessions.start(*game, first, alpha));
        sync.unlock();
        QVERIFY(RunSessionManager::reserve(root, first.directory));
        QVERIFY(!RunSessionManager::reserve(root, sameName.directory));
        QVERIFY(!RunSessionManager::reserve(root, root));
    }

    void queuedDirectoryReplacement() {
        const auto first = instance("Alpha", *game);
        const QDir root = game->dotMinecraftDirectory;
        QVERIFY(root.mkpath("zml"));
        QLockFile install(root.filePath("zml/install.lock"));
        QVERIFY(install.tryLock(0));
        RunSessionManager sessions(*context, *downloads);
        QSignalSpy started(&sessions, &RunSessionManager::gameStarted);
        const auto id = sessions.start(*game, first, alpha);
        QVERIFY(id);
        auto *queued = sessions.find(*id);
        QVERIFY(queued && queued->phase() == Phase::Queued);
        const auto path = first.directory.absolutePath();
        QVERIFY(QDir().rename(path, path + "-moved"));
        QVERIFY(write(first.directory.filePath("Alpha.json"), R"({"id":"Alpha","inheritsFrom":"base"})"));
        QVERIFY(first.directory.mkpath("zml"));
        const auto replacement = first.directory.filePath("zml/cloud-sync.lock");
        QLockFile newcomer(replacement);
        QVERIFY(newcomer.tryLock(0));
        install.unlock();
        QTRY_VERIFY_WITH_TIMEOUT(!queued->active() || !started.isEmpty(), 5000);
        QVERIFY(started.isEmpty());
        QVERIFY(!queued->error().isEmpty());
        QVERIFY(!sessions.find(first.directory));
        QVERIFY(InstanceModLock::acquire(first.directory));
        QVERIFY(QFileInfo::exists(replacement));
        QVERIFY(!QFileInfo::exists(path + "-moved/zml/cloud-sync.lock"));
        newcomer.unlock();
        QVERIFY(RunSessionManager::reserve(root, first.directory));
    }

    void directoryAndVersionGuards() {
        const auto first = instance("Alpha", *game);
        const auto other = instance("Beta", *game);
        const auto root = game->dotMinecraftDirectory;
        RunSessionManager sessions(*context, *downloads);
        QSignalSpy started(&sessions, &RunSessionManager::gameStarted);
        auto foreign = independent("Foreign");
        const QDir outsideGame(room->filePath("unrelated-game"));
        createGame(outsideGame);
        foreign.versionDirectory = QDir(outsideGame.filePath("versions/base"));
        QVERIFY(write(foreign.config, "{}"));
        const auto outsideId = sessions.start(*game, foreign, alpha);
        QVERIFY(outsideId && !sessions.find(*outsideId)->active());
        QVERIFY(sessions.find(*outsideId)->error().contains("关联版本"));
        auto forged = first;
        forged.versionDirectory = other.directory;
        QVERIFY(!sessions.start(*game, forged, alpha));
        forged = first;
        forged.minecraftDirectory = other.directory;
        QVERIFY(!sessions.start(*game, forged, alpha));
        forged = first;
        forged.versionAsInstance = false;
        forged.instanceDirectory = first.directory;
        QVERIFY(!sessions.start(*game, forged, alpha));
        auto held = RunSessionManager::reserve(root, first.directory);
        QVERIFY(held);
        QVERIFY(!sessions.start(*game, other, beta, std::move(*held)));
        QVERIFY(InstanceModLock::acquire(first.directory));

#ifdef Q_OS_UNIX
        const auto unsafe = independent("Unsafe");
        const auto outside = room->filePath("outside");
        QVERIFY(QDir().mkpath(outside));
        QVERIFY(unsafe.directory.mkpath("."));
        QVERIFY(QFile::link(outside, unsafe.directory.filePath("zml")));
        QVERIFY(!RunSessionManager::reserve(root, unsafe.directory));
        QVERIFY(!QFileInfo::exists(QDir(outside).filePath("cloud-sync.lock")));
        const auto original = room->filePath("regular-file");
        QVERIFY(write(original, "untouched"));
        const auto hardLink = first.directory.filePath("zml/cloud-sync.lock");
        QVERIFY(createHardLink(QFileInfo(original).filesystemFilePath(), QFileInfo(hardLink).filesystemFilePath()));
        QVERIFY(!RunSessionManager::reserve(root, first.directory));
        QCOMPARE(read(original), QByteArray("untouched"));
        QVERIFY(QFile::remove(hardLink));
#endif
        // 关联文件消失时不能误用另一个继承同一基版的运行目录。
        QVERIFY(QFile::remove(first.directory.filePath("Alpha.json")));
        const auto id = sessions.start(*game, first, alpha);
        QVERIFY(id);
        QTRY_VERIFY(!sessions.find(*id)->active());
        QVERIFY(sessions.find(*id)->error().contains("版本绑定实例"));
        QVERIFY(started.isEmpty());
        QVERIFY(downloads->requests.isEmpty());
        QVERIFY(RunSessionManager::reserve(root, first.directory));
        auto missing = other;
        missing.selectedJvm.clear();
        context->jvmList.clear();
        const auto noJava = sessions.start(*game, missing, beta);
        QVERIFY(noJava);
        QTRY_VERIFY(!sessions.find(*noJava)->active());
        QVERIFY(sessions.find(*noJava)->error().contains("Java"));
        QVERIFY(started.isEmpty());
    }

    void quickPlayKeepsTarget() {
        HomePage page(*context, *downloads);
        page.resize(1100, 740);
        page.show();
        auto &sessions = page.runSessions();
        QSignalSpy started(&sessions, &RunSessionManager::gameStarted);
        auto *tabs = page.findChild<QTabBar *>("homeTabs");
        auto *stack = page.findChild<QStackedWidget *>("homeStack");
        auto *server = page.findChild<QWidget *>("serverPage");
        QVERIFY(tabs && stack && server);
        auto *join = server->findChild<QPushButton *>("joinServer");
        auto *address = server->findChild<QLineEdit *>("serverAddress");
        QVERIFY(join && address);
        const auto openServers = [&] {
            const int serverIndex = stack->indexOf(server);
            if (tabs->currentIndex() == serverIndex) tabs->setCurrentIndex(0);
            tabs->setCurrentIndex(serverIndex);
            QCOMPARE(stack->currentWidget(), server);
        };
        selectInstance(page, "Alpha");
        for (int pass = 0; pass < 3; ++pass) {
            // 切换实例会恢复它自己的 Java 选项，模拟用户在最终确认前重新选定测试用的 JDK。
            if (pass == 2) page.findChild<QComboBox *>("javaSelector")->setEditText(javaHome());
            openServers();
            QVERIFY(join->isEnabled());
            address->setText("test.example:1234");
            if (pass == 0) {
                auto *versions = page.findChild<QComboBox *>("versionSelector");
                versions->setCurrentIndex(versions->findData("Beta"));
            }
            if (pass == 1) page.findChild<QComboBox *>("onlineAccountSelector")->setCurrentIndex(1);
            join->click();
            if (pass < 2) {
                QVERIFY(started.isEmpty());
                QCOMPARE(sessions.activeCount(), 0);
                QVERIFY(page.findChild<QLabel *>("launchError")->text().contains("重新加入"));
            }
        }
        QCOMPARE(sessions.activeCount(), 1);
        QVERIFY(!page.findChild<JavaRuntimeDialog *>());
        QTRY_VERIFY_WITH_TIMEOUT(logText(page).contains("Beta:server=test.example:1234"), 8000);
        QVERIFY(logText(page).contains("Beta:READY SecondUser"));
        QCOMPARE(started.size(), 1);
        sessions.stopAll();
        QTRY_COMPARE_WITH_TIMEOUT(sessions.activeCount(), 0, 8000);
    }

#ifdef Q_OS_LINUX
    void replacedDuringManifest() {
        const auto first = independent("Pending");
        QVERIFY(write(first.config, "{}"));
        downloads->delay = 80;
        const QString manifest = "https://piston-meta.mojang.com/mc/game/version_manifest_v2.json";
        const QJsonObject version{{"id", "base"}, {"type", "release"}, {"url", "https://fixture.test/meta"},
                                  {"sha1", sha1(metadata)}, {"releaseTime", "2026-01-01T00:00:00Z"}};
        downloads->responses[manifest] = json({{"versions", QJsonArray{version}}});
        RunSessionManager sessions(*context, *downloads);
        QSignalSpy started(&sessions, &RunSessionManager::gameStarted);
        const auto id = sessions.start(*game, first, alpha);
        QVERIFY(id);
        auto *entry = sessions.find(*id);
        QCOMPARE(entry->phase(), Phase::Resolving);
        const auto path = first.directory.absolutePath();
        QVERIFY(QDir().rename(path, path + "-old"));
        QVERIFY(write(first.config, "{}"));
        QTRY_VERIFY_WITH_TIMEOUT(!entry->active(), 6000);
        QVERIFY(entry->error().contains("目录已改变"));
        QVERIFY(started.isEmpty() && !sessions.isInstalling());
        QCOMPARE(downloads->requests, QStringList{manifest});
        QVERIFY(!QFileInfo::exists(path + "-old/zml/cloud-sync.lock"));
        QVERIFY(RunSessionManager::reserve(game->dotMinecraftDirectory, first.directory));
    }
#endif

    void sharedInstall_data() {
        QTest::addColumn<QString>("scenario");
        for (const auto *item : {"success", "cancel-installer", "cancel-waiter", "first-download-fails"})
            QTest::newRow(item) << QString(item);
    }

    void sharedInstall() {
        QFETCH(QString, scenario);
        const auto a = independent("Solo-A");
        const auto b = independent("Solo-B");
        QVERIFY(write(a.config, "{}") && write(b.config, "{}"));
        downloads->delay = 80;
        downloads->failures = scenario == "first-download-fails" ? 1 : 0;
        const QString manifest = "https://piston-meta.mojang.com/mc/game/version_manifest_v2.json";
        const QJsonObject version{{"id", "base"}, {"type", "release"}, {"url", "https://fixture.test/meta"},
                                  {"sha1", sha1(metadata)}, {"releaseTime", "2026-01-01T00:00:00Z"}};
        downloads->responses[manifest] = json({{"versions", QJsonArray{version}}});
        downloads->responses["https://fixture.test/meta"] = metadata;
        downloads->responses["https://fixture.test/client"] = jar;
        downloads->responses["https://fixture.test/index"] = index;
        RunSessionManager sessions(*context, *downloads);
        QSignalSpy started(&sessions, &RunSessionManager::gameStarted);
        QSignalSpy finished(&sessions, &RunSessionManager::sessionFinished);
        QSignalSpy tasks(&sessions, &RunSessionManager::taskAdded);
        const auto first = sessions.start(*game, a, alpha);
        const auto second = sessions.start(*game, b, beta);
        QVERIFY(first && second);
        auto *one = sessions.find(*first);
        auto *two = sessions.find(*second);
        QCOMPARE(two->phase(), Phase::Queued);
        QVERIFY(!sessions.start(*game, b, beta));
        QTRY_VERIFY_WITH_TIMEOUT(downloads->requests.contains("https://fixture.test/client") || !one->active(), 6000);
        QVERIFY2(one->active(), qPrintable(one->error()));
        if (scenario == "cancel-installer") {
            sessions.stop(*first);
            QVERIFY(sessions.isInstalling());
        }
        if (scenario == "cancel-waiter") sessions.stop(*second);
        const int count = scenario == "success" ? 2 : 1;
        QTRY_VERIFY_WITH_TIMEOUT(started.count() == count || sessions.activeCount() == 0, 12000);
        QVERIFY2(started.count() == count, qPrintable(one->error() + " / " + two->error()));
        QVERIFY(!tasks.isEmpty());
        QVERIFY(!sessions.isInstalling());
        QCOMPARE(downloads->requests.count(manifest), 1);
        QCOMPARE(downloads->requests.count("https://fixture.test/client"), scenario == "first-download-fails" ? 2 : 1);
        QCOMPARE(sessions.activeCount(), count);
        if (scenario == "cancel-installer") QVERIFY(one->stopped() && two->active());
        if (scenario == "cancel-waiter") QVERIFY(two->stopped() && one->active());
        if (scenario == "first-download-fails") QVERIFY(!one->error().isEmpty() && two->active());
        QVERIFY(write(a.directory.filePath("exit"), "0"));
        QVERIFY(write(b.directory.filePath("exit"), "0"));
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 2, 10000);
        QCOMPARE(sessions.activeCount(), 0);
        if (one->processId()) QCOMPARE(one->exitCode(), 0);
        if (two->processId()) QCOMPARE(two->exitCode(), 0);
        QVERIFY(RunSessionManager::reserve(game->dotMinecraftDirectory, a.directory));
        QVERIFY(RunSessionManager::reserve(game->dotMinecraftDirectory, b.directory));
    }

    void javaAndIdentityContinuations() {
        const auto other = instance("Beta", *game);
        auto first = instance("Alpha", *game);
        first.selectedJvm.clear();
        context->jvmList.clear();
        RunSessionManager sessions(*context, *downloads);
        QSignalSpy java(&sessions, &RunSessionManager::javaRequired);
        QSignalSpy refresh(&sessions, &RunSessionManager::refreshRequired);
        QSignalSpy started(&sessions, &RunSessionManager::gameStarted);
        auto a = sessions.start(*game, first, alpha);
        QVERIFY(a);
        QCOMPARE(java.size(), 1);
        QCOMPARE(sessions.find(*a)->phase(), Phase::InstallingJava);
        auto b = sessions.start(*game, other, beta);
        QVERIFY(b);
        QTRY_COMPARE_WITH_TIMEOUT(started.count(), 1, 5000);
        QCOMPARE(started.first().at(1).toUuid(), *b);
        QVERIFY(!InstanceModLock::acquire(first.directory));
        sessions.stop(*a);
        QVERIFY(!sessions.isActive(first.directory));
        const auto stale = *a;
        a = sessions.start(*game, first, alpha);
        QVERIFY(a && *a != stale);
        QCOMPARE(java.size(), 2);
        sessions.resumeAfterJava(stale);
        QCOMPARE(sessions.find(*a)->phase(), Phase::InstallingJava);
        context->jvmList = JvmScanner::scan({javaHome()});
        QLockFile writer(game->dotMinecraftDirectory.filePath("zml/install.lock"));
        QVERIFY(writer.tryLock(0));
        sessions.resumeAfterJava(*a);
        QCOMPARE(sessions.find(*a)->phase(), Phase::Queued);
        writer.unlock();
        QTRY_COMPARE_WITH_TIMEOUT(started.count(), 2, 7000);
        sessions.stop(*a);
        QTRY_VERIFY_WITH_TIMEOUT(!sessions.isActive(first.directory), 7000);
        auto expired = alpha;
        expired.invalidateSession();
        first.selectedOnlineAccount = alpha.uuid.toString(QUuid::Id128);
        QVERIFY(!sessions.start(*game, first, beta));
        QVERIFY(!sessions.start(*game, first, OfflineProfile{}));
        a = sessions.start(*game, first, expired);
        QVERIFY(a);
        QCOMPARE(refresh.size(), 1);
        QCOMPARE(refresh.first().at(1).toUuid(), alpha.uuid);
        sessions.resumeAfterRefresh(*a, beta);
        QVERIFY(!sessions.isActive(first.directory));
        QVERIFY(!sessions.find(*a)->error().isEmpty());
        QCOMPARE(started.size(), 2);
        first.quickPlayMultiplayer = "local.example:1234";
        const auto original = sessions.start(*game, first, expired);
        QVERIFY(original);
        first.quickPlayMultiplayer = "changed.example";
        first.directory = other.directory;
        game->launchMode = "jni";
        QByteArray log;
        connect(&sessions.find(*original)->controller(), &OfflineLaunchController::sendLog, &sessions,
                [&](const QByteArray &chunk) { log += chunk; });
        sessions.resumeAfterRefresh(*a, beta);
        sessions.resumeAfterRefresh(*original, alpha);
        QTRY_VERIFY_WITH_TIMEOUT(log.contains("Alpha:server=local.example:1234"), 6000);
        QVERIFY(!log.contains("changed.example") && !log.contains("SecondUser"));
        QCOMPARE(sessions.find(*original)->mode(), "process");
        QCOMPARE(sessions.activeCount(), 2);
        sessions.stopAll();
        QTRY_COMPARE_WITH_TIMEOUT(sessions.activeCount(), 0, 8000);
    }

    void expiresWhilePreparing() {
        MicrosoftOnlineProfile shortSession;
        authenticate(shortSession, alpha.username, alpha.uuid, 62);
        const auto first = instance("Alpha", *game);
        RunSessionManager sessions(*context, *downloads);
        QSignalSpy refresh(&sessions, &RunSessionManager::refreshRequired);
        QSignalSpy started(&sessions, &RunSessionManager::gameStarted);
        QSignalSpy exited(&sessions, &RunSessionManager::gameExited);
        const auto a = sessions.start(*game, first, shortSession);
        QVERIFY(a);
        QCOMPARE(sessions.find(*a)->phase(), Phase::Preparing);
        // 完成信号在 GUI 线程消费。模拟校验返回时登录刚好进入 60 秒刷新窗口。
        QTest::qSleep(2150);
        QTRY_COMPARE(refresh.size(), 1);
        QCOMPARE(refresh.first().at(0).toUuid(), *a);
        QCOMPARE(refresh.first().at(1).toUuid(), alpha.uuid);
        QVERIFY(started.isEmpty() && exited.isEmpty());
        const auto b = sessions.start(*game, instance("Beta", *game), beta);
        QVERIFY(b);
        QTRY_COMPARE_WITH_TIMEOUT(started.count(), 1, 7000);
        QCOMPARE(started.first().at(1).toUuid(), *b);
        QLockFile writer(game->dotMinecraftDirectory.filePath("zml/install.lock"));
        QVERIFY(writer.tryLock(0));
        sessions.resumeAfterRefresh(*a, alpha);
        sessions.resumeAfterRefresh(*a, beta);
        QCOMPARE(sessions.find(*a)->phase(), Phase::Queued);
        writer.unlock();
        QTRY_COMPARE_WITH_TIMEOUT(started.count(), 2, 7000);
        QVERIFY(write(first.directory.filePath("exit"), "0"));
        QTRY_COMPARE_WITH_TIMEOUT(exited.size(), 1, 6000);
        QCOMPARE(exited.first().at(2).toInt(), 0);
        QCOMPARE(refresh.size(), 1);
        sessions.stopAll();
        QTRY_COMPARE_WITH_TIMEOUT(sessions.activeCount(), 0, 8000);
    }

#ifdef Q_OS_LINUX
    void accountKeychain_data() {
        QTest::addColumn<bool>("cli");
        QTest::newRow("gui") << false;
        if (qEnvironmentVariable("ZML_ACCOUNT_KEYCHAIN") == "isolated")
            QTest::newRow("cli") << true;
    }

    void accountKeychain() {
        QFETCH(bool, cli);
        if (cli) return checkCli();
        const bool isolated = qEnvironmentVariable("ZML_ACCOUNT_KEYCHAIN") == "isolated";
        if (isolated) QVERIFY(QFileInfo::exists(QDir::home().filePath("zml-test-home")));
        TestHttpServer service;
        QVERIFY(service.listen(QHostAddress::LocalHost));
        mockService(service, alpha.username, alpha.uuid, 3600, 500);
        context->OnlineProfiles.first().invalidateSession();
        HomePage page(*context, *downloads);
        page.resize(1100, 740);
        page.show();
        auto *auth = page.findChild<MinecraftAuthSession *>();
        auth->setEndpoints(endpoints(service));
        auto &sessions = page.runSessions();
        QSignalSpy started(&sessions, &RunSessionManager::gameStarted);
        const auto first = instance("Alpha", *game);
        const auto second = instance("Beta", *game);
        selectInstance(page, "Alpha");
        page.findChild<QPushButton *>("launchGame")->click();
        auto *a = sessions.find(first.directory);
        QVERIFY(a && a->phase() == Phase::Refreshing && auth->isBusy());
        QVERIFY(!sessions.start(*game, first, alpha));
        if (isolated) {
            // 同账号的后一个会话必须等钥匙串提交成功，再复用前一个会话刷新的资料。
            const auto c = sessions.start(*game, instance("Gamma", *game), context->OnlineProfiles.first());
            QVERIFY(c && sessions.find(*c)->phase() == Phase::Refreshing);
        }
        selectInstance(page, "Beta", 1);
        QVERIFY(page.findChild<QPushButton *>("launchGame")->isEnabled());
        page.findChild<QPushButton *>("launchGame")->click();
        auto *b = sessions.find(second.directory);
        QVERIFY(b);
        QTRY_VERIFY_WITH_TIMEOUT(b->processId(), 8000);
        QTRY_VERIFY_WITH_TIMEOUT(a->processId() || !a->active(), 10000);
        QCOMPARE(page.findChild<QComboBox *>("onlineAccountSelector")->currentData().toString(),
                 beta.uuid.toString(QUuid::Id128));
        QCOMPARE(page.findChild<QComboBox *>("runSessionSelector")->currentData().toUuid(), b->id());
        QTRY_VERIFY(logText(page).contains("Beta:READY SecondUser"));
        QVERIFY(!logText(page).contains("FirstUser"));
        auto *views = page.findChild<RunSessionsWidget *>();
        QVERIFY(views);
        const auto online = read(context->launcherProfileDir.filePath("onlineProfiles.json"));
        QVERIFY(!online.contains("fixture-token") && !online.contains("rotated-test"));
        if (isolated) {
            QTRY_COMPARE_WITH_TIMEOUT(started.count(), 3, 9000);
            QTRY_VERIFY(views->recentText(a).contains("Alpha:READY FirstUser"));
            QVERIFY(context->OnlineProfiles.first().launchAccount());
            QCOMPARE(context->OnlineProfiles.first().refreshToken, QString("rotated-test"));
            QVERIFY(!online.isEmpty());
        } else {
            QCOMPARE(started.count(), 1);
            QVERIFY2(a->error().contains("钥匙串"), qPrintable(a->error()));
            QVERIFY(!context->OnlineProfiles.first().launchAccount());
            QVERIFY(views->recentText(a).isEmpty());
        }
        QCOMPARE(std::count_if(service.requests.cbegin(), service.requests.cend(),
                               [](const auto &request) { return request.path == "/token"; }), 1);
        sessions.stopAll();
        QTRY_COMPARE_WITH_TIMEOUT(sessions.activeCount(), 0, 8000);
    }

private:
    void checkCli() {
        TestHttpServer service;
        QVERIFY(service.listen(QHostAddress::LocalHost));
        mockService(service, beta.username, beta.uuid);
        const auto root = game->dotMinecraftDirectory.absolutePath();
        context->settings.defaultDirectory = root;
        context->settings.defaultAccount = alpha.uuid.toString(QUuid::Id128);
        context->settings.preferredJava = javaHome();
        QVERIFY(context->saveLauncherSettings(context->settings));
        QVERIFY(context->saveGameDirectories());
        auto target = instance("Beta", *game);
        target.selectedJvm.clear();
        target.selectedOnlineAccount = beta.uuid.toString(QUuid::Id128);
        target.useGraalVM = true;
        QVERIFY(target.saveConfig());
        const auto before = read(target.config);
        QVERIFY(write(target.directory.filePath("exit"), "23"));
        context->OnlineProfiles[0].refreshToken = "first-refresh";
        context->OnlineProfiles[1].refreshToken = "second-refresh";
        std::optional<bool> saved;
        context->saveOnlineProfiles([&](bool ok, const QString &) { saved = ok; });
        QTRY_VERIFY(saved.has_value());
        QVERIFY(*saved);

        QProcess child;
        auto env = QProcessEnvironment::systemEnvironment();
        env.insert("XDG_CONFIG_HOME", room->path());
        env.insert("ZML_TEST_AUTH_PORT", QString::number(service.serverPort()));
        env.remove("DISPLAY");
        env.remove("WAYLAND_DISPLAY");
        child.setProcessEnvironment(env);
        auto run = [&](QStringList args, int expected) {
            child.start(QCoreApplication::applicationFilePath(), QStringList{"--launch"} + args);
            QVERIFY(child.waitForStarted());
            const auto hostPid = child.processId();
            QTRY_COMPARE_WITH_TIMEOUT(child.state(), QProcess::NotRunning, 12000);
            const auto output = child.readAllStandardOutput();
            const auto diagnostics = child.readAllStandardError();
            for (const auto *secret : {"fixture-token-", "rotated-test", "first-refresh", "second-refresh"})
                QVERIFY(!output.contains(secret) && !diagnostics.contains(secret));
            QCOMPARE(child.exitStatus(), QProcess::NormalExit);
            QVERIFY2(child.exitCode() == expected, diagnostics.constData());
            if (args == QStringList{"--help"}) QVERIFY(output.contains("zml --launch --instance"));
            if (expected == 23) {
                QVERIFY(output.contains("Beta:READY SecondUser"));
                QVERIFY(output.contains("Beta:JVM=" + QByteArray::number(hostPid) + "@"));
                QVERIFY(output.contains("secret=[redacted]"));
            } else if (expected != 0) QVERIFY(!output.contains(":READY"));
        };
        run({"--help"}, 0);
        run({"--instance", "Beta", "--accessToken", "first-refresh"}, 2);
        run({"--instance", "Beta", "--instance", "Alpha"}, 2);
        run({"--instance", "missing"}, 1);
        run({"--instance", "Beta", "--root", room->path()}, 1);
        QVERIFY(service.requests.isEmpty());
        run({"--instance", "Beta"}, 23);
        QCOMPARE(service.requests.size(), 6);
        QVERIFY(service.requests.first().body.contains("refresh_token=second-refresh"));
        QCOMPARE(read(target.config), before);
        const auto online = read(context->launcherProfileDir.filePath("onlineProfiles.json"));
        QVERIFY(!online.contains("fixture-token-") && !online.contains("rotated-test"));
        QVERIFY(context->reloadOnlineProfiles());
        std::optional<bool> loaded;
        context->whenOnlineProfilesReady([&](bool ok, const QString &) { loaded = ok; });
        QTRY_VERIFY(loaded.has_value());
        QVERIFY(*loaded);
        QCOMPARE(context->OnlineProfiles.at(0).refreshToken, QString("first-refresh"));
        QCOMPARE(context->OnlineProfiles.at(1).refreshToken, QString("rotated-test"));
        service.requests.clear();
        mockService(service, alpha.username, alpha.uuid);
        run({"--root", root, "--instance", "Beta"}, 1);
        QVERIFY(!service.requests.isEmpty());
        QVERIFY(service.requests.first().body.contains("refresh_token=rotated-test"));
        target.selectedOnlineAccount = QUuid::createUuid().toString(QUuid::Id128);
        QVERIFY(target.saveConfig());
        service.requests.clear();
        run({"--instance", "Beta"}, 1);
        QVERIFY(service.requests.isEmpty());
        target.selectedOnlineAccount.clear();
        QVERIFY(target.saveConfig());
        QVERIFY(write(target.directory.filePath("exit"), "0"));
        run({"--root", root, "--instance", "Beta"}, 0);
        QVERIFY(!service.requests.isEmpty());
        QVERIFY(service.requests.first().body.contains("refresh_token=first-refresh"));
        context->settings.defaultAccount.clear();
        QVERIFY(context->saveLauncherSettings(context->settings));
        service.requests.clear();
        run({"--instance", "Beta"}, 1);
        QVERIFY(service.requests.isEmpty()); // 多账号且没有选择，不能猜测。

        target.selectedOnlineAccount = alpha.uuid.toString(QUuid::Id128);
        QVERIFY(target.saveConfig());
        QVERIFY(QFile::remove(target.directory.filePath("exit")));
        child.start(QCoreApplication::applicationFilePath(), {"--launch", "--instance", "Beta"});
        QByteArray log;
        QTRY_VERIFY_WITH_TIMEOUT((log += child.readAllStandardOutput()).contains("Beta:READY FirstUser"), 8000);
        child.terminate();
        QTRY_COMPARE_WITH_TIMEOUT(child.state(), QProcess::NotRunning, 6000);
        QCOMPARE(child.exitStatus(), QProcess::NormalExit);
        QCOMPARE(child.exitCode(), 143);
        QVERIFY(RunSessionManager::reserve(game->dotMinecraftDirectory, target.directory));

        // 模拟认证过程中另一个进程删除账号。旧快照不能重新写回，也不能启动。
        const auto path = context->launcherProfileDir.filePath("onlineProfiles.json");
        const auto respond = service.respond;
        service.respond = [respond, path](const ApiRequest &request) {
            if (request.path == "/profile") write(path, "[]");
            return respond(request);
        };
        QVERIFY(write(target.directory.filePath("exit"), "0"));
        run({"--instance", "Beta"}, 1);
        QCOMPARE(read(path), QByteArray("[]"));
    }

private slots:
#endif

    void cancelPromptsAndCloseWindow() {
        HomePage page(*context, *downloads);
        page.resize(1100, 740);
        page.show();
        auto &sessions = page.runSessions();
        QSignalSpy started(&sessions, &RunSessionManager::gameStarted);
        QSignalSpy exited(&sessions, &RunSessionManager::gameExited);
        auto a = instance("Alpha", *game);
        auto c = instance("Gamma", *game);
        a.selectedJvm.clear();
        c.selectedJvm.clear();
        const auto first = sessions.start(*game, a, alpha);
        const auto third = sessions.start(*game, c, beta);
        QVERIFY(first && third);
        QTRY_COMPARE(sessions.find(*third)->phase(), Phase::InstallingJava);
        auto dialogs = page.findChildren<JavaRuntimeDialog *>();
        QCOMPARE(dialogs.size(), 1);
        QVERIFY(dialogs.first()->windowTitle().contains("Alpha") && !dialogs.first()->isModal());
        selectInstance(page, "Beta", 1, "jni");
        page.findChild<QPushButton *>("launchGame")->click();
        QTRY_COMPARE_WITH_TIMEOUT(started.count(), 1, 8000);
        sessions.stop(*first);
        QTRY_VERIFY(page.findChild<JavaRuntimeDialog *>() &&
                    page.findChild<JavaRuntimeDialog *>()->windowTitle().contains("Gamma"));
        QVERIFY(sessions.find(*third)->active());
        QTest::mouseClick(page.findChild<JavaRuntimeDialog *>()->findChild<QPushButton *>("cancelRuntimeInstall"),
                          Qt::LeftButton);
        QTRY_COMPARE(sessions.activeCount(), 1);
        QVERIFY(exited.isEmpty());
        QVERIFY(downloads->requests.isEmpty());
        selectInstance(page, "Alpha", 0);
        page.findChild<QPushButton *>("launchGame")->click();
        QTRY_COMPARE_WITH_TIMEOUT(started.count(), 2, 8000);
        QVERIFY(!page.close());
        answer(page, "confirmCloseSessions", QMessageBox::Cancel);
        QCOMPARE(sessions.activeCount(), 2);
        QVERIFY(page.isVisible());
        QVERIFY(!page.close());
        answer(page, "confirmCloseSessions", QMessageBox::Yes);
        QTRY_VERIFY_WITH_TIMEOUT(!page.isVisible(), 9000);
        QCOMPARE(sessions.activeCount(), 0);
        QCOMPARE(exited.count(), 2);
        QVERIFY(exited.first().at(3).toBool() && exited.last().at(3).toBool());
    }

    void retryAndCloseFromOtherPage() {
        TabManager navigation;
        auto *page = new HomePage(*context, *downloads);
        navigation.createTab("首页", page);
        auto *other = new QWidget;
        navigation.createTab("下载中心", other);
        MainWindow window(navigation);
        window.resize(960, 650);
        window.show();
        auto &sessions = page->runSessions();
        QSignalSpy started(&sessions, &RunSessionManager::gameStarted);
        QSignalSpy exited(&sessions, &RunSessionManager::gameExited);
        auto *launch = page->findChild<QPushButton *>("launchGame");
        auto *java = page->findChild<QComboBox *>("javaSelector");
        const auto first = instance("Alpha", *game);
        selectInstance(*page, "Alpha");
        java->setEditText(room->filePath("missing-jdk"));
        QTest::mouseClick(launch, Qt::LeftButton);
        auto *entry = sessions.find(first.directory);
        QVERIFY(entry);
        QTRY_VERIFY_WITH_TIMEOUT(!entry->active(), 5000);
        QVERIFY(entry->error().contains("Java"));
        QVERIFY(page->findChild<QLabel *>("launchError")->isVisible());
        QVERIFY(started.isEmpty() && exited.isEmpty() && launch->isEnabled());
        const auto failed = entry->id();
        java->setEditText(javaHome());
        QTest::mouseClick(launch, Qt::LeftButton);
        QTRY_VERIFY_WITH_TIMEOUT(logText(*page).contains("Alpha:READY"), 7000);
        QVERIFY(entry->id() != failed && entry->error().isEmpty());
        QVERIFY(!page->findChild<QLabel *>("launchError")->isVisible());
        navigation.selectTab(other);
        QTRY_VERIFY(other->isVisible() && !page->isVisible());
        auto *bar = window.findChild<QWidget *>("launcherBar");
        QVERIFY(bar);
        QToolButton *close = nullptr;
        for (auto *button : bar->findChildren<QToolButton *>())
            if (button->toolTip() == "关闭") close = button;
        QVERIFY(close);
        QTest::mouseClick(close, Qt::LeftButton);
        answer(window, "confirmCloseSessions", QMessageBox::Cancel);
        QVERIFY(window.isVisible() && entry->active());
        QTest::mouseClick(close, Qt::LeftButton);
        answer(window, "confirmCloseSessions", QMessageBox::Yes);
        QTRY_VERIFY_WITH_TIMEOUT(!window.isVisible(), 8000);
        QCOMPARE(started.size(), 1);
        QCOMPARE(exited.size(), 1);
        QVERIFY(!entry->active() && entry->stopped());
        QVERIFY(RunSessionManager::reserve(game->dotMinecraftDirectory, first.directory));
    }

    void synchronousStopAndBoundedHistory() {
        RunSessionManager sessions(*context, *downloads);
        QSignalSpy started(&sessions, &RunSessionManager::gameStarted);
        QSignalSpy exited(&sessions, &RunSessionManager::gameExited);
        QSignalSpy finished(&sessions, &RunSessionManager::sessionFinished);
        const auto first = instance("Alpha", *game);
        const auto stopBeforeSpawn = connect(&sessions, &RunSessionManager::sessionChanged, &sessions,
                [&](RunSession *entry) {
            if (entry->phase() == Phase::Running && !entry->processId()) sessions.stop(entry->id());
        });
        auto id = sessions.start(*game, first, alpha);
        QVERIFY(id);
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 5000);
        QCOMPARE(sessions.activeCount(), 0);
        QVERIFY(started.isEmpty() && exited.isEmpty());
        disconnect(stopBeforeSpawn);
        id = sessions.start(*game, first, alpha);
        QVERIFY(id);
        QTRY_COMPARE_WITH_TIMEOUT(started.count(), 1, 6000);
        const auto root = game->dotMinecraftDirectory;
        for (int n = 0; n < 9; ++n) {
            auto failed = independent(QString("cancelled-%1").arg(n));
            QVERIFY(write(failed.config, "{}"));
            QLockFile lock(root.filePath("zml/install.lock"));
            QVERIFY(lock.tryLock(0));
            const auto waiting = sessions.start(*game, failed, beta);
            QVERIFY(waiting);
            sessions.forget(*waiting);
            QVERIFY(sessions.find(*waiting));
            sessions.stop(*waiting);
            sessions.stop(*waiting);
        }
        QCOMPARE(sessions.activeCount(), 1);
        QCOMPARE(sessions.sessions().size(), 7);
        QCOMPARE(finished.count(), 10);
        QVERIFY(sessions.find(*id)->active());
        QVERIFY(exited.isEmpty());
        sessions.stop(*id);
        QTRY_COMPARE_WITH_TIMEOUT(exited.count(), 1, 7000);
        QCOMPARE(sessions.sessions().size(), 6);
    }

};

int main(int argc, char **argv) {
    if (JniProcessGameRunner::isHost(argc, argv)) return JniProcessGameRunner::runHost(argc, argv);
    if (NativeImageGameRunner::isHost(argc, argv)) return NativeImageGameRunner::runHost(argc, argv);
    QTemporaryDir home;
    if (!home.isValid()) return 2;
    const bool privateService = qEnvironmentVariable("ZML_ACCOUNT_KEYCHAIN") == "isolated" &&
        QFileInfo::exists(QDir::home().filePath("zml-test-home")) &&
        qEnvironmentVariable("XDG_RUNTIME_DIR") == QDir::homePath();
    if (JniHostCli::requested(argc, argv)) {
        const auto port = qEnvironmentVariable("ZML_TEST_AUTH_PORT").toUShort();
        if (!privateService || !port) return 2;
        QCoreApplication app(argc, argv);
        QNetworkProxy::setApplicationProxy(QNetworkProxy::NoProxy);
        Downloads downloads;
        MinecraftAuthSession auth;
        const auto base = QString("http://127.0.0.1:%1").arg(port);
        auth.setEndpoints({QUrl(base + "/token"), QUrl(base + "/xbl"), QUrl(base + "/xsts"),
                           QUrl(base + "/login"), QUrl(base + "/entitlements"), QUrl(base + "/profile")});
        return JniHostCli::run(app, downloads, auth);
    }
    if (!privateService) {
        qunsetenv("ZML_ACCOUNT_KEYCHAIN");
        qputenv("HOME", home.path().toUtf8());
        qputenv("XDG_CONFIG_HOME", home.path().toUtf8());
        qputenv("XDG_DATA_HOME", home.path().toUtf8());
        qputenv("XDG_CACHE_HOME", home.path().toUtf8());
        qputenv("XDG_RUNTIME_DIR", home.path().toUtf8());
        qputenv("TMPDIR", home.path().toUtf8());
        qputenv("DBUS_SESSION_BUS_ADDRESS", "unix:path=" + home.filePath("private-no-bus").toUtf8());
    }
    QApplication app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
    QNetworkProxy::setApplicationProxy(QNetworkProxy::NoProxy);
    RunSessionTest test;
    return QTest::qExec(&test, argc, argv);
}
#include "RunSessionTest.moc"
