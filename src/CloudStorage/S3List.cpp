#include "StorageProbe_p.hpp"
#include <QCryptographicHash>
#include <QMessageAuthenticationCode>

namespace zml::storage {

// 常规账号检测始终只读。
QNetworkRequest s3ListRequest(const StorageAccount &account, const QDateTime &now) {
    return s3ObjectRequest(account, now, {}, {{"list-type", "2"}, {"max-keys", "1"}});
}

// endpoint 已包含桶（虚拟主机或路径风格）。签名和发送使用同一个 URL。
// https://docs.aws.amazon.com/IAM/latest/UserGuide/reference_sigv-create-signed-request.html
QNetworkRequest s3ObjectRequest(const StorageAccount &account, const QDateTime &now, const QString &key,
                                const QMap<QString, QString> &parameters, const QByteArray *newObject) {
    const auto timestamp = now.toUTC().toString("yyyyMMdd'T'HHmmss'Z'").toLatin1();
    const auto day = timestamp.left(8);
    const auto region = account.region.toLatin1();
    const auto scope = day + "/" + region + "/s3/aws4_request";
    QByteArrayList components;
    for (auto it = parameters.cbegin(); it != parameters.cend(); ++it)
        components << QUrl::toPercentEncoding(it.key()) + '=' + QUrl::toPercentEncoding(it.value());
    const auto query = components.join('&');
    QUrl url(account.endpoint, QUrl::StrictMode);
    if (url.port() == 443) url.setPort(-1);
    if (!query.isEmpty()) url.setQuery(QString::fromLatin1(query), QUrl::StrictMode);
    auto bucket = url.path(QUrl::FullyDecoded);
    if (bucket.isEmpty() || (!key.isEmpty() && !bucket.endsWith('/'))) bucket += '/';
    const auto path = QUrl::toPercentEncoding(bucket + key, "/");
    url.setPath(QString::fromLatin1(path), QUrl::StrictMode);
    const auto host = url.authority(QUrl::FullyEncoded).toLatin1();
    const auto hash = [](const QByteArray &bytes) {
        return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
    };
    const auto payload = hash(newObject ? *newObject : QByteArray{});
    const QByteArray verb = newObject ? "PUT" : "GET";
    const QByteArray headers = newObject ? "host;if-none-match;x-amz-content-sha256;x-amz-date"
                                         : "host;x-amz-content-sha256;x-amz-date";
    const auto canonical = verb + "\n" + path + "\n" + query + "\nhost:" + host +
        (newObject ? "\nif-none-match:*" : "") + "\nx-amz-content-sha256:" + payload +
        "\nx-amz-date:" + timestamp + "\n\n" + headers + "\n" + payload;
    const auto hmac = [](const QByteArray &key, const QByteArray &data) {
        return QMessageAuthenticationCode::hash(data, key, QCryptographicHash::Sha256);
    };
    const auto dateKey = hmac("AWS4" + account.secretAccessKey.toUtf8(), day);
    const auto signingKey = hmac(hmac(hmac(dateKey, region), "s3"), "aws4_request");
    const auto signature = hmac(signingKey, "AWS4-HMAC-SHA256\n" + timestamp + "\n" + scope + "\n" + hash(canonical));
    QNetworkRequest request(url);
    if (newObject) request.setRawHeader("If-None-Match", "*");
    request.setRawHeader("x-amz-content-sha256", payload);
    request.setRawHeader("x-amz-date", timestamp);
    request.setRawHeader("Authorization", "AWS4-HMAC-SHA256 Credential=" + account.accessKeyId.toLatin1() +
        "/" + scope + ", SignedHeaders=" + headers + ", Signature=" + signature.toHex());
    return request;
}

} // namespace zml::storage
