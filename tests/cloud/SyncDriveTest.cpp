#include "MockNetwork.hpp"
#include "../../src/CloudStorage/Sync_p.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QTest>
#include <QUrlQuery>

using namespace zml::storage;
using namespace zml::storage::testing;
namespace wire = zml::storage::sync;

namespace {
QByteArray json(const QJsonObject &obj) { return QJsonDocument(obj).toJson(QJsonDocument::Compact); }
QJsonObject object(const QByteArray &data) { return QJsonDocument::fromJson(data).object(); }
const auto channel = QUuid::createUuid();
const QString folder = "zml-sync-v1-" + channel.toString(QUuid::Id128);
const QByteArray content = QByteArray("part\0data", 9);
const QString key = "b-" + wire::sha256(content);
const QString revision = "r-" + wire::sha256("{}") + ".json";
const QByteArray bearer = "Bearer temporary-test-value";
const QJsonObject googleRoot{{"id", "dir_1"}, {"name", folder}, {"mimeType", "application/vnd.google-apps.folder"}};
const QJsonObject graphRoot{{"id", "dir!1"}, {"name", folder}, {"folder", QJsonObject{}}};

struct Fixture {
    SyncProgress progress;
    MockNetwork network;
    std::unique_ptr<wire::Store> store;
    explicit Fixture(const QString &provider) {
        store = wire::openStore({{}, provider, {}, {}, bearer, {}}, channel, progress, &network);
    }
    void reply(const QJsonObject &body, int status = 200) { network.answers << Response{status, json(body)}; }
    void verify() const {
        QVERIFY(network.answers.isEmpty());
        for (const auto &request : network.requests) {
            QCOMPARE(request.url().scheme(), "https");
            QCOMPARE(request.attribute(QNetworkRequest::RedirectPolicyAttribute).toInt(), int(QNetworkRequest::ManualRedirectPolicy));
            QCOMPARE(request.attribute(QNetworkRequest::CookieSaveControlAttribute).toInt(), int(QNetworkRequest::Manual));
            QCOMPARE(request.attribute(QNetworkRequest::CookieLoadControlAttribute).toInt(), int(QNetworkRequest::Manual));
            QVERIFY(!request.url().toEncoded().contains("temporary-test-value"));
            if (request.url().host().endsWith(".1drv.com")) QVERIFY(!request.hasRawHeader("Authorization"));
            else QCOMPARE(request.rawHeader("Authorization"), bearer);
        }
    }
};
} // namespace

class SyncDriveTest final : public QObject {
    Q_OBJECT
private slots:
    void google() {
        Fixture f(Provider::GoogleDrive);
        f.reply({{"files", QJsonArray{}}});
        QVERIFY(!f.store->list().exists);
        f.reply(googleRoot);
        f.store->createFolder();
        const auto dir = object(f.network.bodies.last());
        QCOMPARE(dir.value("parents").toArray(), QJsonArray{"root"});
        QCOMPARE(dir.value("name"), folder);
        f.reply({{"id", "part-1"}, {"name", key}, {"size", QString::number(content.size())}});
        f.store->create(key, content);
        const auto upload = f.network.requests.last();
        QCOMPARE(upload.url().path(), "/upload/drive/v3/files");
        QCOMPARE(QUrlQuery(upload.url()).queryItemValue("uploadType"), "multipart");
        QVERIFY(upload.rawHeader("Content-Type").startsWith("multipart/related; boundary="));
        const auto body = f.network.bodies.last();
        QVERIFY(body.contains(key.toLatin1()) && body.contains("dir_1") && body.contains(content));
        QVERIFY_EXCEPTION_THROWN(f.store->create(key, content), wire::Error);

        f.reply({{"files", QJsonArray{googleRoot}}});
        f.reply({{"files", QJsonArray{QJsonObject{{"id", "part-1"}, {"name", key}}}}, {"nextPageToken", "a+b/=&"}});
        f.reply({{"files", QJsonArray{QJsonObject{{"id", "rev_1"}, {"name", revision}}}}});
        const auto inventory = f.store->list();
        QVERIFY(inventory.exists && inventory.keys == QSet<QString>({key, revision}));
        QCOMPARE(QUrlQuery(f.network.requests.last().url()).queryItemValue("pageToken", QUrl::FullyDecoded), "a+b/=&");
        QVERIFY(f.network.requests.last().url().toEncoded().contains("%2B"));
        f.network.answers << Response{200, content};
        QCOMPARE(f.store->read(key, 100), content);
        QCOMPARE(f.network.requests.last().url().path(), "/drive/v3/files/part-1");
        QCOMPARE(QUrlQuery(f.network.requests.last().url()).queryItemValue("alt"), "media");
        f.verify();
    }

