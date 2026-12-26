#include "AppContext/ServerStatus.hpp"
#include "Gui/ServerDialog.hpp"
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QNetworkDatagram>
#include <QUdpSocket>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QtTest>

namespace {
QByteArray frame(QByteArray json) {
    auto length = [](int n) {
        QByteArray bytes;
        if (n >= 128) {
            bytes += char(128 + (n & 127));
            n >>= 7;
        }
        return bytes + char(n);
    };
    const auto packet = QByteArray(1, '\0') + length(json.size()) + json;
    return length(packet.size()) + packet;
}

QString address(const QTcpServer &server) {
    return QString("127.0.0.1:%1").arg(server.serverPort());
}
}

class ServerStatusTest final : public QObject {
    Q_OBJECT
private slots:
    void fromBookmark() {
        QTemporaryDir dir;
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        ServerBookmarks bookmarks(QDir(dir.path()));
        QVERIFY(bookmarks.save({{"本地", address(server)}}));
        ServerDialog dialog(QDir(dir.path()));
        dialog.show();
        auto *button = dialog.findChild<QPushButton *>("queryServerStatus");
        auto *status = dialog.findChild<QLabel *>("serverStatusResult");
        auto *input = dialog.findChild<QLineEdit *>("serverAddress");
        QVERIFY(button && status && input);
        QVERIFY(!dialog.findChild<QPushButton *>("joinServer")->isEnabled());
        QCOMPARE(input->text(), address(server));
        QTest::qWait(50);
        QVERIFY(!server.hasPendingConnections());
        QTest::mouseClick(button, Qt::LeftButton);
        QTRY_VERIFY(server.hasPendingConnections());
        auto *peer = server.nextPendingConnection();
        const QByteArray request = QByteArray::fromHex("1300ffffffff0f09") + "127.0.0.1" +
            char(server.serverPort() >> 8) + char(server.serverPort()) +
            QByteArray::fromHex("01010009010000000000000000");
        QTRY_COMPARE(peer->bytesAvailable(), request.size());
        QCOMPARE(peer->readAll(), request);
        const auto reply = frame(R"({"version":{"name":"1.21.5"},"players":{"online":7,"max":42,"sample":[{"name":"hidden"}]},"description":{"text":"§a欢迎","extra":[" <b>Hi</b>",{"text":"!"}]}})");
        peer->write(reply.first(1));
        QTest::qWait(20);
        QVERIFY(status->text().contains("正在查询"));
        peer->write(reply.sliced(1, 5));
        QTest::qWait(20);
        QVERIFY(status->text().contains("正在查询"));
        peer->write(reply.sliced(6) + QByteArray::fromHex("09010000000000000000"));
        QTRY_VERIFY(status->text().contains("在线 7 / 42"));
        QVERIFY(status->text().contains("1.21.5"));
        QVERIFY(status->text().contains("欢迎 <b>Hi</b>!"));
        QCOMPARE(status->textFormat(), Qt::PlainText);
        QVERIFY(!status->text().contains("hidden"));
        QVERIFY(!status->text().contains("§"));
        input->setText("bad host");
        QVERIFY(!status->text().contains("42"));
        button->click();
        QVERIFY(status->text().contains("请输入"));
        QVERIFY(bookmarks.load());
        QCOMPARE(bookmarks.entries().first().address, address(server));
    }

    void missingPlayers() {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        ServerStatusQuery query;
        QSignalSpy success(&query, &ServerStatusQuery::succeeded);
        query.start(address(server));
        QTRY_VERIFY(server.hasPendingConnections());
        server.nextPendingConnection()->write(frame(R"({"description":["§6hello",{"text":"!"}]})"));
        QTRY_COMPARE(success.size(), 1);
        const auto result = success.first().first().value<ServerStatus>();
        QCOMPARE(result.online, -1);
        QCOMPARE(result.maximum, -1);
        QCOMPARE(result.motd, "hello!");
    }

