#include "AppContext/ConfigManager.hpp"
#include "CloudStorage/StorageManager.hpp"

#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

using namespace zml::storage;

class KeychainTest : public QObject {
    Q_OBJECT
private slots:
    void roundTrip() {
        QVERIFY(qEnvironmentVariable("ZML_TEST_KEYCHAIN") == "isolated");
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        StorageManager manager(QDir(dir.path()));
        QSignalSpy done(&manager, &StorageManager::finished);
        const auto file = dir.filePath("storageAccounts.json");
        StorageAccount dav;
        dav.name = "NAS";
        dav.provider = Provider::WebDav;
        dav.endpoint = "https://example.org/dav/";
        dav.username = "user";
        dav.password = "example-password";
        QVERIFY(manager.save(dav));
        QVERIFY(manager.busy());
        QVERIFY(!manager.save(dav));
        QTRY_COMPARE(done.size(), 1);
        QVERIFY2(done.last()[1].toString().isEmpty(), qPrintable(done.last()[1].toString()));
        QVERIFY(manager.accounts().first().password.isEmpty());
        const auto id = manager.defaultAccountId();
        QVERIFY(!id.isNull());
        StorageAccount s3;
        s3.name = "S3";
        s3.provider = Provider::S3;
        s3.endpoint = "https://storage.example.org/bucket";
        s3.region = "us-east-1";
        s3.accessKeyId = "example-id";
        s3.secretAccessKey = "example-secret";
        QVERIFY(manager.save(s3));
        QTRY_COMPARE(done.size(), 2);
        QVERIFY(done.last()[1].toString().isEmpty());
        StorageAccount google;
        google.name = "Google";
        google.provider = Provider::GoogleDrive;
        google.clientId = "example-app";
        google.clientSecret = "example-app-secret";
        google.refreshToken = "example-refresh-token";
        QVERIFY(manager.save(google));
        QTRY_COMPARE(done.size(), 3);
        QVERIFY(done.last()[1].toString().isEmpty());
        auto item = manager.accounts().first();
        item.name = "NAS 2";
        manager.save(item);
        QTRY_COMPARE(done.size(), 4);
        QVERIFY(done.last()[1].toString().isEmpty());

        QFile json(file);
        QVERIFY(json.open(QIODevice::ReadOnly));
        const auto bytes = json.readAll();
        json.close();
        for (const auto &secret : {dav.password, s3.accessKeyId, s3.secretAccessKey, google.clientSecret, google.refreshToken})
            QVERIFY(!bytes.contains(secret.toUtf8()));
        for (auto *key : {"password", "accessKeyId", "secretAccessKey", "clientSecret", "refreshToken", "accessToken"})
            QVERIFY(!bytes.contains(key));

        QList<StorageAccount> loaded;
        ArrayConfigManager<StorageAccount> config(file, loaded);
        int reads = 0;
        const auto read = [&](bool ok, const QString &error) {
            ++reads;
            QVERIFY2(ok, qPrintable(error));
        };
        config.readAsync(read);
        QTRY_COMPARE(reads, 1);
        QCOMPARE(loaded.size(), 3);
        QCOMPARE(loaded.first().uuid, id);
        QCOMPARE(loaded.first().password, dav.password);
        QCOMPARE(loaded[1].accessKeyId, s3.accessKeyId);
        QCOMPARE(loaded[1].secretAccessKey, s3.secretAccessKey);
        QCOMPARE(loaded[2].clientSecret, google.clientSecret);
        QCOMPARE(loaded[2].refreshToken, google.refreshToken);

        item.endpoint = "https://different.example.org/";
        manager.save(item);
        QCOMPARE(done.size(), 5);
        QVERIFY(!done.last()[1].toString().isEmpty());
        item.password = "other-password";
        manager.save(item);
        QTRY_COMPARE(done.size(), 6);
        QVERIFY(done.last()[1].toString().isEmpty());
        for (const auto &entry : manager.accounts()) {
            QVERIFY(manager.remove(entry.uuid));
            QTRY_VERIFY(!manager.busy());
            QVERIFY(done.last()[1].toString().isEmpty());
        }
        // 用旧元数据读取，验证旧地址和已删除账号的密钥均被清理。
        QVERIFY(json.open(QIODevice::WriteOnly));
        QCOMPARE(json.write(bytes), bytes.size());
        json.close();
        config.readAsync(read);
        QTRY_COMPARE(reads, 2);
        QCOMPARE(loaded.size(), 3);
        QVERIFY(loaded.first().password.isEmpty());
        QVERIFY(loaded[1].accessKeyId.isEmpty() && loaded[1].secretAccessKey.isEmpty());
        QVERIFY(loaded[2].clientSecret.isEmpty() && loaded[2].refreshToken.isEmpty());
    }

    void unavailable() {
        QVERIFY(qEnvironmentVariable("ZML_TEST_KEYCHAIN") == "unavailable");
        QTemporaryDir dir;
        StorageManager manager(QDir(dir.path()));
        QSignalSpy done(&manager, &StorageManager::finished);
        StorageAccount dav;
        dav.name = "NAS";
        dav.provider = Provider::WebDav;
        dav.endpoint = "https://example.org/dav/";
        dav.username = "user";
        dav.password = "example-password";
        manager.save(dav);
        QTRY_COMPARE(done.size(), 1);
        QVERIFY(!done.last()[1].toString().isEmpty());
        QVERIFY(manager.accounts().isEmpty());
        QVERIFY(!QFile::exists(dir.filePath("storageAccounts.json")));
    }
};

QTEST_GUILESS_MAIN(KeychainTest)
#include "KeychainTest.moc"
