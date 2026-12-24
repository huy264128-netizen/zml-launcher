#include "IO/PacketStream.hpp"

#include <QBuffer>
#include <QtTest>

using namespace zml::io;

namespace {
auto bytes(const QByteArray &data) {
    return std::as_bytes(std::span(data.constData(), std::size_t(data.size())));
}

QByteArray flatten(const Packet &packet) {
    QByteArray result;
    for (auto part : packet)
        result.append(reinterpret_cast<const char *>(part.data()), qsizetype(part.size()));
    return result;
}

class ShortDevice final : public QIODevice {
public:
    QByteArray data;
    qint64 limit = -1;
    bool isSequential() const override { return true; }
    qint64 readData(char *out, qint64 size) override {
        const auto n = std::min({size, limit, qint64(data.size())});
        if (n > 0) {
            std::copy_n(data.constData(), n, out);
            data.remove(0, n);
        }
        return n;
    }
    qint64 writeData(const char *in, qint64 size) override {
        const auto n = std::min(size, limit);
        if (n > 0)
            data.append(in, n);
        return n;
    }
};
}

class PacketStreamTest : public QObject {
    Q_OBJECT
private slots:
    void shortIO() {
        ShortDevice device;
        QVERIFY(device.open(QIODevice::ReadWrite | QIODevice::Unbuffered));
        PacketStream tx, rx;
        tx.enqueue(bytes("abc"));
        tx.enqueue({});
        for (auto limit : {-1, 0}) {
            device.limit = limit;
            QCOMPARE(tx.writeSome(device), limit);
            QCOMPARE(rx.readSome(device), limit);
            QCOMPARE(tx.size_bytes(), 11u);
            QVERIFY(rx.empty());
        }
        device.limit = 2;
        while (!tx.empty())
            QVERIFY(tx.writeSome(device) > 0);
        QCOMPARE(device.data, QByteArray::fromHex("0700000061626304000000"));
        for (int i = 0; i < 6; ++i) {
            QCOMPARE(rx.readSome(device, 1), 1);
            QVERIFY(!rx.popPacket());
        }
        device.limit = 10;
        QCOMPARE(rx.readSome(device), 5);
        auto first = rx.popPacket();
        auto second = rx.popPacket();
        QVERIFY(first && second && second->empty());
        QCOMPARE(flatten(*first), "abc");
        QVERIFY(rx.empty());
    }

    void splitHeaderAndLifetime() {
        const QByteArray large(300 * PacketStream::blockSize, 'y');
        for (int left = 1; left <= 3; ++left) {
            std::optional<Packet> held;
            {
                PacketStream stream;
                const QByteArray prefix(PacketStream::blockSize - 4 - left, 'x');
                stream.enqueue(bytes(prefix));
                stream.enqueue(bytes(large));
                stream.enqueue(bytes("tail"));
                auto first = stream.popPacket();
                QVERIFY(first);
                QCOMPARE(flatten(*first), prefix);
                held = stream.popPacket();
                QVERIFY(held);
                auto tail = stream.popPacket();
                QVERIFY(tail);
                QCOMPARE(flatten(*tail), "tail");
                stream.clear();
            }
            QCOMPARE(flatten(*held), large);
        }
    }

    void typedPayload() {
        PacketStream stream(3);
        QVERIFY_THROWS_EXCEPTION(std::length_error, stream.enqueue(1, bytes("abc")));
        QVERIFY(stream.empty());
        stream.enqueue(2, {});
        stream.enqueue(3, bytes("ab"));
        auto stop = stream.popPacket();
        auto log = stream.popPacket();
        QVERIFY(stop && log && stream.empty());
        QCOMPARE(flatten(*stop), QByteArray::fromHex("02"));
        QCOMPARE(flatten(*log), QByteArray::fromHex("036162"));
    }

    void invalidLength() {
        PacketStream stream(3);
        QVERIFY_THROWS_EXCEPTION(std::length_error, stream.enqueue(bytes("abcd")));
        QVERIFY(stream.empty());
        for (auto header : {"03000000", "08000000", "ffffffff"}) {
            const auto data = QByteArray::fromHex(header);
            auto target = stream.prepare(4);
            std::ranges::copy(bytes(data), target.begin());
            stream.commit(4);
            QVERIFY_THROWS_EXCEPTION(std::length_error, (void)stream.popPacket());
            QCOMPARE(stream.size_bytes(), 4u);
            stream.clear();
        }
    }
};

QTEST_GUILESS_MAIN(PacketStreamTest)
#include "PacketStreamTest.moc"
