#include "../FixtureAccount.hpp"
#include "AppContext/AppContext.hpp"
#include "Download/AriaManager.hpp"
#include "Download/AriaInstaller.hpp"
#include "GameRunner/JvmGameRunner.hpp"
#include "InstallVersion/GameInstaller.hpp"

#include <QCryptographicHash>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTimer>
#include <QThreadPool>
#include <QtTest>
#include <archive.h>
#include <archive_entry.h>

AppContext::AppContext() {}

namespace {
bool write(const QString &path, const QByteArray &bytes) {
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) return false;
    QFile output(path);
    return output.open(QIODevice::WriteOnly) && output.write(bytes) == bytes.size();
}
QByteArray read(const QString &path) {
    QFile input(path);
    if (!input.open(QIODevice::ReadOnly)) return {};
    return input.readAll();
}
QString sha1(const QByteArray &bytes) {
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha1).toHex());
}
QJsonObject descriptor(const QByteArray &bytes, const QString &url, const QString &path = {}) {
    QJsonObject result{{"sha1", sha1(bytes)}, {"size", bytes.size()}, {"url", url}};
    if (!path.isEmpty()) result.insert("path", path);
    return result;
}
QByteArray zip(const QString &name, const QByteArray &body) {
    QByteArray bytes(8192, Qt::Uninitialized);
    size_t size = 0;
    auto *writer = archive_write_new();
    archive_write_set_format_zip(writer);
    bool ok = archive_write_open_memory(writer, bytes.data(), bytes.size(), &size) == ARCHIVE_OK;
    auto *entry = archive_entry_new();
    archive_entry_set_pathname_utf8(entry, name.toUtf8().constData());
    archive_entry_set_filetype(entry, AE_IFREG);
    archive_entry_set_perm(entry, 0644);
    archive_entry_set_size(entry, body.size());
    ok &= archive_write_header(writer, entry) == ARCHIVE_OK;
    ok &= archive_write_data(writer, body.constData(), body.size()) == body.size();
    archive_entry_free(entry);
    ok &= archive_write_close(writer) == ARCHIVE_OK;
    archive_write_free(writer);
    return ok ? bytes.first(size) : QByteArray{};
}
QByteArray zipEntries(const QList<QPair<QString, QByteArray>> &entries) {
    QByteArray bytes(4 * 1024 * 1024, Qt::Uninitialized);
    size_t size = 0;
    auto *writer = archive_write_new();
    archive_write_set_format_zip(writer);
    bool ok = archive_write_open_memory(writer, bytes.data(), bytes.size(), &size) == ARCHIVE_OK;
    for (const auto &file : entries) {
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

class MemoryDownloads final : public DownloadManager {
public:
    struct Response {
        QByteArray body;
        DownloadTask::State state = DownloadTask::State::Complete;
        int delay = 0;
        bool missingFile = false;
        bool nullTask = false;
        bool onRefresh = false;
    };
    struct Request { DownloadTaskPtr task; Response response; };
    QHash<QString, Response> responses;
    QList<Request> requests;
    int peak = 0;
    int refreshes = 0;

    DownloadTaskPtr download(QStringList urls, QString directory, QString fileName) override {
        auto task = DownloadTaskPtr::create(urls, directory, fileName);
        Response response;
        if (responses.contains(urls.first())) response = responses.value(urls.first());
        else response.state = DownloadTask::State::Failed;
        requests.append({task, response});
        const int index = requests.size() - 1;
        if (response.nullTask) return {};
        updateTask(task, DownloadTask::State::Active, 0, response.body.size());
        int active = 0;
        for (const auto &request : requests)
            if (request.task->state() == DownloadTask::State::Active) ++active;
        peak = std::max(peak, active);
        if (!response.onRefresh) {
            if (response.delay > 0) QTimer::singleShot(response.delay, this, [this, index] { complete(index); });
            else complete(index);
        }
        return task;
    }
    void refreshTask(const DownloadTaskPtr &task) override {
        ++refreshes;
        for (int i = 0; i < requests.size(); ++i)
            if (requests[i].task == task && requests[i].response.onRefresh) {
                requests[i].response.onRefresh = false;
                complete(i);
                return;
            }
    }
    void complete(int index) {
        const auto request = requests.at(index);
        if (request.response.state == DownloadTask::State::Complete && !request.response.missingFile)
            if (!write(QDir(request.task->directory()).filePath(request.task->fileName()), request.response.body))
                qFatal("Cannot write fixture download");
        updateTask(request.task, request.response.state, request.response.body.size(), request.response.body.size(), "fixture failure");
    }
};

class InstallTest : public QObject {
    Q_OBJECT
    AppContext context;
    std::unique_ptr<QTemporaryDir> temporary;
    std::unique_ptr<DotMinecraft> minecraft;
    std::unique_ptr<MemoryDownloads> manager;
    std::unique_ptr<GameInstaller> installer;
    QJsonObject metadata;
    QByteArray client, library, natives, asset, index, logConfig;
    VanillaVersion source;
    const QString targetName = QStringLiteral("custom name");
    QString targetDirectory() const { return minecraft->dotMinecraftDirectory.filePath("versions/" + targetName); }
    QString jsonPath() const { return targetDirectory() + '/' + targetName + ".json"; }
    QString libraryPath() const { return minecraft->dotMinecraftDirectory.filePath("libraries/test/core/1/core-1.jar"); }
    QString assetUrl(const QByteArray &bytes) const {
        const auto hash = sha1(bytes);
        return "https://resources.download.minecraft.net/" + hash.left(2) + '/' + hash;
    }
    void updateSource() {
        const auto body = QJsonDocument(metadata).toJson();
        manager->responses["https://example.test/version.json"].body = body;
        source.sha1 = sha1(body);
    }
    Version installed() {
        Version result(context);
        result.directory = QDir(targetDirectory());
        const auto loaded = result.loadJson();
        if (!loaded) qFatal("Cannot load installed fixture: %s", qPrintable(loaded.error().message));
        return result;
    }
    LaunchContext launchContext() {
        LaunchContext result;
        result.minecraftDirectory = minecraft->dotMinecraftDirectory;
        result.gameDirectory = QDir(targetDirectory());
        result.javaHome = QStringLiteral(ZML_INSTALL_JAVA);
        result.account = FixtureAccount::make("Steve");
        return result;
    }
private slots:
    void init() {
        installer.reset();
        manager.reset();
        minecraft.reset();
        temporary = std::make_unique<QTemporaryDir>();
        QVERIFY(temporary->isValid());
        minecraft = std::make_unique<DotMinecraft>(context);
        minecraft->dotMinecraftDirectory = QDir(temporary->filePath("minecraft 中文"));
        manager = std::make_unique<MemoryDownloads>();
        installer = std::make_unique<GameInstaller>(*manager, nullptr, false);
        client = read(QStringLiteral(ZML_INSTALL_JAR));
        QVERIFY(!client.isEmpty());
        library = zip("library.txt", "library");
        natives = zip("native.txt", "native");
        QVERIFY(!library.isEmpty());
        QVERIFY(!natives.isEmpty());
        asset = "asset";
        const auto hash = sha1(asset);
        index = QJsonDocument(QJsonObject{{"objects", QJsonObject{
            {"minecraft/a.txt", QJsonObject{{"hash", hash}, {"size", asset.size()}}},
            {"minecraft/b.txt", QJsonObject{{"hash", hash}, {"size", asset.size()}}}}}}).toJson();
        logConfig = "<Configuration/>";
        auto assets = descriptor(index, "https://example.test/assets.json");
        assets.insert("id", "test-assets");
        auto logging = descriptor(logConfig, "https://example.test/client.xml");
        logging.insert("id", "client.xml");
        auto native = descriptor(natives, "https://example.test/native.jar", "test/native.jar");
        metadata = {{"id", "fixture-source"}, {"mainClass", "InstallFixture"},
            {"downloads", QJsonObject{{"client", descriptor(client, "https://example.test/client.jar")}}},
            {"assetIndex", assets}, {"javaVersion", QJsonObject{{"majorVersion", 8}}},
            {"logging", QJsonObject{{"client", QJsonObject{{"file", logging}, {"argument", "-Dlog4j.configurationFile=${path}"}}}}},
            {"libraries", QJsonArray{
                QJsonObject{{"name", "test:core:1"}, {"downloads", QJsonObject{{"artifact", descriptor(library, "https://example.test/core.jar", "test/core/1/core-1.jar")}}}},
                QJsonObject{{"name", "test:legacy:1"}, {"url", "https://example.test/maven/"}},
                QJsonObject{{"name", "test:native:1"}, {"downloads", QJsonObject{{"classifiers", QJsonObject{
                    {"natives-linux-64", native}, {"natives-windows-64", native}}}}},
                    {"natives", QJsonObject{{"linux", "natives-linux-${arch}"}, {"windows", "natives-windows-${arch}"}}}},
                QJsonObject{{"name", "test:excluded:1"}, {"rules", QJsonArray{QJsonObject{{"action", "allow"}, {"os", QJsonObject{{"name", "osx"}}}}}},
                    {"downloads", QJsonObject{{"artifact", descriptor(library, "https://example.test/excluded.jar", "test/excluded.jar")}}}}}},
            {"arguments", QJsonObject{{"game", QJsonArray{"${natives_directory}", "${game_directory}", "${assets_root}", "${auth_player_name}"}}}}};
        source = VanillaVersion{"fixture-source", "release", QUrl("https://example.test/version.json"), {}, {}};
        manager->responses.insert("https://example.test/client.jar", {client});
        manager->responses.insert("https://example.test/core.jar", {library});
        manager->responses.insert("https://example.test/maven/test/legacy/1/legacy-1.jar", {library});
        manager->responses.insert("https://example.test/native.jar", {natives});
        manager->responses.insert("https://example.test/assets.json", {index});
        manager->responses.insert("https://example.test/client.xml", {logConfig});
        manager->responses.insert(assetUrl(asset), {asset});
        updateSource();
    }
    void cleanup() {
        installer.reset();
        // 等待校验线程观察取消标记后离开，避免测试提前移除其输入。
        QThreadPool::globalInstance()->waitForDone();
        manager.reset();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    }

    void installAndLaunch() {
        QSignalSpy finished(installer.get(), &GameInstaller::installationFinished);
        QSignalSpy failed(installer.get(), &GameInstaller::installationFailed);
        QSignalSpy progress(installer.get(), &GameInstaller::installationProgress);
        QSignalSpy tasks(installer.get(), &GameInstaller::installationTaskAdded);
        installer->installVanilla(*minecraft, source, targetName, false);
        QVERIFY(installer->isInstalling());
        QTRY_COMPARE_WITH_TIMEOUT(finished.count() + failed.count(), 1, 10000);
        QVERIFY2(failed.isEmpty(), failed.isEmpty() ? "" : qPrintable(failed.first().at(1).toString()));
        QVERIFY(!installer->isInstalling());
        QCOMPARE(tasks.count(), 8); // JSON + 六项核心文件 + 去重后的一个资源对象。
        QCOMPARE(read(jsonPath()), QJsonDocument(metadata).toJson());
        QCOMPARE(read(targetDirectory() + '/' + targetName + ".jar"), client);
        QCOMPARE(read(libraryPath()), library);
        QCOMPARE(progress.last().at(1), progress.last().at(2));
        QVERIFY(!QFileInfo::exists(targetDirectory() + "/zml/natives")); // 安装不解压，准备时才解压。
        auto version = installed();
        QCOMPARE(version.id(), "fixture-source");
        QVERIFY(!version.spec.managed);
        auto plan = version.prepareLaunch(launchContext());
        QVERIFY2(plan.has_value(), plan ? "" : qPrintable(plan.error().message));
        QCOMPARE(read(plan->nativesDirectory.filePath("native.txt")), QByteArray("native"));
        Instance instance(context);
        JvmGameRunner runner(context, *minecraft, instance, *plan);
        QSignalSpy exited(&runner, &AbstractGameRunner::streamFinished);
        QByteArray output;
        connect(&runner, &AbstractGameRunner::sendLog, this, [&](const QByteArray &bytes) { output += bytes; });
        runner.launch();
        QTRY_COMPARE_WITH_TIMEOUT(exited.count(), 1, 10000);
        QCOMPARE(exited.first().first().toInt(), 0);
        QVERIFY2(output.contains("INSTALL_LAUNCH_OK Steve"), output.constData());
    }

    void loaderInstall_data() {
        QTest::addColumn<QString>("scenario");
        for (const auto &scenario : {"forge", "neoforge", "legacy", "embedded", "bad-checksum", "wrong-minecraft", "unsafe-zip", "processor-failure", "cancel-processor", "bad-output", "missing-output", "missing-java"})
            QTest::newRow(scenario) << QString(scenario);
    }
    void loaderInstall() {
        QFETCH(QString, scenario);
        const QByteArray mappings = "mapping";
        auto downloads = metadata["downloads"].toObject();
        downloads.insert("client_mappings", descriptor(mappings, "https://example.test/mappings.txt"));
        metadata.insert("downloads", downloads);
        updateSource();
        QSignalSpy finished(installer.get(), &GameInstaller::installationFinished);
        QSignalSpy failed(installer.get(), &GameInstaller::installationFailed);
        installer->installVanilla(*minecraft, source, targetName, false);
        QTRY_COMPARE_WITH_TIMEOUT(finished.count() + failed.count(), 1, 10000);
        QVERIFY(failed.isEmpty());
        finished.clear();
        auto version = installed();
        const auto before = read(jsonPath());
        const auto configBefore = read(targetDirectory() + "/zml/version.json");
        const auto procJar = read(QStringLiteral(ZML_PROCESSOR_JAR));
        QVERIFY(!procJar.isEmpty());
        const auto procPath = QStringLiteral("test/processor/1/processor-1.jar");
        const auto patchedPath = QStringLiteral("test/patched/1/patched-1.jar");
        auto patched = descriptor(client, "", patchedPath);
        QJsonObject loaderJson{{"id", "fixture-loader"}, {"mainClass", "InstallFixture"}, {"inheritsFrom", "fixture-source"},
            {"arguments", QJsonObject{{"game", QJsonArray{}}}},
            {"libraries", QJsonArray{QJsonObject{{"name", "test:patched:1"}, {"downloads", QJsonObject{{"artifact", patched}}}}}}};
        QJsonObject profile{{"spec", 1}, {"minecraft", scenario == "wrong-minecraft" ? "other" : "fixture-source"},
            {"json", "/version.json"}, {"version", "fixture-loader"},
            {"libraries", QJsonArray{QJsonObject{{"name", "test:processor:1"}, {"downloads", QJsonObject{{"artifact", descriptor(procJar, "https://example.test/processor.jar", procPath)}}}}}},
            {"data", QJsonObject{
                {"PATCHED", QJsonObject{{"client", "[test:patched:1]"}}},
                {"MOJMAPS", QJsonObject{{"client", "[test:mappings:1@txt]"}}},
                {"BINPATCH", QJsonObject{{"client", "/data/client.lzma"}}}}},
            {"processors", QJsonArray{
                QJsonObject{{"sides", QJsonArray{"server"}}, {"jar", "not:present:1"}},
                QJsonObject{{"jar", "test:processor:1"}, {"args", QJsonArray{"--task", "DOWNLOAD_MOJMAPS", "--output", "{MOJMAPS}"}}},
                QJsonObject{{"jar", "test:processor:1"}, {"classpath", QJsonArray{}},
                    {"args", QJsonArray{scenario == "processor-failure" ? "fail" : scenario == "cancel-processor" ? "wait" : scenario == "missing-output" ? "skip" : "patch", "{MINECRAFT_JAR}", "{PATCHED}", "{BINPATCH}", "{MOJMAPS}", "--output", "{PATCHED}"}},
                    {"outputs", QJsonObject{{"{PATCHED}", "'" + (scenario == "bad-output" ? QString(40, '0') : sha1(client)) + "'"}}}}}}};
        if (scenario == "missing-output") {
            auto processors = profile["processors"].toArray();
            auto last = processors.last().toObject();
            last.remove("outputs");
            processors.replace(processors.size() - 1, last);
            profile.insert("processors", processors);
            loaderJson.insert("libraries", QJsonArray{});
        }
        QList<QPair<QString, QByteArray>> contents{{"install_profile.json", QJsonDocument(profile).toJson()},
            {"version.json", QJsonDocument(loaderJson).toJson()}, {"data/client.lzma", "patch"}};
        if (scenario == "embedded") contents.emplaceBack("maven/" + procPath, procJar);
        if (scenario == "unsafe-zip") contents.emplaceBack(QStringLiteral("../escaped.txt"), QByteArray("escape"));
        if (scenario == "legacy") {
            auto legacyJson = loaderJson;
            auto libraries = QJsonArray{QJsonObject{{"name", "test:universal:1"}, {"url", "https://example.test/maven/"}}};
            legacyJson.insert("libraries", libraries);
            const QJsonObject legacy{{"install", QJsonObject{{"minecraft", "fixture-source"}, {"path", "test:universal:1"}, {"filePath", "universal.jar"}}},
                {"versionInfo", legacyJson}};
            contents = {{"install_profile.json", QJsonDocument(legacy).toJson()}, {"universal.jar", client}};
        }
        const auto archive = zipEntries(contents);
        QVERIFY(!archive.isEmpty());
        const bool neo = scenario == "neoforge";
        const auto url = neo ? QStringLiteral("https://maven.neoforged.net/releases/net/neoforged/neoforge/1.0.0/neoforge-1.0.0-installer.jar")
            : QStringLiteral("https://maven.minecraftforge.net/net/minecraftforge/forge/fixture-source-1.0.0/forge-fixture-source-1.0.0-installer.jar");
        manager->responses.insert(url, {archive});
        manager->responses.insert(url + ".sha1", {(scenario == "bad-checksum" ? QByteArray(40, '0') : sha1(archive).toLatin1())});
        manager->responses.insert("https://example.test/mappings.txt", {mappings});
        if (scenario != "embedded") manager->responses.insert("https://example.test/processor.jar", {procJar});
        installer->javaHome = scenario == "missing-java" ? QStringLiteral("/missing/java") : QStringLiteral(ZML_INSTALL_JAVA);
        QSignalSpy tasks(installer.get(), &GameInstaller::installationTaskAdded);
        if (neo) installer->installNeoForge(*minecraft, version, "1.0.0", true);
        else installer->installForge(*minecraft, version, "1.0.0", true);
        if (scenario == "cancel-processor") {
            QTRY_VERIFY_WITH_TIMEOUT(tasks.count() > 0, 5000);
            QDir workspace(tasks.first().at(1).value<DownloadTaskPtr>()->directory());
            workspace.cdUp(); workspace.cdUp();
            const auto marker = workspace.filePath("game/libraries/test/patched/1/patched-1.jar.started");
            QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(marker), 10000);
            installer.reset();
            QTRY_VERIFY_WITH_TIMEOUT(!QFileInfo::exists(workspace.path()), 5000);
            QCOMPARE(read(jsonPath()), before);
            QCOMPARE(read(targetDirectory() + "/zml/version.json"), configBefore);
            return;
        }
        QTRY_COMPARE_WITH_TIMEOUT(finished.count() + failed.count(), 1, 15000);
        const bool success = scenario == "forge" || scenario == "neoforge" || scenario == "legacy" || scenario == "embedded";
        if (success) {
            QVERIFY2(failed.isEmpty(), failed.isEmpty() ? "" : qPrintable(failed.first().at(1).toString()));
            QCOMPARE(finished.count(), 1);
            QCOMPARE(version.spec.minecraftVersion, "fixture-source");
            QCOMPARE(neo ? version.spec.neoforgeVersion : version.spec.forgeVersion, "1.0.0");
            QVERIFY(version.IsManaged);
            QVERIFY(!version.directory.path().contains("zml-install-"));
            QVERIFY(version.installationPlan(minecraft->dotMinecraftDirectory));
            auto plan = version.prepareLaunch(launchContext());
            QVERIFY2(plan.has_value(), plan ? "" : qPrintable(plan.error().message));
            QCOMPARE(installed().spec, version.spec);
            QCOMPARE(version.mainClassName(), "InstallFixture");
            QVERIFY(read(jsonPath()) != before);
            QCOMPARE(read(minecraft->dotMinecraftDirectory.filePath("libraries/" + (scenario == "legacy" ? QStringLiteral("test/universal/1/universal-1.jar") : patchedPath))), client);
            QVERIFY(tasks.count() >= 2);
            if (scenario == "embedded")
                for (const auto &request : manager->requests) QVERIFY(request.task->urls().first() != "https://example.test/processor.jar");
        } else {
            QCOMPARE(failed.count(), 1);
            QCOMPARE(read(jsonPath()), before);
            QCOMPARE(read(targetDirectory() + "/zml/version.json"), configBefore);
            QVERIFY(version.spec.forgeVersion.isEmpty());
            QVERIFY(version.spec.neoforgeVersion.isEmpty());
            QVERIFY(!version.IsManaged);
        }
    }

    // 手动官方安装包/处理器检查，不注册为联网自动测试。
    void officialLoader() {
        const auto metadataPath = qEnvironmentVariable("ZML_REAL_LOADER_METADATA");
        const auto loader = qEnvironmentVariable("ZML_REAL_LOADER_VERSION");
        if (metadataPath.isEmpty() || loader.isEmpty()) QSKIP("Set ZML_REAL_LOADER_METADATA and ZML_REAL_LOADER_VERSION for official loader integration");
        auto json = QJsonDocument::fromJson(read(metadataPath)).object();
        QVERIFY(!json.isEmpty());
        // 只检查安装器/处理器和启动准备，省去与补丁无关的完整资源包。
        json.remove("assets"); json.remove("assetIndex"); json.remove("logging");
        const auto descriptor = json["downloads"].toObject()["client"].toObject();
        AriaManager aria;
        QByteArray bytes;
        if (const auto cached = qEnvironmentVariable("ZML_REAL_LOADER_CLIENT"); !cached.isEmpty()) {
            bytes = read(cached);
        } else {
            const auto download = aria.download({descriptor["url"].toString()}, temporary->filePath("client"), "vanilla.jar");
            QVERIFY(download);
            QTimer refresh;
            connect(&refresh, &QTimer::timeout, &aria, [&aria, download] { aria.refreshTask(download); });
            refresh.start(250);
            QTRY_VERIFY_WITH_TIMEOUT(download->state() == DownloadTask::State::Complete || download->state() == DownloadTask::State::Failed, 180000);
            QVERIFY2(download->state() == DownloadTask::State::Complete, qPrintable(download->error()));
            bytes = read(temporary->filePath("client/vanilla.jar"));
        }
        QCOMPARE(sha1(bytes), descriptor["sha1"].toString());
        QVERIFY(write(targetDirectory() + '/' + targetName + ".jar", bytes));
        QVERIFY(write(jsonPath(), QJsonDocument(json).toJson()));
        auto version = installed();
        if (const auto cache = qEnvironmentVariable("ZML_REAL_LOADER_CACHE"); !cache.isEmpty()) {
            const auto plan = version.installationPlan(minecraft->dotMinecraftDirectory);
            QVERIFY(plan);
            for (const auto &file : plan->files) {
                const auto relative = minecraft->dotMinecraftDirectory.relativeFilePath(file.path);
                if (!relative.startsWith("libraries/")) continue;
                const auto cached = QDir(cache).filePath(relative);
                if (QFileInfo(cached).isFile()) QVERIFY(write(file.path, read(cached)));
            }
        }
        GameInstaller real(aria, nullptr, false);
        real.javaHome = qEnvironmentVariable("ZML_REAL_LOADER_JAVA", ZML_INSTALL_JAVA);
        QSignalSpy finished(&real, &GameInstaller::installationFinished);
        QSignalSpy failed(&real, &GameInstaller::installationFailed);
        connect(&real, &GameInstaller::installationProgress, this, [](const QString &, qint64 done, qint64 total) {
            qInfo() << "LOADER_PROGRESS" << done << total;
        });
        if (qEnvironmentVariable("ZML_REAL_LOADER_TYPE") == "neo") real.installNeoForge(*minecraft, version, loader, true);
        else real.installForge(*minecraft, version, loader, true);
        QTRY_COMPARE_WITH_TIMEOUT(finished.count() + failed.count(), 1, 300000);
        QVERIFY2(failed.isEmpty(), failed.isEmpty() ? "" : qPrintable(failed.first().at(1).toString()));
        auto launch = launchContext();
        launch.javaHome = real.javaHome;
        const auto plan = version.prepareLaunch(launch);
        QVERIFY2(plan.has_value(), plan ? "" : qPrintable(plan.error().message));
        qInfo() << "OFFICIAL_LOADER_PREPARED" << version.spec.minecraftVersion << version.spec.forgeVersion << version.spec.neoforgeVersion << plan->mainClass;
    }

    void cacheRepairAndManagedConfig() {
        QSignalSpy finished(installer.get(), &GameInstaller::installationFinished);
        QSignalSpy failed(installer.get(), &GameInstaller::installationFailed);
        installer->installVanilla(*minecraft, source, targetName, false);
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 10000);
        auto version = installed();
        const auto configPath = targetDirectory() + "/zml/version.json";
        QVERIFY(write(configPath, "{\"managed\":false,\"custom\":\"keep\"}"));
        auto corrupt = library;
        corrupt[0] = char(corrupt[0] ^ 1);
        QVERIFY(write(libraryPath(), corrupt));
        manager->requests.clear();
        installer->installJson(*minecraft, version, true);
        QTRY_COMPARE_WITH_TIMEOUT(finished.count() + failed.count(), 2, 10000);
        QVERIFY2(failed.isEmpty(), failed.isEmpty() ? "" : qPrintable(failed.first().at(1).toString()));
        QCOMPARE(manager->requests.size(), 1);
        QCOMPARE(manager->requests.first().task->urls().first(), "https://example.test/core.jar");
        QCOMPARE(read(libraryPath()), library);
        QVERIFY(version.spec.managed);
        QVERIFY(version.IsManaged);
        QVERIFY(installed().spec.managed);
        const auto saved = QJsonDocument::fromJson(read(configPath)).object();
        QCOMPARE(saved["custom"].toString(), "keep");
        QVERIFY(saved["managed"].toBool());
        manager->requests.clear();
        installer->installJson(*minecraft, version, false);
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 3, 10000);
        QVERIFY(manager->requests.isEmpty());
        QVERIFY(!version.spec.managed);
        QVERIFY(!installed().IsManaged);
    }

    void inheritedJson() {
        QSignalSpy finished(installer.get(), &GameInstaller::installationFinished);
        QSignalSpy failed(installer.get(), &GameInstaller::installationFailed);
        installer->installVanilla(*minecraft, source, targetName, false);
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 10000);
        const auto childDirectory = minecraft->dotMinecraftDirectory.filePath("versions/child");
        const auto newer = zip("new.txt", "newer");
        const QJsonObject child{{"id", "child"}, {"inheritsFrom", targetName},
            {"libraries", QJsonArray{QJsonObject{{"name", "test:core:2"}, {"downloads", QJsonObject{{"artifact",
                descriptor(newer, "https://example.test/new.jar", "test/core/2/core-2.jar")}}}}}}};
        QVERIFY(write(childDirectory + "/child.json", QJsonDocument(child).toJson()));
        manager->responses.insert("https://example.test/new.jar", {newer});
        manager->requests.clear();
        Version version(context);
        version.directory = QDir(childDirectory);
        installer->installJson(*minecraft, version, true);
        QTRY_COMPARE_WITH_TIMEOUT(finished.count() + failed.count(), 2, 10000);
        QVERIFY2(failed.isEmpty(), failed.isEmpty() ? "" : qPrintable(failed.first().at(1).toString()));
        QCOMPARE(manager->requests.size(), 1);
        QVERIFY(version.spec.managed);
        QCOMPARE(version.spec.minecraftVersion, "fixture-source");
        auto plan = version.installationPlan(minecraft->dotMinecraftDirectory);
        QVERIFY(plan);
        QVERIFY(plan->files.first().path.endsWith(targetName + ".jar"));
        QVERIFY(!QFileInfo::exists(childDirectory + "/child.jar"));
    }

    void checksumFailurePreservesOldFile() {
        QSignalSpy finished(installer.get(), &GameInstaller::installationFinished);
        QSignalSpy failed(installer.get(), &GameInstaller::installationFailed);
        installer->installVanilla(*minecraft, source, targetName, false);
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 10000);
        auto version = installed();
        const auto oldJson = read(jsonPath());
        const auto oldConfig = read(targetDirectory() + "/zml/version.json");
        const QByteArray corrupt = "preserve old corrupt bytes until a verified replacement exists";
        QVERIFY(write(libraryPath(), corrupt));
        manager->responses["https://example.test/core.jar"].body = "bad download";
        installer->installJson(*minecraft, version, true);
        QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 10000);
        QCOMPARE(finished.count(), 1);
        QCOMPARE(read(libraryPath()), corrupt);
        QCOMPARE(read(jsonPath()), oldJson);
        QCOMPARE(read(targetDirectory() + "/zml/version.json"), oldConfig);
        QVERIFY(!version.spec.managed);
        QVERIFY(!installer->isInstalling());
        manager->responses["https://example.test/core.jar"].body = library;
        installer->installJson(*minecraft, version, true);
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 2, 10000);
        QCOMPARE(read(libraryPath()), library);
    }

    void failures_data() {
        QTest::addColumn<QString>("scenario");
        for (const auto &scenario : {"bad-sha", "bad-json", "wrong-id", "path-traversal", "null-task", "missing-file",
                                      "removed", "bad-asset", "corrupt-asset", "asset-flags", "unsafe-name", "missing-parent"})
            QTest::newRow(scenario) << QString::fromLatin1(scenario);
    }
    void failures() {
        QFETCH(QString, scenario);
        if (scenario == "bad-sha") manager->responses[source.url.toString()].body = "corrupt";
        if (scenario == "bad-json") {
            manager->responses[source.url.toString()].body = "not JSON";
            source.sha1 = sha1("not JSON");
        }
        if (scenario == "wrong-id") { metadata.insert("id", "other"); updateSource(); }
        if (scenario == "path-traversal") {
            auto libraries = metadata["libraries"].toArray();
            auto object = libraries.first().toObject();
            auto download = descriptor(library, "https://example.test/core.jar", "../../escaped.jar");
            object.insert("downloads", QJsonObject{{"artifact", download}});
            libraries.replace(0, object);
            metadata.insert("libraries", libraries);
            updateSource();
        }
        if (scenario == "null-task") manager->responses[source.url.toString()].nullTask = true;
        if (scenario == "missing-file") manager->responses[source.url.toString()].missingFile = true;
        if (scenario == "removed") manager->responses[source.url.toString()].state = DownloadTask::State::Removed;
        if (scenario == "bad-asset") {
            const QByteArray broken = "{\"objects\":{\"x\":{\"hash\":\"../outside\",\"size\":4}}}";
            auto descriptorValue = descriptor(broken, "https://example.test/assets.json");
            descriptorValue.insert("id", "test-assets");
            metadata.insert("assetIndex", descriptorValue);
            manager->responses["https://example.test/assets.json"].body = broken;
            updateSource();
        }
        if (scenario == "corrupt-asset") manager->responses[assetUrl(asset)].body = "wrong asset";
        if (scenario == "asset-flags") {
            auto object = QJsonDocument::fromJson(index).object();
            object.insert("virtual", "invalid");
            auto bytes = QJsonDocument(object).toJson();
            auto value = descriptor(bytes, "https://example.test/assets.json");
            value.insert("id", "test-assets");
            metadata.insert("assetIndex", value);
            manager->responses["https://example.test/assets.json"].body = bytes;
            updateSource();
        }
        QSignalSpy finished(installer.get(), &GameInstaller::installationFinished);
        QSignalSpy failed(installer.get(), &GameInstaller::installationFailed);
        std::unique_ptr<Version> missing;
        if (scenario == "missing-parent") {
            missing = std::make_unique<Version>(context);
            missing->directory = QDir(minecraft->dotMinecraftDirectory.filePath("versions/child"));
            QVERIFY(write(missing->directory.filePath("child.json"), "{\"id\":\"child\",\"inheritsFrom\":\"absent\"}"));
            installer->installJson(*minecraft, *missing, false);
        } else {
            installer->installVanilla(*minecraft, source, scenario == "unsafe-name" ? "../escaped" : targetName, false);
        }
        QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 10000);
        QVERIFY(finished.isEmpty());
        QVERIFY(!installer->isInstalling());
        QVERIFY(!QFileInfo::exists(jsonPath()));
        QVERIFY(!QFileInfo::exists(temporary->filePath("escaped.jar")));
    }

    void boundedConcurrencyAndBusyRequest() {
        for (auto i = manager->responses.begin(); i != manager->responses.end(); ++i) i->delay = 30;
        manager->responses[source.url.toString()].delay = 100;
        QSignalSpy finished(installer.get(), &GameInstaller::installationFinished);
        QSignalSpy failed(installer.get(), &GameInstaller::installationFailed);
        installer->installVanilla(*minecraft, source, targetName, false);
        installer->installVanilla(*minecraft, source, "second", false);
        QTRY_COMPARE(failed.count(), 1);
        QCOMPARE(failed.first().first().toString(), "second");
        QVERIFY(installer->isInstalling());
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 10000);
        QVERIFY(manager->peak <= 6);
        QVERIFY(manager->peak > 1);
    }

    void refreshAndDirectoryLock() {
        manager->responses[source.url.toString()].onRefresh = true;
        GameInstaller other(*manager, nullptr, false);
        QSignalSpy finished(installer.get(), &GameInstaller::installationFinished);
        QSignalSpy failed(&other, &GameInstaller::installationFailed);
        installer->installVanilla(*minecraft, source, targetName, false);
        QTRY_VERIFY(!manager->requests.isEmpty());
        other.installVanilla(*minecraft, source, "other", false);
        QTRY_COMPARE(failed.count(), 1);
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 10000);
        QVERIFY(manager->refreshes > 0);
    }

    void installerDestroyedKeepsDownloadWorkspace() {
        manager->responses["https://example.test/client.jar"].delay = 100;
        QString path;
        connect(installer.get(), &GameInstaller::installationTaskAdded, this, [&](const QString &, const DownloadTaskPtr &task) {
            if (task->urls().first() == "https://example.test/client.jar") {
                path = task->directory();
                installer.reset();
            }
        });
        installer->installVanilla(*minecraft, source, targetName, false);
        QTRY_VERIFY_WITH_TIMEOUT(!path.isEmpty(), 10000);
        QVERIFY(QFileInfo::exists(path));
        QTRY_VERIFY_WITH_TIMEOUT(!QFileInfo::exists(path), 10000);
        QVERIFY(!QFileInfo::exists(jsonPath()));
    }

    void failedInstallCleansOtherVerificationWorkers() {
        manager->responses["https://example.test/core.jar"].body = "bad payload";
        QSignalSpy failed(installer.get(), &GameInstaller::installationFailed);
        installer->installVanilla(*minecraft, source, targetName, false);
        QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 10000);
        QStringList directories;
        for (const auto &request : manager->requests) directories.append(request.task->directory());
        QTRY_VERIFY_WITH_TIMEOUT(std::all_of(directories.begin(), directories.end(), [](const QString &path) {
            return !QFileInfo::exists(path);
        }), 10000);
        QVERIFY(!QFileInfo::exists(jsonPath()));
    }

