#include "StorageProbe_p.hpp"
#include <QCryptographicHash>
#include <QMessageAuthenticationCode>

namespace zml::storage {

// 固定为只读 ListObjectsV2，endpoint 已包含桶（虚拟主机或路径风格）。
// https://docs.aws.amazon.com/IAM/latest/UserGuide/reference_sigv-create-signed-request.html
QNetworkRequest s3ListRequest(const StorageAccount &account, const QDateTime &now) {
    const auto timestamp = now.toUTC().toString("yyyyMMdd'T'HHmmss'Z'").toLatin1();
    const auto day = timestamp.left(8);
    const auto region = account.region.toLatin1();
    const auto scope = day + "/" + region + "/s3/aws4_request";
    const QByteArray query = "list-type=2&max-keys=1";
    QUrl url(account.endpoint, QUrl::StrictMode);
    url.setQuery(QString::fromLatin1(query));
    if (url.path().isEmpty()) url.setPath("/");
    const auto path = QUrl::toPercentEncoding(url.path(), "/");
    const auto host = url.authority(QUrl::FullyEncoded).toLatin1();
    const auto hash = [](const QByteArray &bytes) {
        return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
    };
    const auto emptyHash = hash({});
    const QByteArray headers = "host;x-amz-content-sha256;x-amz-date";
    const auto canonical = "GET\n" + path + "\n" + query + "\nhost:" + host +
        "\nx-amz-content-sha256:" + emptyHash + "\nx-amz-date:" + timestamp + "\n\n" + headers + "\n" + emptyHash;
    const auto hmac = [](const QByteArray &key, const QByteArray &data) {
        return QMessageAuthenticationCode::hash(data, key, QCryptographicHash::Sha256);
    };
    const auto dateKey = hmac("AWS4" + account.secretAccessKey.toUtf8(), day);
    const auto signingKey = hmac(hmac(hmac(dateKey, region), "s3"), "aws4_request");
    const auto signature = hmac(signingKey, "AWS4-HMAC-SHA256\n" + timestamp + "\n" + scope + "\n" + hash(canonical));
    QNetworkRequest request(url);
    request.setRawHeader("x-amz-content-sha256", emptyHash);
    request.setRawHeader("x-amz-date", timestamp);
    request.setRawHeader("Authorization", "AWS4-HMAC-SHA256 Credential=" + account.accessKeyId.toLatin1() +
        "/" + scope + ", SignedHeaders=" + headers + ", Signature=" + signature.toHex());
    return request;
}

} // namespace zml::storage
