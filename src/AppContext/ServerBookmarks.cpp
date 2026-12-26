#include "AppContext/ServerBookmarks.hpp"
#include "AppContext/ConfigManager.hpp"
#include <QCoreApplication>
#include <QHostAddress>
#include <QRegularExpression>
#include <QSet>
#include <QUrl>

void ServerBookmark::configureConfig(ArrayConfigManager<ServerBookmark> &manager) {
    manager.requireObjectEntries();
    manager.bind("name", &ServerBookmark::name);
    manager.bind("address", &ServerBookmark::address);
}

std::expected<QString, QString> ServerBookmark::normalizeAddress(const QString &input) {
    const auto address = input.trimmed();
    const auto invalid = std::unexpected(QCoreApplication::translate("AppContext", "请输入域名、IPv4 或 [IPv6]，可附加 1 至 65535 的端口。"));
    if (address.isEmpty() || address.size() > 320 || address.contains('%')) return invalid;
    for (const auto c : address)
        if (c.isSpace() || !c.isPrint()) return invalid;
    QString host, port;
    if (address.startsWith('[') || address.count(':') > 1) {
        const auto end = address.indexOf(']');
        if (address.startsWith('[')) {
            if (end < 2 || (end + 1 < address.size() && address.at(end + 1) != ':')) return invalid;
            host = address.mid(1, end - 1);
            port = address.mid(end + 1);
        } else host = address;
        const QHostAddress ip(host);
        if (ip.protocol() != QAbstractSocket::IPv6Protocol) return invalid;
        host = '[' + ip.toString() + ']';
    } else {
        host = address.section(':', 0, 0);
        port = address.mid(host.size());
        static const QRegularExpression numeric(QStringLiteral("^[0-9.]+$"));
        if (numeric.match(host).hasMatch()) {
            const QHostAddress ip(host);
            if (ip.protocol() != QAbstractSocket::IPv4Protocol || ip.toString() != host) return invalid;
        } else {
            host = QString::fromLatin1(QUrl::toAce(host)).toLower();
            static const QRegularExpression label(QStringLiteral("^[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?$"));
            if (host.isEmpty() || host.size() > 253) return invalid;
            for (const auto &part : host.split('.'))
                if (!label.match(part).hasMatch()) return invalid;
        }
    }
    // 保留未指定端口的域名，允许游戏自行处理 SRV 记录。
    if (port.isEmpty()) return host;
    static const QRegularExpression decimal(QStringLiteral("^:[0-9]{1,5}$"));
    if (!decimal.match(port).hasMatch() || !port.mid(1).toUShort()) return invalid;
    return host + ':' + QString::number(port.mid(1).toUShort());
}

namespace {
std::expected<void, QString> validate(QList<ServerBookmark> &items) {
    QSet<QString> addresses;
    for (auto &item : items) {
        item.name = item.name.trimmed();
        if (item.name.isEmpty() || item.name.size() > 80 || item.name.contains('\n') || item.name.contains('\r'))
            return std::unexpected(QCoreApplication::translate("AppContext", "服务器名称需为 1 至 80 个字符。"));
        auto address = ServerBookmark::normalizeAddress(item.address);
        if (!address) return std::unexpected(address.error());
        if (addresses.contains(*address)) return std::unexpected(QCoreApplication::translate("AppContext", "该服务器地址已收藏。"));
        item.address = *address;
        addresses.insert(item.address);
    }
    return {};
}
}

std::expected<void, QString> ServerBookmarks::load() {
    QList<ServerBookmark> candidate;
    ArrayConfigManager<ServerBookmark> manager(file, candidate);
    std::expected<void, QString> result;
    manager.readAsync([&](bool ok, const QString &error) {
        if (!ok) result = std::unexpected(error);
    });
    if (!result) return result;
    if (auto valid = validate(candidate); !valid) return valid;
    bookmarks = std::move(candidate);
    return {};
}

std::expected<void, QString> ServerBookmarks::save(QList<ServerBookmark> candidate) {
    if (auto valid = validate(candidate); !valid) return valid;
    ArrayConfigManager<ServerBookmark> manager(file, candidate);
    std::expected<void, QString> result;
    manager.writeAsync([&](bool ok, const QString &error) {
        if (!ok) result = std::unexpected(error);
    });
    if (result) bookmarks = std::move(candidate);
    return result;
}
