#include "Account/OAuth.hpp"
#include "Account/SkinService.hpp"
#include "TestHttpServer.hpp"
#include <QBuffer>
#include <QComboBox>
#include <QFileDialog>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QtTest>

namespace {
QByteArray png(int height = 64) {
    QImage image(64, height, QImage::Format_RGBA8888);
    image.fill(QColor(96, 174, 220));
    image.setText("Comment", "private-note");
    QBuffer buffer;
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "png");
    return buffer.data();
}

QByteArray profile() {
    return R"({"id":"00112233445566778899aabbccddeeff","name":"LocalPlayer","skins":[{"state":"ACTIVE","variant":"SLIM","url":"http://textures.minecraft.net/texture/0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"}]})";
}

void answer(QMessageBox::StandardButton button) {
    QTimer::singleShot(0, qApp, [button] {
        auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
        QVERIFY(box);
        QCOMPARE(box->defaultButton(), box->button(QMessageBox::No));
        box->button(button)->click();
    });
}

void chooseFile(const QString &path) {
    QTimer::singleShot(0, qApp, [path] {
        auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
        QVERIFY(dialog);
        dialog->selectFile(path);
        static_cast<QDialog *>(dialog)->accept();
    });
}
}

class SkinTest final : public QObject {
    Q_OBJECT
    MicrosoftOnlineProfile player;
private slots:
    void initTestCase() {
        QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
        TestHttpServer api;
        QVERIFY(api.listen(QHostAddress::LocalHost));
        api.respond = [](const ApiRequest &req) -> ApiResponse {
            if (req.path == "/xbl" || req.path == "/xsts")
                return {200, R"({"Token":"local-token","DisplayClaims":{"xui":[{"uhs":"123","xid":"42"}]}})"};
            if (req.path == "/login") return {200, R"({"access_token":"test-game-only","expires_in":3600})"};
            if (req.path == "/owned") return {200, R"({"items":[{"name":"game_minecraft"}]})"};
            if (req.path == "/profile") return {200, profile()};
            return {404};
        };
        MinecraftAuthSession session;
        session.setEndpoints({api.url("/ms"), api.url("/xbl"), api.url("/xsts"),
                              api.url("/login"), api.url("/owned"), api.url("/profile")});
        QSignalSpy complete(&session, &MinecraftAuthSession::authenticated);
        session.exchangeMicrosoftTokens("mock-refresh", "mock-ms");
        QTRY_COMPARE_WITH_TIMEOUT(complete.count(), 1, 5000);
        player = complete.first().first().value<MicrosoftOnlineProfile>();
        QVERIFY(player.launchAccount());
    }

    void loginTexture() {
        TestHttpServer api;
        QVERIFY(api.listen(QHostAddress::LocalHost));
        api.respond = [](const ApiRequest &) -> ApiResponse { return {200, png(), "image/png"}; };
        SkinService service;
        service.useLoopback(api.serverPort());
        QSignalSpy loaded(&service, &SkinService::loaded);
        service.loadTexture(player.skins);
        QTRY_COMPARE(loaded.size(), 1);
        QCOMPARE(loaded.first().first().value<QImage>().size(), QSize(64, 64));
        QCOMPARE(api.requests.size(), 1);
        QVERIFY(api.requests.first().path.startsWith("/texture/"));
        QVERIFY(!api.requests.first().headers.toLower().contains("authorization"));
    }

    void validation() {
        QVERIFY(SkinService::decode(png(32)));
        QVERIFY(SkinService::decode(png(64)));
        QVERIFY(!SkinService::decode(png(128)));
        QVERIFY(!SkinService::decode("not an image"));
        QVERIFY(!SkinService::decode(png() + QByteArray(SkinService::maxPngSize, 'x')));
        TestHttpServer api;
        QVERIFY(api.listen(QHostAddress::LocalHost));
        SkinService service;
        service.useLoopback(api.serverPort());
        QSignalSpy error(&service, &SkinService::failed);
        service.load({});
        service.reset({});
        service.upload({}, QImage::fromData(png()), false);
        service.upload(*player.launchAccount(), QImage::fromData(png(32)), true);
        QCOMPARE(error.count(), 4);
        QVERIFY(api.requests.isEmpty());
    }

    void rejected_data() {
        QTest::addColumn<int>("code");
        QTest::addColumn<QByteArray>("body");
        QTest::newRow("auth") << 401 << QByteArray("test-game-only");
        QTest::newRow("permissions") << 403 << QByteArray("test-game-only");
        QTest::newRow("rate-limit") << 429 << QByteArray("test-game-only");
        QTest::newRow("redirect") << 302 << QByteArray();
        QTest::newRow("wrong-player") << 200 << profile().replace("0011", "1212");
        QTest::newRow("unsafe-texture") << 200 << profile().replace("textures.minecraft.net", "textures.minecraft.net.bad");
        QTest::newRow("oversized") << 200 << QByteArray(256 * 1024, ' ');
    }

    void rejected() {
        QFETCH(int, code);
        QFETCH(QByteArray, body);
        TestHttpServer api;
        QVERIFY(api.listen(QHostAddress::LocalHost));
        api.respond = [&](const ApiRequest &) -> ApiResponse {
            return {code, body, "application/json", "Location: " + api.url("/forbidden").toEncoded() + "\r\n"};
        };
        SkinService service;
        service.useLoopback(api.serverPort());
        QSignalSpy failure(&service, &SkinService::failed);
        service.load(*player.launchAccount());
        QTRY_COMPARE_WITH_TIMEOUT(failure.count(), 1, 2500);
        QCOMPARE(api.requests.count(), 1);
        QVERIFY(!failure.first().first().toString().contains("test-game-only"));
    }

    void cancel() {
        TestHttpServer api;
        QVERIFY(api.listen(QHostAddress::LocalHost));
        api.respond = [](const ApiRequest &) -> ApiResponse { return {403, {}, "application/json", {}, 100}; };
        SkinService service;
        service.useLoopback(api.serverPort());
        QSignalSpy failure(&service, &SkinService::failed);
        service.load(*player.launchAccount());
        QTRY_COMPARE(api.requests.size(), 1);
        service.cancel();
        QTest::qWait(150);
        QVERIFY(failure.isEmpty());
    }
};

QTEST_MAIN(SkinTest)
#include "SkinTest.moc"