    void srvLookup() {
        QTcpServer server;
        QUdpSocket dns;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        QVERIFY(dns.bind(QHostAddress::LocalHost, 0));
        ServerStatusQuery query;
        query.useLoopbackDns(dns.localPort());
        QSignalSpy success(&query, &ServerStatusQuery::succeeded);
        query.start("game.localhost");
        QTRY_VERIFY_WITH_TIMEOUT(dns.hasPendingDatagrams(), 2000);
        const auto request = dns.receiveDatagram();
        const auto data = request.data();
        const int end = data.indexOf('\0', 12) + 5;
        QVERIFY(end > 16 && data.size() >= end);
        QVERIFY(data.mid(12, end - 12).toLower().contains("_minecraft"));
        const auto answer = data.left(2) + QByteArray::fromHex("81800001000100000000") +
            data.mid(12, end - 12) + QByteArray::fromHex("c00c002100010000003c001100000000") +
            char(server.serverPort() >> 8) + char(server.serverPort()) + "\x09localhost" + '\0';
        QCOMPARE(dns.writeDatagram(answer, request.senderAddress(), request.senderPort()), answer.size());
        QTRY_VERIFY_WITH_TIMEOUT(server.hasPendingConnections(), 2500);
        auto *peer = server.nextPendingConnection();
        QTRY_VERIFY(peer->bytesAvailable() > 0);
        QVERIFY(peer->readAll().contains("game.localhost"));
        peer->write(frame(R"({"description":"SRV"})"));
        QTRY_COMPARE(success.size(), 1);
    }

    void ipv6() {
        QTcpServer server;
        if (!server.listen(QHostAddress::LocalHostIPv6)) QSKIP("No IPv6 loopback");
        ServerStatusQuery query;
        QSignalSpy success(&query, &ServerStatusQuery::succeeded);
        query.start(QString("[::1]:%1").arg(server.serverPort()));
        QTRY_VERIFY(server.hasPendingConnections());
        auto *peer = server.nextPendingConnection();
        QTRY_VERIFY(peer->bytesAvailable() > 0);
        QVERIFY(peer->readAll().contains("::1"));
        peer->write(frame(R"({"description":"IPv6"})"));
        QTRY_COMPARE(success.size(), 1);
    }

    void invalid_data() {
        QTest::addColumn<QByteArray>("reply");
        QTest::newRow("invalid-json") << frame("123");
        QTest::newRow("empty") << frame("{}");
        QTest::newRow("bad-utf8") << frame("{\"description\":\"\xff\"}");
        QTest::newRow("frame-too-large") << QByteArray::fromHex("ffffff7f");
        QTest::newRow("wrong-id") << QByteArray::fromHex("0401027b7d");
        QTest::newRow("truncated-string") << QByteArray::fromHex("0400037b7d");
        QTest::newRow("zero-length") << QByteArray::fromHex("00");
    }

    void invalid() {
        QFETCH(QByteArray, reply);
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        ServerStatusQuery query;
        QSignalSpy error(&query, &ServerStatusQuery::failed);
        QSignalSpy success(&query, &ServerStatusQuery::succeeded);
        query.start(address(server));
        QTRY_VERIFY(server.hasPendingConnections());
        server.nextPendingConnection()->write(reply);
        QTRY_COMPARE_WITH_TIMEOUT(error.size(), 1, 1000);
        QVERIFY(error.first().first().toString().contains("无效"));
        QVERIFY(success.isEmpty());
    }

    void cancelAndEdit() {
        QTemporaryDir dir;
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        ServerDialog dialog(QDir(dir.path()));
        dialog.show();
        auto *button = dialog.findChild<QPushButton *>("queryServerStatus");
        auto *status = dialog.findChild<QLabel *>("serverStatusResult");
        auto *input = dialog.findChild<QLineEdit *>("serverAddress");
        for (bool cancel : {true, false}) {
            input->setText(address(server));
            button->click();
            QTRY_VERIFY(server.hasPendingConnections());
            auto *peer = server.nextPendingConnection();
            if (cancel) button->click();
            else input->setText("other.test");
            peer->write(frame(R"({"description":"过时结果"})"));
            QTRY_COMPARE(peer->state(), QAbstractSocket::UnconnectedState);
            QVERIFY(!status->text().contains("过时结果"));
            QCOMPARE(button->text(), "查询状态");
        }
        QVERIFY(!QFileInfo::exists(dir.filePath("servers.json")));
    }

    void timeout() {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        ServerStatusQuery query;
        QSignalSpy error(&query, &ServerStatusQuery::failed);
        query.start(address(server));
        QTRY_VERIFY(server.hasPendingConnections());
        QTRY_COMPARE_WITH_TIMEOUT(error.size(), 1, 7500);
        QVERIFY(error.first().first().toString().contains("超时"));
    }
};

QTEST_MAIN(ServerStatusTest)
#include "ServerStatusTest.moc"
