#include "CloudStorage/StorageManager.hpp"
#include "Gui/StorageAccountsDialog.hpp"
#include "../../src/CloudStorage/StorageOAuth_p.hpp"

#include <QComboBox>
#include <QDesktopServices>
#include <QDialog>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QNetworkReply>
#include <QPushButton>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QTreeWidget>
#include <QUrlQuery>

using namespace zml::storage;
using enum Capability;
using enum Support;

namespace {
struct Response {
    int status;
    QByteArray body;
    QList<QNetworkReply::RawHeaderPair> headers{};
};

class Reply final : public QNetworkReply {
    QByteArray body;
public:
    Reply(const QNetworkRequest &req, Response answer, QObject *parent)
        : QNetworkReply(parent), body(std::move(answer.body)) {
        setRequest(req);
        setUrl(req.url());
        setAttribute(QNetworkRequest::HttpStatusCodeAttribute, answer.status);
        for (auto &[name, value] : answer.headers) setRawHeader(name, value);
        if (answer.status >= 400) setError(ContentAccessDenied, "do-not-expose");
        open(ReadOnly | Unbuffered);
        QTimer::singleShot(0, this, [this] {
            if (isFinished()) return;
            emit readyRead();
            setFinished(true);
            emit finished();
        });
    }
    qint64 bytesAvailable() const override { return body.size() + QIODevice::bytesAvailable(); }
    void abort() override { setFinished(true); }
    qint64 readData(char *target, qint64 max) override {
        if (body.isEmpty()) return -1;
        const auto size = qMin(max, body.size());
        std::memcpy(target, body.constData(), size);
        body.remove(0, size);
        return size;
    }
};

class MockNetwork final : public QNetworkAccessManager {
public:
    QList<Response> answers;
    QList<QNetworkRequest> requests;
    QList<QByteArray> bodies;
    QList<Operation> methods;

    QNetworkReply *createRequest(Operation op, const QNetworkRequest &request, QIODevice *body) override {
        requests << request;
        methods << op;
        bodies << (body ? body->readAll() : QByteArray{});
        return new Reply(request, answers.isEmpty() ? Response{500, {}} : answers.takeFirst(), this);
    }
};

StorageAccount local(const QString &path, const QString &name = "本地") {
    StorageAccount item;
    item.name = name;
    item.provider = Provider::Local;
    item.rootDirectory = path;
    return item;
}

StorageAccount remote(const QString &provider) {
    StorageAccount item;
    item.uuid = QUuid::createUuid();
    item.name = "测试";
    item.provider = provider;
    if (item.usesOAuth()) {
        item.clientId = "desktop-client";
        item.refreshToken = "old-refresh";
        if (provider == Provider::GoogleDrive) item.clientSecret = "example-client-secret";
    } else if (provider == Provider::WebDav) {
        item.endpoint = "https://storage.example.org/dav/";
        item.username = "name";
        item.password = "example-password";
    } else {
        item.endpoint = "https://storage.example.org:9443/test-bucket";
        item.region = "us-east-1";
        item.accessKeyId = "EXAMPLEKEY";
        item.secretAccessKey = "example-secret";
    }
    return item;
}

QByteArray readFile(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return {};
    return file.readAll();
}

const QByteArray davXml = R"(<?xml version="1.0"?>
<d:multistatus xmlns:d="DAV:"><d:response>
<d:href>/dav/</d:href>
<d:propstat><d:prop><d:resourcetype><d:collection/></d:resourcetype>
<d:quota-available-bytes>9876543210</d:quota-available-bytes></d:prop>
<d:status>HTTP/1.1 200 OK</d:status></d:propstat>
<d:propstat><d:prop><d:quota-available-bytes>17</d:quota-available-bytes></d:prop>
<d:status>HTTP/1.1 404 Not Found</d:status></d:propstat>
</d:response></d:multistatus>)";
}

class StorageTest : public QObject {
    Q_OBJECT
    QUrl browser;
private slots:
    void captureBrowser(const QUrl &url) { browser = url; }

    void cleanup() { QDesktopServices::unsetUrlHandler("https"); }

