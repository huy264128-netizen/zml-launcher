#include "AppContext/ServerStatus.hpp"
#include "AppContext/ServerBookmarks.hpp"
#include <QDnsLookup>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QTcpSocket>
#include <QTimer>
#include <QUrl>
#include <optional>

namespace {
constexpr int maxString = 32767;
constexpr int maxFrame = maxString * 4 + 4;

QByteArray varInt(quint32 value) {
    QByteArray bytes;
    do {
        const auto low = value & 0x7f;
        value >>= 7;
        bytes.append(char(value ? low | 0x80 : low));
    } while (value);
    return bytes;
}

// 帧长和状态 JSON 长度均不超过三个字节。暂缺数据返回 0，非法编码返回 -1。
int readLength(QByteArrayView bytes, int &offset) {
    int length = 0;
    for (int shift = 0; shift < 21; shift += 7) {
        if (offset == bytes.size()) return 0;
        const auto next = quint8(bytes.at(offset++));
        length |= (next & 0x7f) << shift;
        if (!(next & 0x80)) return length > 0 && length <= maxFrame ? length : -1;
    }
    return -1;
}

QByteArray request(const QByteArray &host, quint16 port) {
    // 未选择游戏版本时用协议号 -1。next state = Status，不进入登录阶段。
    QByteArray handshake(1, '\0');
    handshake += varInt(quint32(-1)) + varInt(host.size()) + host;
    handshake += char(port >> 8);
    handshake += char(port & 0xff);
    handshake += char(1);
    // 一并发出状态请求与 Ping，兼容等待 Ping 才发送状态的服务端。
    return varInt(handshake.size()) + handshake + QByteArray::fromHex("010009010000000000000000");
}

void appendText(const QJsonValue &value, QString &result, int depth = 0) {
    if (depth > 16 || result.size() >= 1024) return;
    if (value.isString()) {
        result += value.toString().left(1024 - result.size());
    } else if (value.isArray()) {
        for (const auto &part : value.toArray()) appendText(part, result, depth + 1);
    } else if (value.isObject()) {
        const auto part = value.toObject();
        appendText(part.value("text").toString(part.value("fallback").toString(
            part.value("translate").toString())), result, depth + 1);
        appendText(part.value("with"), result, depth + 1);
        appendText(part.value("extra"), result, depth + 1);
    }
}

QString plainText(QString text) {
    static const QRegularExpression formatting(QStringLiteral(
        "§[0-9a-fk-orxA-FK-ORX]|[\\p{Cc}\\p{Cf}\\p{Zl}\\p{Zp}]"));
    return text.replace('\n', ' ').remove(formatting).simplified();
}

std::optional<ServerStatus> parseStatus(QByteArrayView json) {
    if (json.size() > maxString * 4 || !json.isValidUtf8() ||
        QString::fromUtf8(json).size() > maxString) return {};
    const auto object = QJsonDocument::fromJson(json.toByteArray()).object();
    const auto description = object.value("description");
    const auto players = object.value("players").toObject();
    ServerStatus status;
    status.version = plainText(object.value("version").toObject().value("name").toString()).left(80);
    status.online = players.value("online").toInt(-1);
    status.maximum = players.value("max").toInt(-1);
    if (status.version.isEmpty() && status.online < 0 && !description.isString() &&
        !description.isObject() && !description.isArray()) return {};
    appendText(description, status.motd);
    status.motd = plainText(status.motd);
    return status;
}
}

ServerStatusQuery::ServerStatusQuery(QObject *parent) : QObject(parent), socket(new QTcpSocket(this)) {
    socket->setReadBufferSize(maxFrame + 3);
    connect(socket, &QTcpSocket::readyRead, this, &ServerStatusQuery::readStatus);
    connect(socket, &QTcpSocket::errorOccurred, this, [this](QAbstractSocket::SocketError error) {
        fail(error == QAbstractSocket::HostNotFoundError ? tr("无法解析服务器地址。")
             : error == QAbstractSocket::RemoteHostClosedError ? tr("服务器在返回完整状态前断开了连接。")
             : tr("无法连接，请检查服务器地址、端口和网络。"));
    });
}

void ServerStatusQuery::start(const QString &address) {
    if (started || finished) return;
    started = true;
    const auto normalized = ServerBookmark::normalizeAddress(address);
    if (!normalized) return fail(normalized.error());
    const QUrl url("tcp://" + *normalized);
    const QString host = url.host(QUrl::EncodeUnicode);
    const quint16 port = quint16(url.port(25565));
    const auto payload = request(host.toUtf8(), port);
    connect(socket, &QTcpSocket::connected, this, [this, payload] {
        elapsed.start();
        if (socket->write(payload) != payload.size()) fail(tr("无法发送状态请求。"));
    });
    QTimer::singleShot(6000, this, [this] { fail(tr("查询超时，服务器可能未开启状态查询。")); });
    if (url.port() >= 0 || !QHostAddress(host).isNull() || !host.contains('.')) {
        socket->connectToHost(host, port);
        return;
    }
    auto *dns = new QDnsLookup(QDnsLookup::SRV, "_minecraft._tcp." + host, this);
#ifdef ZML_SERVER_TESTS
    if (testDnsPort) dns->setNameserver(QDnsLookup::Standard, QHostAddress::LocalHost, testDnsPort);
#endif
    connect(dns, &QDnsLookup::finished, this, [this, dns, host, port] {
        if (finished) return;
        const auto records = dns->serviceRecords();
        if (records.isEmpty()) {
            socket->connectToHost(host, port);
            return;
        }
        const auto &record = records.constFirst();
        if (record.target().isEmpty() || record.target() == "." || !record.port())
            return fail(tr("此域名的 SRV 记录未提供可用的游戏服务。"));
        socket->connectToHost(record.target(), record.port());
    });
    dns->lookup();
}

void ServerStatusQuery::readStatus() {
    if (finished) return;
    buffer += socket->read(maxFrame + 3 - buffer.size());
    int offset = 0;
    const int size = readLength(buffer, offset);
    if (!size || buffer.size() < offset + size) return;
    const auto invalid = tr("服务器返回了无效的 Java 版状态。");
    if (size < 2 || buffer.at(offset) != 0) return fail(invalid);
    const int end = offset + size;
    ++offset;
    const int length = readLength(QByteArrayView(buffer).first(end), offset);
    if (length <= 0 || offset + length != end) return fail(invalid);
    auto status = parseStatus(QByteArrayView(buffer).sliced(offset, length));
    if (!status) return fail(invalid);
    status->responseMs = elapsed.elapsed();
    cancel();
    emit succeeded(*status);
}

void ServerStatusQuery::cancel() {
    if (finished) return;
    finished = true;
    socket->abort();
    if (auto *lookup = findChild<QDnsLookup *>(); lookup && !lookup->isFinished()) lookup->abort();
}

void ServerStatusQuery::fail(const QString &message) {
    if (finished) return;
    cancel();
    emit failed(message);
}