    void graph() {
        Fixture f(Provider::OneDrive);
        f.reply({{"value", QJsonArray{}}});
        QVERIFY(!f.store->list().exists);
        f.reply(graphRoot, 201);
        f.store->createFolder();
        QCOMPARE(object(f.network.bodies.last()).value("@microsoft.graph.conflictBehavior"), "fail");
        f.reply({{"id", "part!2"}, {"name", key}, {"size", content.size()}}, 201);
        f.store->create(key, content);
        QCOMPARE(f.network.methods.last(), QNetworkAccessManager::PutOperation);
        QCOMPARE(f.network.requests.last().rawHeader("If-None-Match"), "*");
        QCOMPARE(f.network.bodies.last(), content);
        f.reply({{"value", QJsonArray{graphRoot}}});
        const QString next = "https://graph.microsoft.com/v1.0/me/drive/items/dir!1/children?$skiptoken=page2";
        f.reply({{"value", QJsonArray{}}, {"@odata.nextLink", next}});
        f.reply({{"value", QJsonArray{QJsonObject{{"id", "part!2"}, {"name", key}, {"file", QJsonObject{}}}}}});
        QCOMPARE(f.store->list().keys, QSet<QString>{key});
        QCOMPARE(f.network.requests.last().url(), QUrl(next));
        f.network.answers << Response{302, {}, {{"Location", "https://files.1drv.com/download?t=test"}}}
                          << Response{200, content};
        QCOMPARE(f.store->read(key, 100), content);
        QVERIFY(!f.network.requests.last().hasRawHeader("Authorization"));
        for (const auto &url : {"https://files.1drv.com.example.org/file", "http://files.1drv.com/file",
                                "https://user@files.1drv.com/file", "https://files.1drv.com:444/file"}) {
            const auto before = f.network.requests.size();
            f.network.answers << Response{302, {}, {{"Location", url}}};
            QVERIFY_EXCEPTION_THROWN(f.store->read(key, 100), wire::Error);
            QCOMPARE(f.network.requests.size(), before + 1);
        }
        f.verify();
    }

    void dropbox() {
        Fixture f(Provider::Dropbox);
        f.network.answers << Response{409, R"({"error":{".tag":"path","path":{".tag":"not_found"}}})"};
        QVERIFY(!f.store->list().exists);
        f.reply({{"metadata", QJsonObject{{"name", folder}}}});
        f.store->createFolder();
        QCOMPARE(object(f.network.bodies.last()).value("autorename"), false);
        f.reply({{"name", key}, {"size", content.size()}});
        f.store->create(key, content);
        QCOMPARE(f.network.requests.last().url().host(), "content.dropboxapi.com");
        const auto args = object(f.network.requests.last().rawHeader("Dropbox-API-Arg"));
        QCOMPARE(args.value("path"), "/" + folder + "/" + key);
        QCOMPARE(args.value("mode"), "add");
        QCOMPARE(args.value("autorename"), false);
        QCOMPARE(args.value("strict_conflict"), true);
        QCOMPARE(f.network.bodies.last(), content);
        f.reply({{"entries", QJsonArray{}}, {"has_more", true}, {"cursor", "page2"}});
        f.reply({{"entries", QJsonArray{QJsonObject{{"name", key}, {".tag", "file"}}}}, {"has_more", false}});
        QCOMPARE(f.store->list().keys, QSet<QString>{key});
        QCOMPARE(f.network.requests.last().url().path(), "/2/files/list_folder/continue");
        QCOMPARE(object(f.network.bodies.last()).value("cursor"), "page2");
        f.network.answers << Response{200, content};
        QCOMPARE(f.store->read(key, 100), content);
        QCOMPARE(f.network.requests.last().url().path(), "/2/files/download");
        QVERIFY(f.network.bodies.last().isEmpty());
        QVERIFY(!f.network.requests.last().hasRawHeader("Content-Type"));
        f.verify();
    }

    void rejectIncompleteOrAmbiguousListings() {
        Fixture google(Provider::GoogleDrive);
        google.reply({{"files", QJsonArray{googleRoot, googleRoot}}});
        QVERIFY_EXCEPTION_THROWN(google.store->list(), wire::Error);
        google.reply({{"files", QJsonArray{}}, {"incompleteSearch", true}});
        QVERIFY_EXCEPTION_THROWN(google.store->list(), wire::Error);
        google.verify();
        Fixture graph(Provider::OneDrive);
        graph.reply({{"value", QJsonArray{}}, {"@odata.nextLink", "https://example.org/v1.0/items"}});
        QVERIFY_EXCEPTION_THROWN(graph.store->list(), wire::Error);
        QCOMPARE(graph.network.requests.size(), 1);
        graph.verify();
        Fixture dropbox(Provider::Dropbox);
        dropbox.reply({{"entries", QJsonArray{}}, {"has_more", true}});
        QVERIFY_EXCEPTION_THROWN(dropbox.store->list(), wire::Error);
        dropbox.network.answers << Response{409, "not a path/not_found response"};
        QVERIFY_EXCEPTION_THROWN(dropbox.store->list(), wire::Error);
        dropbox.verify();
    }

    void rejectResponsesAndMissingPermissions() {
        Fixture f(Provider::Dropbox);
        for (int status : {401, 403, 409, 412, 429, 500}) {
            f.network.answers << Response{status, "private response"};
            try { f.store->create(key, content); QFAIL("expected rejection"); }
            catch (const wire::Error &error) {
                QVERIFY(!error.message.contains("private") && !error.message.contains("temporary-test-value"));
            }
        }
        f.network.answers << Response{200, content};
        QVERIFY_EXCEPTION_THROWN(f.store->read(key, content.size() - 1), wire::Error);
        f.verify();
        using enum Capability;
        StorageCapabilities caps;
        caps.features[List] = Support::Verified;
        QVERIFY_EXCEPTION_THROWN(wire::negotiate(caps, false, false), wire::Error);
        caps.features[Download] = Support::Advertised;
        wire::negotiate(caps, false, false);
        QVERIFY_EXCEPTION_THROWN(wire::negotiate(caps, true, false), wire::Error);
        caps.features[Upload] = Support::Advertised;
        QVERIFY_EXCEPTION_THROWN(wire::negotiate(caps, true, true), wire::Error);
        caps.features[MakeDirectory] = Support::Advertised;
        wire::negotiate(caps, true, true);
    }
};
QTEST_GUILESS_MAIN(SyncDriveTest)
#include "SyncDriveTest.moc"