    void accounts() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        StorageManager manager(QDir(dir.path()));
        QCOMPARE(manager.state(), StorageManager::State::Ready);
        QSignalSpy finished(&manager, &StorageManager::finished);
        const auto file = dir.filePath("storageAccounts.json");
        QVERIFY(!QFile::exists(file));
        QVERIFY(manager.save(local(dir.path())));
        QCOMPARE(finished.size(), 1);
        QVERIFY(finished.last()[1].toString().isEmpty());
        auto item = manager.accounts().first();
        QVERIFY(!item.uuid.isNull());
        QCOMPARE(item.uuid, manager.defaultAccountId());
        const auto json = QJsonDocument::fromJson(readFile(file)).array().first().toObject();
        QCOMPARE(json["uuid"].toString(), item.uuid.toString(QUuid::WithoutBraces));
        QVERIFY(!json.contains("password") && !json.contains("accessToken") && !json.contains("refreshToken"));
        QVERIFY(!QFile::exists(dir.filePath("onlineProfiles.json")));
        auto second = local(dir.filePath("missing"), "另一个账号");
        second.isDefault = true;
        QVERIFY(manager.save(second));
        const auto secondId = manager.defaultAccountId();
        QVERIFY(secondId != item.uuid);
        QVERIFY(manager.check(item.uuid));
        QVERIFY(!manager.save(item));
        QVERIFY(!manager.remove(item.uuid));
        QVERIFY(!manager.reload());
        QTRY_COMPARE(finished.size(), 3);
        QVERIFY(finished.last()[1].toString().isEmpty());
        const auto report = manager.capabilities(item.uuid);
        QVERIFY(report);
        QCOMPARE(report->accountId, item.uuid);
        QCOMPARE(report->support(ConditionalWrite), Unsupported);
        QVERIFY(manager.check(secondId));
        QTRY_COMPARE(finished.size(), 4);
        QVERIFY(!finished.last()[1].toString().isEmpty());
        QVERIFY(!manager.capabilities(secondId));
        QVERIFY(manager.capabilities(item.uuid));
        QVERIFY(manager.markUnsupported(*report, RangeDownload));
        QCOMPARE(manager.capabilities(item.uuid)->support(RangeDownload), Unsupported);
        QVERIFY(manager.check(item.uuid));
        QTRY_VERIFY(!manager.busy());
        QVERIFY(!manager.markUnsupported(*report, RangeDownload));
        QCOMPARE(manager.capabilities(item.uuid)->support(RangeDownload), Advertised);
        item.name = "改名";
        item.isDefault = false;
        manager.save(item);
        QVERIFY(!manager.capabilities(item.uuid));
        StorageManager restored(QDir(dir.path()));
        QCOMPARE(restored.accounts().size(), 2);
        QCOMPARE(restored.accounts().first().uuid, item.uuid);
        QCOMPARE(restored.accounts().first().name, item.name);
        QVERIFY(restored.remove(secondId));
        QCOMPARE(restored.defaultAccountId(), item.uuid);
        QVERIFY(restored.remove(item.uuid));
        QCOMPARE(QJsonDocument::fromJson(readFile(file)), QJsonDocument(QJsonArray{}));
    }

    void invalidConfigAndWriteFailure() {
        QTemporaryDir dir;
        const auto file = dir.filePath("storageAccounts.json");
        const auto uuid = QUuid::createUuid().toByteArray(QUuid::WithoutBraces);
        const QByteArray record = "{\"uuid\":\"" + uuid + "\",\"name\":\"local\",\"provider\":\"local\",\"rootDirectory\":\"/tmp\"}";
        for (const auto &data : QList<QByteArray>{"invalid", "[{}]", "[null]", "[" + record + "," + record + "]"}) {
            QFile output(file);
            QVERIFY(output.open(QIODevice::WriteOnly));
            output.write(data);
            output.close();
            StorageManager manager(QDir(dir.path()));
            QCOMPARE(manager.state(), StorageManager::State::LoadError);
            QVERIFY(!manager.save(local(dir.path())));
            QCOMPARE(readFile(file), data);
        }
        StorageManager missing(QDir(dir.filePath("nonexistent")));
        QSignalSpy done(&missing, &StorageManager::finished);
        QVERIFY(missing.save(local(dir.path())));
        QCOMPARE(done.size(), 1);
        QVERIFY(!done.first()[1].toString().isEmpty());
        QVERIFY(missing.accounts().isEmpty());
    }

    void validateAccount() {
        auto item = remote(Provider::WebDav);
        QVERIFY(item.validate());
        const auto oldScope = item.credentialScope();
        item.name = "another title";
        QCOMPARE(item.credentialScope(), oldScope);
        item.endpoint = "https://different.example.org/";
        QVERIFY(oldScope != item.credentialScope());
        for (const auto *url : {"http://example.org/", "https://u:p@example.org/", "file:///tmp",
                                "https://example.org/?token=secret", "https://example.org/a/../b", "https://example.org/#x"}) {
            item.endpoint = url;
            QVERIFY(!item.validate());
        }
        item = remote(Provider::S3);
        QVERIFY(item.validate());
        item.region = "region\r\ninvalid";
        QVERIFY(!item.validate());
        item = remote(Provider::GoogleDrive);
        item.endpoint = "https://example.org/";
        QVERIFY(!item.validate());
        item = remote("unregistered");
        QVERIFY(!item.validate());
    }

    void negotiation() {
        StorageCapabilities report;
        report.features = {{List, Verified}, {Download, Advertised}, {RangeDownload, Advertised},
                           {AtomicRename, Advertised}, {Upload, Unsupported}, {RemoteChecksum, Unsupported},
                           {ResumableUpload, Advertised}, {ConditionalWrite, Advertised}, {CaseSensitive, Advertised}};
        QCOMPARE(report.support(QuotaQuery), Unknown);
        auto plan = report.negotiate({{List, Download}, {RangeDownload, QuotaQuery, ConditionalWrite,
            AtomicRename, ResumableUpload, RemoteChecksum, CaseSensitive}});
        QVERIFY(plan.ready());
        QVERIFY(plan.allows(RangeDownload));
        QCOMPARE(plan.fallback.size(), 6);
        QVERIFY(!plan.allows(ConditionalWrite));
        plan = report.negotiate({{List, Upload, Remove}, {Upload}});
        QVERIFY(!plan.ready());
        QCOMPARE(plan.missing.size(), 2);
        QVERIFY(!plan.allows(List));
        QVERIFY(plan.fallback.isEmpty());
        report.features[Upload] = Verified;
        QVERIFY(!report.negotiate({{ConditionalWrite}, {}}).ready());
        report.features[ConditionalWrite] = Verified;
        QVERIFY(report.negotiate({{ConditionalWrite}, {}}).allows(ConditionalWrite));
        report.expiry = QDeadlineTimer(0);
        QVERIFY(!report.negotiate({{ConditionalWrite}, {}}).ready());
    }

    void webDav() {
        MockNetwork network;
        network.answers = {{204, {}, {{"Allow", "get, PUT , MKCOL, DELETE, COPY, MOVE"}, {"DAV", "1,2"},
                                      {"ETag", "fake"}, {"Accept-Ranges", "bytes"}}},
                           {207, davXml}};
        StorageProbe probe(network, nullptr);
        std::optional<StorageProbe::Result> result;
        const auto item = remote(Provider::WebDav);
        probe.start(item, {}, [&](auto value) { result = value; });
        QTRY_VERIFY(result);
        QVERIFY(*result);
        QCOMPARE(network.requests.size(), 2);
        const auto &options = network.requests.first();
        QCOMPARE(options.attribute(QNetworkRequest::CustomVerbAttribute).toByteArray(), "OPTIONS");
        QCOMPARE(options.attribute(QNetworkRequest::RedirectPolicyAttribute).toInt(), int(QNetworkRequest::ManualRedirectPolicy));
        QCOMPARE(options.rawHeader("Authorization"), "Basic " + QByteArray("name:example-password").toBase64());
        const auto &propfind = network.requests.last();
        QCOMPARE(propfind.attribute(QNetworkRequest::CustomVerbAttribute).toByteArray(), "PROPFIND");
        QCOMPARE(propfind.rawHeader("Depth"), "0");
        QVERIFY(network.bodies.last().contains("quota-available-bytes"));
        const auto &report = **result;
        QCOMPARE(report.accountId, item.uuid);
        QVERIFY(report.checkedAt.isValid());
        QCOMPARE(report.availableBytes.value(), 9876543210ULL);
        QCOMPARE(report.support(QuotaQuery), Verified);
        QCOMPARE(report.support(ConditionalWrite), Unknown);
        QCOMPARE(report.support(AtomicRename), Unknown);
        QCOMPARE(report.support(RemoteChecksum), Unknown);
        QCOMPARE(report.support(RangeDownload), Advertised);
        QVERIFY(report.negotiate({{List, Upload, Download, MakeDirectory, Remove, ServerSideCopy}, {}}).ready());
    }

    void davReadOnly() {
        MockNetwork network;
        auto data = davXml;
        data.replace("</d:resourcetype>", "</d:resourcetype><d:current-user-privilege-set>"
                    "<d:privilege><d:read/></d:privilege></d:current-user-privilege-set>");
        network.answers = {{200, {}, {{"Allow", "GET, PUT, MKCOL, DELETE, COPY"}}}, {207, data}};
        StorageProbe probe(network, nullptr);
        std::optional<StorageProbe::Result> result;
        probe.start(remote(Provider::WebDav), {}, [&](auto value) { result = value; });
        QTRY_VERIFY(result);
        QVERIFY(*result);
        QCOMPARE((*result)->support(Download), Advertised);
        QCOMPARE((*result)->support(Upload), Unsupported);
        QCOMPARE((*result)->support(Remove), Unsupported);
        QVERIFY(!(*result)->negotiate({{Upload}, {}}).ready());
    }

    void davErrors() {
        for (const auto &answer : QList<Response>{{401, "secret"}, {403, "secret"}, {301, "secret", {{"Location", "https://example.org"}}},
                {200, "<html/>"}, {207, "<html/>"}, {207, davXml + "<broken>"},
                {207, QByteArray(davXml).replace("/dav/", "/other/")}, {207, QByteArray(300000, 'x')}}) {
            MockNetwork network;
            const bool optionsError = answer.status >= 300;
            if (!optionsError) network.answers << Response{405, {}};
            network.answers << answer;
            StorageProbe probe(network, nullptr);
            std::optional<StorageProbe::Result> result;
            probe.start(remote(Provider::WebDav), {}, [&](auto value) { result = value; });
            QTRY_VERIFY(result);
            QVERIFY(!*result);
            QVERIFY(!result->error().contains("secret"));
            QCOMPARE(network.requests.size(), optionsError ? 1 : 2);
        }
        MockNetwork network;
        network.answers = {{405, {}}, {207, QByteArray(davXml).replace("9876543210", "0")}};
        StorageProbe probe(network, nullptr);
        std::optional<StorageProbe::Result> result;
        probe.start(remote(Provider::WebDav), {}, [&](auto value) { result = value; });
        QTRY_VERIFY(result);
        QVERIFY(*result);
        QCOMPARE((*result)->availableBytes.value(), 0ULL);
        QCOMPARE((*result)->support(Upload), Unknown);
    }

    void s3() {
        const auto account = remote(Provider::S3);
        const auto req = s3ListRequest(account, QDateTime::fromString("2026-12-24T12:00:00Z", Qt::ISODate));
        QCOMPARE(req.url().query(), "list-type=2&max-keys=1");
        QCOMPARE(req.rawHeader("x-amz-date"), "20261224T120000Z");
        QVERIFY(req.rawHeader("Authorization").endsWith("d8acb6981858716596d0036557701da33d100c00cb53fb50d160d932854698ac"));
        MockNetwork network;
        network.answers = {{200, "<ListBucketResult><Name>test-bucket</Name></ListBucketResult>"}};
        StorageProbe probe(network, nullptr);
        std::optional<StorageProbe::Result> result;
        probe.start(account, {}, [&](auto value) { result = value; });
        QTRY_VERIFY(result);
        QVERIFY(*result);
        QCOMPARE((*result)->support(List), Verified);
        QCOMPARE((*result)->support(Upload), Unknown);
        QCOMPARE((*result)->support(ConditionalWrite), Unknown);
        QVERIFY(!network.requests.first().url().toString().contains(account.accessKeyId));
    }

    void driveServices() {
        for (const auto &provider : {Provider::GoogleDrive, Provider::OneDrive, Provider::Dropbox}) {
            MockNetwork network;
            AccessGrant access{"short-lived", {}};
            if (provider == Provider::GoogleDrive) {
                access.scopes = {"https://www.googleapis.com/auth/drive.file"};
                network.answers = {{200, "{\"kind\":\"drive#fileList\",\"files\":[]}"},
                                   {200, R"({"storageQuota":{"limit":"9000000000","usage":"2000000000"}})"}};
            } else if (provider == Provider::OneDrive) {
                access.scopes = {"Files.ReadWrite.AppFolder"};
                network.answers = {{200, R"({"value":[]})"}};
            } else {
                access.scopes = {"files.content.read"};
                network.answers = {{200, R"({"entries":[],"has_more":false})"}, {403, {}}};
            }
            StorageProbe probe(network, nullptr);
            std::optional<StorageProbe::Result> result;
            probe.start(remote(provider), access, [&](auto value) { result = value; });
            QTRY_VERIFY(result);
            QVERIFY(*result);
            QCOMPARE((*result)->support(List), Verified);
            QCOMPARE((*result)->support(Download), Advertised);
            QCOMPARE((*result)->support(ConditionalWrite), Unknown);
            for (const auto &request : std::as_const(network.requests)) {
                QCOMPARE(request.rawHeader("Authorization"), "Bearer short-lived");
                QVERIFY(!request.url().toString().contains("short-lived"));
            }
            if (provider == Provider::GoogleDrive) {
                QCOMPARE(network.requests.first().url().host(), "www.googleapis.com");
                QCOMPARE((*result)->availableBytes.value(), 7000000000ULL);
                QCOMPARE((*result)->support(QuotaQuery), Verified);
            } else if (provider == Provider::Dropbox) {
                QCOMPARE(network.requests.first().url().host(), "api.dropboxapi.com");
                QCOMPARE((*result)->support(QuotaQuery), Unsupported);
                QVERIFY(!(*result)->negotiate({{Upload}, {}}).ready());
                QCOMPARE(network.methods.first(), QNetworkAccessManager::PostOperation);
            } else {
                QCOMPARE(network.requests.size(), 1);
                QCOMPARE(network.requests.first().url().path(), "/v1.0/me/drive/special/approot/children");
                QCOMPARE((*result)->support(CaseSensitive), Unsupported);
            }
        }
    }

    void oauthRefresh() {
        for (const auto &provider : {Provider::GoogleDrive, Provider::OneDrive, Provider::Dropbox}) {
            MockNetwork network;
            network.answers = {{200, R"({"token_type":"Bearer","access_token":"access","refresh_token":"rotated","expires_in":3600})",
                                {{"Content-Type", "application/json"}}}};
            StorageOAuth oauth(network, nullptr);
            std::optional<std::expected<StorageOAuth::Tokens, QString>> result;
            auto item = remote(provider);
            if (provider == Provider::Dropbox) item.grantedScopes = {"files.content.read"};
            oauth.start(item, false, [&](auto value) { result = value; });
            QTRY_VERIFY(result);
            QVERIFY(*result);
            QCOMPARE((*result)->refreshToken, "rotated");
            QCOMPARE((*result)->access.token, "access");
            if (provider == Provider::Dropbox) {
                QVERIFY((*result)->access.scopes.contains("files.content.read"));
                QVERIFY(!(*result)->access.scopes.contains("files.content.write"));
            }
            QCOMPARE(network.requests.size(), 1);
            QVERIFY(!network.requests.first().url().toString().contains("old-refresh"));
            const QUrlQuery body(QString::fromUtf8(network.bodies.first()));
            QCOMPARE(body.queryItemValue("grant_type"), "refresh_token");
            QCOMPARE(body.queryItemValue("refresh_token"), "old-refresh");
            QCOMPARE(body.queryItemValue("client_id"), "desktop-client");
            QCOMPARE(body.hasQueryItem("client_secret"), provider == Provider::GoogleDrive);
        }
    }

    void missingCredentials() {
        MockNetwork network;
        StorageOAuth oauth(network, nullptr);
        auto account = remote(Provider::GoogleDrive);
        account.clientSecret.clear();
        std::optional<std::expected<StorageOAuth::Tokens, QString>> result;
        oauth.start(account, true, [&](auto value) { result = value; });
        QVERIFY(result && !*result);
        QVERIFY(result->error().contains("Client Secret"));
        QVERIFY(network.requests.isEmpty());
        QVERIFY(!oauth.findChild<QOAuthHttpServerReplyHandler *>());
    }

    void browserAuthorization() {
        QDesktopServices::setUrlHandler("https", this, "captureBrowser");
        MockNetwork network;
        network.answers = {{200, R"({"token_type":"Bearer","access_token":"access","refresh_token":"first","expires_in":3600})",
                            {{"Content-Type", "application/json"}}}};
        StorageOAuth oauth(network, nullptr);
        std::optional<std::expected<StorageOAuth::Tokens, QString>> result;
        auto item = remote(Provider::GoogleDrive);
        item.refreshToken.clear();
        oauth.start(item, true, [&](auto value) { result = value; });
        auto *handler = oauth.findChild<QOAuthHttpServerReplyHandler *>();
        QVERIFY(handler && handler->isListening());
        QCOMPARE(browser.host(), "accounts.google.com");
        const QUrlQuery query(browser);
        QCOMPARE(query.queryItemValue("access_type"), "offline");
        QCOMPARE(query.queryItemValue("code_challenge_method"), "S256");
        QVERIFY(!query.queryItemValue("state").isEmpty());
        QVERIFY(!browser.toString().contains(item.clientSecret));
        handler->callbackReceived({{"state", query.queryItemValue("state")}, {"code", "test-code"}});
        QTRY_VERIFY(result);
        QVERIFY(*result);
        QCOMPARE((*result)->refreshToken, "first");
        QVERIFY(!handler->isListening());
        QCOMPARE(network.requests.first().url().host(), "oauth2.googleapis.com");
        QVERIFY(network.bodies.first().contains("code_verifier="));
    }

    void cancellation() {
        QTemporaryDir dir;
        StorageManager manager(QDir(dir.path()));
        manager.save(local(dir.path()));
        const auto id = manager.defaultAccountId();
        QSignalSpy finished(&manager, &StorageManager::finished);
        QVERIFY(manager.check(id));
        manager.cancel();
        QCOMPARE(finished.size(), 1);
        QVERIFY(!finished.first()[1].toString().isEmpty());
        QVERIFY(!manager.capabilities(id));
        QVERIFY(manager.check(id));
        QTRY_COMPARE(finished.size(), 2);
        QVERIFY(finished.last()[1].toString().isEmpty());
        QVERIFY(manager.capabilities(id));
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    }

    void dialog() {
        QTemporaryDir dir;
        StorageManager manager(QDir(dir.path()));
        StorageAccountsDialog window(manager);
        window.show();
        auto *add = window.findChild<QPushButton *>("addStorage");
        auto *check = window.findChild<QPushButton *>("checkStorage");
        QVERIFY(add && check);
        QVERIFY(!check->isEnabled());
        add->click();
        QPointer<QDialog> editor = window.findChild<QDialog *>("storageAccountEditor");
        QVERIFY(editor);
        auto *providers = editor->findChild<QComboBox *>("storageProvider");
        auto *path = editor->findChild<QLineEdit *>("storagePath");
        auto *password = editor->findChild<QLineEdit *>("storagePassword");
        QVERIFY(providers && path && password);
        QCOMPARE(providers->count(), 6);
        QCOMPARE(password->echoMode(), QLineEdit::Password);
        QVERIFY(!path->isVisible() && password->isVisible());
        providers->setCurrentIndex(providers->findData(Provider::Local));
        QVERIFY(path->isVisible() && !password->isVisible());
        editor->findChild<QLineEdit *>("storageName")->setText("NAS 备份");
        path->setText(dir.path());
        editor->findChild<QPushButton *>("saveStorage")->click();
        QTRY_VERIFY(!editor);
        QVERIFY(check->isEnabled());
        check->click();
        QTRY_VERIFY(!manager.busy());
        auto *table = window.findChild<QTreeWidget *>("storageFeatures");
        QVERIFY(table->isVisible());
        QCOMPARE(table->topLevelItemCount(), 13);
        if (qEnvironmentVariableIsSet("ZML_STORAGE_SCREENSHOT"))
            QVERIFY(window.grab().save(qEnvironmentVariable("ZML_STORAGE_SCREENSHOT")));
        window.close();
    }
};

QTEST_MAIN(StorageTest)
#include "StorageTest.moc"
