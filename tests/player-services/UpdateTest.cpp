#include "Download/DownloadManager.hpp"
#include "TestHttpServer.hpp"
#include "Update/LauncherUpdater.hpp"
#include <QCryptographicHash>
#include <QLabel>
#include <QLockFile>
#include <QMessageBox>
#include <QNetworkReply>
#include <QProcess>
#include <QPushButton>
#include <QTemporaryDir>
#include <QtTest>
#include <archive.h>
#include <archive_entry.h>

namespace {
using State = LauncherUpdater::State;
#ifdef Q_OS_WIN
constexpr auto program = "zml.exe";
#else
constexpr auto program = "zml";
#endif

bool write(const QString &path, const QByteArray &data) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
}

QByteArray read(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return {};
    return file.readAll();
}

QByteArray bundle(QByteArray version = "1.3.0", bool invalidProgram = false, const QByteArray &extra = {}) {
    const auto prefix = LauncherUpdater::packageName().chopped(4).toLatin1() + '/';
    auto executable = read(ZML_UPDATE_FIXTURE);
    if (invalidProgram) executable = "not executable";
    QByteArray data(executable.size() + 128 * 1024, Qt::Uninitialized);
    size_t size = 0;
    auto *zip = archive_write_new();
    archive_write_set_format_zip(zip);
    bool ok = archive_write_open_memory(zip, data.data(), data.size(), &size) == ARCHIVE_OK;
    const auto add = [&](const QByteArray &path, const QByteArray &bytes) {
        auto *entry = archive_entry_new();
        archive_entry_set_pathname(entry, path.constData());
        archive_entry_set_filetype(entry, AE_IFREG);
        archive_entry_set_size(entry, bytes.size());
        ok &= archive_write_header(zip, entry) == ARCHIVE_OK;
        ok &= archive_write_data(zip, bytes.constData(), bytes.size()) == bytes.size();
        archive_entry_free(entry);
    };
    add(prefix + "zml-version.txt", version + '\n');
    add(prefix + program, executable);
    add(prefix + "sources/license", "ignored");
    if (!extra.isEmpty()) add(prefix + extra, "extra");
    ok &= archive_write_close(zip) == ARCHIVE_OK;
    archive_write_free(zip);
    return ok ? data.first(size) : QByteArray{};
}

QByteArray metadata(const QByteArray &zip, const QString &scenario = {}) {
    const auto file = LauncherUpdater::packageName();
    const auto tag = scenario == "older" ? QString("v1.1.0") : scenario == "same" ? QString("1.2.0") :
        scenario == "tag" ? QString("v1.3.0-rc") : QString("v1.3.0");
    const auto base = QStringLiteral("https://github.com/huy264128-netizen/zml-launcher/releases/");
    const auto digest = QCryptographicHash::hash(zip, QCryptographicHash::Sha256).toHex();
    QJsonObject asset{{"name", file}, {"size", zip.size()}, {"state", "uploaded"},
                      {"browser_download_url", base + "download/" + tag + "/" + file},
                      {"digest", "sha256:" + QString::fromLatin1(digest)}};
    if (scenario == "no-hash") asset.remove("digest");
    if (scenario == "bad-hash") asset.insert("digest", "sha256:" + QString(64, '0'));
    if (scenario == "bad-url") asset.insert("browser_download_url", "https://github.com/other/repo/" + file);
    if (scenario == "wrong-size") asset.insert("size", zip.size() + 1);
    if (scenario == "pending-asset") asset.insert("state", "open");
    if (scenario == "huge") asset.insert("size", 900000000);
    QJsonArray assets{asset};
    if (scenario == "missing") assets = {};
    if (scenario == "duplicate") assets.append(asset);
    QJsonObject object{{"tag_name", tag}, {"draft", scenario == "draft"},
        {"prerelease", scenario == "prerelease"}, {"html_url", base + "tag/" + tag}, {"assets", assets}};
    if (scenario == "wrong-repository") object.insert("html_url", "https://github.com/other/repo/releases/tag/" + tag);
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

// 记录业务层实际请求的来源。仅在测试下载后端中将传输指向回环服务。
class TestDownloads final : public DownloadManager {
public:
    explicit TestDownloads(TestHttpServer &api) : api(api) {}
    QNetworkAccessManager network;
    TestHttpServer &api;
    QList<DownloadTaskPtr> requests;

    DownloadTaskPtr download(QStringList urls, QString directory, QString fileName) override {
        auto task = DownloadTaskPtr::create(urls, directory, fileName);
        requests.append(task);
        auto *reply = network.get(QNetworkRequest(api.url("/asset")));
        connect(reply, &QNetworkReply::finished, this, [this, reply, task] {
            reply->deleteLater();
            const auto data = reply->readAll();
            const auto path = QDir(task->directory()).filePath(task->fileName());
            const bool ok = !reply->error() && write(path, data);
            updateTask(task, ok ? DownloadTask::State::Complete : DownloadTask::State::Failed,
                       data.size(), data.size(), ok ? "" : "internal-error-private");
        });
        return task;
    }
    void refreshTask(const DownloadTaskPtr &) override {}
};

struct LocalUpdate {
    QTemporaryDir directory;
    TestHttpServer api;
    TestDownloads downloads{api};
    LauncherUpdater updater{downloads};
    QString target = directory.filePath(program);
    QByteArray original = "temporary old binary";
    QByteArray zip = bundle();
    QString scenario;
    int delay = 0;

    bool start() {
        if (!directory.isValid() || zip.isEmpty() || !api.listen(QHostAddress::LocalHost) ||
            !write(target, original) || !QFile::setPermissions(target, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner))
            return false;
        updater.useLoopback(api.serverPort(), target);
        api.respond = [this](const ApiRequest &request) -> ApiResponse {
            if (request.path == "/repos/huy264128-netizen/zml-launcher/releases/latest") {
                if (scenario == "404") return {404, "private error"};
                if (scenario == "redirect") return {302, {}, "application/json",
                    "Location: " + api.url("/disallowed").toEncoded() + "\r\n"};
                return {200, metadata(zip, scenario), "application/json", {}, scenario == "slow-api" ? 200 : 0};
            }
            if (request.path == "/asset" && scenario != "failure") return {200, zip, "application/zip", {}, delay};
            return {500, "private error"};
        };
        return true;
    }
};

void confirm(QMessageBox::StandardButton answer) {
    QTimer::singleShot(0, qApp, [answer] {
        auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
        QVERIFY(box);
        QCOMPARE(box->defaultButton(), box->button(QMessageBox::No));
        QVERIFY(box->text().contains("huy264128-netizen/zml-launcher"));
        QVERIFY(box->text().contains("1.3.0"));
        QVERIFY(box->text().contains("SHA-256"));
        box->button(answer)->click();
    });
}
}