#ifndef Q_OS_WIN
    void rejectsSymlinkDestination() {
        const auto outside = temporary->filePath("outside");
        QVERIFY(QDir().mkpath(outside));
        QVERIFY(minecraft->dotMinecraftDirectory.mkpath("."));
        QVERIFY(QFile::link(outside, minecraft->dotMinecraftDirectory.filePath("libraries")));
        QSignalSpy failed(installer.get(), &GameInstaller::installationFailed);
        installer->installVanilla(*minecraft, source, targetName, false);
        QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 10000);
        QVERIFY(QDir(outside).entryList(QDir::AllEntries | QDir::NoDotAndDotDot).isEmpty());
        QVERIFY(!QFileInfo::exists(jsonPath()));
    }
#endif

    void liveAriaSmoke() {
        if (qEnvironmentVariable("ZML_TEST_ARIA") != "1")
            QSKIP("Set ZML_TEST_ARIA=1 to run the local HTTP + aria2 integration check");
        if (AriaInstaller::executablePath().isEmpty())
            QSKIP("aria2c is not installed; integration tests do not install packages");
        QTcpServer server;
        QVERIFY2(server.listen(QHostAddress::LocalHost, 0), qPrintable(server.errorString()));
        QHash<QString, QByteArray> bodies;
        QHash<QString, QUrl> routes;
        int counter = 0;
        for (auto i = manager->responses.begin(); i != manager->responses.end(); ++i) {
            const auto path = '/' + QString::number(counter++);
            bodies.insert(path, i->body);
            routes.insert(i.key(), QUrl(QStringLiteral("http://127.0.0.1:%1%2").arg(server.serverPort()).arg(path)));
        }
        connect(&server, &QTcpServer::newConnection, this, [&] {
            while (auto *socket = server.nextPendingConnection()) {
                auto bytes = std::make_shared<QByteArray>();
                connect(socket, &QTcpSocket::readyRead, socket, [&, socket, bytes] {
                    bytes->append(socket->readAll());
                    if (!bytes->contains("\r\n\r\n")) return;
                    const auto path = QString::fromUtf8(bytes->split(' ').value(1));
                    const bool ok = bodies.contains(path);
                    const auto body = bodies.value(path);
                    socket->write(ok ? "HTTP/1.1 200 OK\r\n" : "HTTP/1.1 404 Not Found\r\n");
                    socket->write("Content-Length: " + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
                    socket->disconnectFromHost();
                });
                connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            }
        });
        class LocalAria final : public DownloadManager {
        public:
            AriaManager engine;
            QHash<QString, QUrl> routes;
            LocalAria() : engine(this) {
                connect(&engine, &DownloadManager::taskChanged, this, &DownloadManager::taskChanged);
            }
            DownloadTaskPtr download(QStringList urls, QString directory, QString fileName) override {
                for (auto &url : urls) url = routes.value(url, QUrl("http://127.0.0.1:1/not-found")).toString();
                return engine.download(urls, directory, fileName);
            }
            void refreshTask(const DownloadTaskPtr &task) override { engine.refreshTask(task); }
        } aria;
        aria.routes = routes;
        GameInstaller realInstaller(aria, nullptr, false);
        QSignalSpy finished(&realInstaller, &GameInstaller::installationFinished);
        QSignalSpy failed(&realInstaller, &GameInstaller::installationFailed);
        realInstaller.installVanilla(*minecraft, source, targetName, false);
        QTRY_COMPARE_WITH_TIMEOUT(finished.count() + failed.count(), 1, 20000);
        QVERIFY2(failed.isEmpty(), failed.isEmpty() ? "" : qPrintable(failed.first().at(1).toString()));
        auto version = installed();
        QVERIFY(version.prepareLaunch(launchContext()));
    }
};

QTEST_GUILESS_MAIN(InstallTest)
#include "InstallTest.moc"
