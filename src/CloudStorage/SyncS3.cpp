#include "SyncHttp_p.hpp"
#include "StorageProbe_p.hpp"

#include <QCoreApplication>
#include <QXmlStreamReader>

namespace zml::storage::sync {
namespace {
[[noreturn]] void invalidListing() { fail(QCoreApplication::translate("CloudStorage", "S3 返回的同步前缀或对象列表无效。")); }

// https://docs.aws.amazon.com/AmazonS3/latest/API/API_ListObjectsV2.html
QString parsePage(Inventory &inventory, const QByteArray &bytes, const QString &prefix) {
    QXmlStreamReader xml(bytes);
    while (!xml.atEnd() && !xml.isStartElement())
        if (xml.readNext() == QXmlStreamReader::DTD) invalidListing();
    if (xml.name() != QLatin1StringView("ListBucketResult")) invalidListing();
    QString name, returned, truncated, next, encoding, count;
    QStringList keys;
    while (xml.readNextStartElement()) {
        if (xml.name() == QLatin1StringView("Contents")) {
            QString key;
            while (xml.readNextStartElement()) {
                if (xml.name() == QLatin1StringView("Key") && key.isNull()) key = xml.readElementText();
                else xml.skipCurrentElement();
            }
            if (key.isEmpty() || keys.size() >= 1000) invalidListing();
            keys.append(key);
        } else if (xml.name() == QLatin1StringView("Name")) name = xml.readElementText();
        else if (xml.name() == QLatin1StringView("Prefix")) returned = xml.readElementText();
        else if (xml.name() == QLatin1StringView("EncodingType")) encoding = xml.readElementText();
        else if (xml.name() == QLatin1StringView("KeyCount")) count = xml.readElementText();
        else if (xml.name() == QLatin1StringView("IsTruncated")) truncated = xml.readElementText();
        else if (xml.name() == QLatin1StringView("NextContinuationToken")) next = xml.readElementText();
        else if (xml.name() == QLatin1StringView("CommonPrefixes")) invalidListing();
        else xml.skipCurrentElement();
    }
    while (!xml.atEnd()) xml.readNext();
    const auto decode = [&](const QString &value) {
        return encoding == "url" ? QUrl::fromPercentEncoding(value.toUtf8()) : value;
    };
    if (xml.hasError() || name.isEmpty() || (!encoding.isEmpty() && encoding != "url") ||
        decode(returned) != prefix || (!count.isEmpty() && count != QString::number(keys.size())) ||
        (truncated != "true" && truncated != "false") || (truncated == "true") != !next.isEmpty() ||
        next.size() > 8192) invalidListing();
    for (const auto &encoded : std::as_const(keys)) {
        const auto key = decode(encoded);
        if (!key.startsWith(prefix)) invalidListing();
        addObject(inventory, key.mid(prefix.size()));
    }
    return next;
}

class S3Store final : public HttpStore {
public:
    using HttpStore::HttpStore;
    Inventory list() override {
        Inventory result;
        result.exists = true; // 桶内使用对象键前缀，不创建目录对象。
        const auto prefix = folder + '/';
        QMap<QString, QString> query{{"list-type", "2"}, {"prefix", prefix},
                                     {"max-keys", "1000"}, {"encoding-type", "url"}};
        QSet<QString> cursors;
        for (int page = 0; page < 1024; ++page) {
            const auto response = send({}, query, nullptr, maxListing);
            response.expect({200});
            const auto next = parsePage(result, response.body, prefix);
            if (next.isEmpty()) return result;
            if (cursors.contains(next)) invalidListing();
            cursors.insert(next);
            query.insert("continuation-token", next);
        }
        invalidListing();
    }

    void createFolder() override { invalidListing(); }

    QByteArray read(const QString &key, qint64 limit) override {
        const auto response = send(folder + '/' + key, {}, nullptr, limit);
        response.expect({200});
        return response.body;
    }

    void create(const QString &key, const QByteArray &data) override {
        const auto response = send(folder + '/' + key, {}, &data, 256 * 1024);
        response.expect({200});
    }

private:
    Response send(const QString &key, const QMap<QString, QString> &query, const QByteArray *data, qint64 limit) {
        const auto req = s3ObjectRequest(*session.s3, QDateTime::currentDateTimeUtc(), key, query, data);
        Headers headers;
        for (const auto &name : req.rawHeaderList()) headers.emplaceBack(name, req.rawHeader(name));
        if (data) headers.emplaceBack("Content-Type", "application/octet-stream");
        return request(data ? "PUT" : "GET", req.url(), data ? *data : QByteArray{}, headers, limit, false);
    }
};
} // namespace

std::unique_ptr<Store> s3Store(const Session &session, const QString &folder, SyncProgress &progress,
                               QNetworkAccessManager *network) {
    return std::make_unique<S3Store>(session, folder, progress, network);
}
} // namespace zml::storage::sync