class UpdateTest final : public QObject {
    Q_OBJECT
private slots:
    void checkDownloadAndInstall() {
        LocalUpdate local;
        QVERIFY(local.start());
        QCOMPARE(LauncherUpdater::installedVersion(), "1.2.0");
        QSignalSpy tasks(&local.updater, &LauncherUpdater::taskAdded);
        local.updater.check();
        QTRY_COMPARE(local.updater.state(), State::Available);
        QCOMPARE(local.api.requests.size(), 1);
        QVERIFY(!local.api.requests.first().headers.toLower().contains("authorization"));
        QCOMPARE(local.updater.release().sha256.toHex().size(), 64);
        local.updater.installConfirmed();
        QCOMPARE(read(local.target), local.original);
        local.updater.download();
        QTRY_VERIFY_WITH_TIMEOUT(local.updater.state() != State::Downloading && local.updater.state() != State::Verifying, 5000);
        QVERIFY2(local.updater.state() == State::Ready, qPrintable(local.updater.message()));
        QCOMPARE(tasks.size(), 1);
        QCOMPARE(local.downloads.requests.first()->urls(), QStringList{
            "https://github.com/huy264128-netizen/zml-launcher/releases/download/v1.3.0/" + LauncherUpdater::packageName()});
        QCOMPARE(read(local.target), local.original);
        local.updater.installConfirmed();
        QTRY_VERIFY_WITH_TIMEOUT(local.updater.state() != State::Applying, 4000);
        QVERIFY2(local.updater.state() == State::Installed, qPrintable(local.updater.message()));
        QCOMPARE(read(local.target), read(ZML_UPDATE_FIXTURE));
        const auto backups = QDir(local.directory.path()).entryList({"*.previous-*"}, QDir::Files);
        QCOMPARE(backups.size(), 1);
        QCOMPARE(read(local.directory.filePath(backups.first())), local.original);
        QVERIFY(!QFileInfo::exists(local.directory.filePath("sources/license")));
        QProcess run;
        run.start(local.target);
        QVERIFY(run.waitForFinished(5000));
        QCOMPARE(run.exitCode(), 0);
        QCOMPARE(run.readAllStandardOutput().trimmed(), "ZML update fixture 1.3.0");
    }

    void rejectMetadata_data() {
        QTest::addColumn<QString>("scenario");
        for (const auto *name : {"404", "redirect", "draft", "prerelease", "tag", "missing", "duplicate",
                                "no-hash", "bad-url", "wrong-repository", "pending-asset", "huge", "older", "same"})
            QTest::newRow(name) << QString::fromLatin1(name);
    }

    void rejectMetadata() {
        QFETCH(QString, scenario);
        LocalUpdate local;
        QVERIFY(local.start());
        local.scenario = scenario;
        local.updater.check();
        QTRY_VERIFY(local.updater.state() != State::Checking);
        QCOMPARE(local.updater.state(), scenario == "older" || scenario == "same" ? State::Current : State::Error);
        if (scenario == "missing") QVERIFY(local.updater.message().contains(LauncherUpdater::packageName()));
        QVERIFY(!local.updater.message().contains("private"));
        local.updater.download();
        local.updater.installConfirmed();
        QCOMPARE(local.api.requests.size(), 1);
        QVERIFY(local.downloads.requests.isEmpty());
        QCOMPARE(read(local.target), local.original);
    }

    void rejectPackage_data() {
        QTest::addColumn<QString>("scenario");
        for (const auto *name : {"failure", "bad-hash", "wrong-size", "wrong-version", "bad-zip", "bad-program",
                                "duplicate-program", "traversal", "changed"})
            QTest::newRow(name) << QString::fromLatin1(name);
    }

    void rejectPackage() {
        QFETCH(QString, scenario);
        LocalUpdate local;
        local.scenario = scenario;
        if (scenario == "bad-zip") local.zip = "not a zip";
        if (scenario == "wrong-version") local.zip = bundle("1.1.0");
        if (scenario == "bad-program") local.zip = bundle("1.3.0", true);
        if (scenario == "duplicate-program") local.zip = bundle("1.3.0", false, program);
        if (scenario == "traversal") local.zip = bundle("1.3.0", false, "../unexpected.txt");
        QVERIFY(local.start());
        local.updater.check();
        QTRY_COMPARE(local.updater.state(), State::Available);
        local.updater.download();
        if (scenario == "changed") {
            QTRY_COMPARE(local.updater.state(), State::Ready);
            local.original = "newer program from another process";
            QVERIFY(write(local.target, local.original));
            local.updater.installConfirmed();
        }
        QTRY_COMPARE(local.updater.state(), State::Error);
        QVERIFY(!local.updater.message().contains("private"));
        if (scenario == "bad-hash") QVERIFY(local.updater.message().contains("SHA-256"));
        local.updater.installConfirmed();
        QCOMPARE(read(local.target), local.original);
        QCOMPARE(QDir(local.directory.path()).entryList(QDir::Files), QStringList{program});
    }

    void cancelledCheck() {
        LocalUpdate local;
        QVERIFY(local.start());
        local.scenario = "slow-api";
        local.updater.check();
        QTRY_COMPARE(local.api.requests.count(), 1);
        local.updater.cancel();
        local.scenario = "same";
        local.updater.check();
        QTRY_COMPARE(local.updater.state(), State::Current);
        QTest::qWait(260);
        QCOMPARE(local.updater.state(), State::Current);
        QVERIFY(local.downloads.requests.isEmpty());
        QCOMPARE(read(local.target), local.original);
    }

    void concurrentInstall() {
        LocalUpdate local;
        QVERIFY(local.start());
        local.updater.check();
        QTRY_COMPARE(local.updater.state(), State::Available);
        local.updater.download();
        QTRY_COMPARE(local.updater.state(), State::Ready);
        QLockFile lock(local.target + ".update.lock");
        QVERIFY(lock.tryLock());
        local.updater.installConfirmed();
        QTRY_COMPARE(local.updater.state(), State::Error);
        QVERIFY(local.updater.message().contains("锁定"));
        QCOMPARE(read(local.target), local.original);
        QVERIFY(QDir(local.directory.path()).entryList({"*.previous-*"}, QDir::Files).isEmpty());
    }

    void abandoned() {
        LocalUpdate local;
        QVERIFY(local.start());
        local.delay = 200;
        local.updater.check();
        QTRY_COMPARE(local.updater.state(), State::Available);
        local.updater.download();
        local.updater.cancel();
        const auto task = local.downloads.requests.first();
        QVERIFY(QDir(task->directory()).exists());
        QTRY_COMPARE(task->state(), DownloadTask::State::Complete);
        QTRY_VERIFY_WITH_TIMEOUT(!QDir(task->directory()).exists(), 2500);
        QCOMPARE(local.updater.state(), State::Idle);
        QCOMPARE(read(local.target), local.original);
    }
};

QTEST_MAIN(UpdateTest)
#include "UpdateTest.moc"
