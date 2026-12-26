#include "StorageProbe_p.hpp"

#include <QCoreApplication>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QStorageInfo>
#include <QTimer>
#include <QXmlStreamReader>
#include <QtConcurrentRun>

namespace zml::storage {
namespace {
constexpr qint64 maxResponse = 256 * 1024;
using enum Capability;
using enum Support;

StorageProbe::Result inspectLocal(const QString &path) {
    const QFileInfo folder(path);
    if (!folder.isDir() || !folder.isReadable())
        return std::unexpected(QCoreApplication::translate("CloudStorage", "本地文件夹不存在或不可读。"));
    const QStorageInfo volume(path);
    StorageCapabilities result;
    auto &flags = result.features;
    flags[List] = flags[Download] = flags[RangeDownload] = Advertised;
    const bool writable = folder.isWritable() && !volume.isReadOnly();
    flags[Upload] = flags[Remove] = flags[MakeDirectory] = writable ? Advertised : Unsupported;
    flags[ConditionalWrite] = flags[ServerSideCopy] = flags[RemoteChecksum] = Unsupported;
    if (volume.isValid() && volume.isReady() && volume.bytesAvailable() >= 0) {
        flags[QuotaQuery] = Verified;
        result.availableBytes = volume.bytesAvailable();
    }
    return result;
}

bool xmlRoot(QXmlStreamReader &xml, QLatin1StringView name) {
    while (!xml.atEnd()) {
        const auto token = xml.readNext();
        if (token == QXmlStreamReader::DTD) return false;
        if (token == QXmlStreamReader::StartElement) return xml.name() == name;
    }
    return false;
}

bool validBucket(const QByteArray &data) {
    QXmlStreamReader xml(data);
    if (!xmlRoot(xml, QLatin1StringView("ListBucketResult"))) return false;
    bool named = false;
    while (xml.readNextStartElement()) {
        if (xml.name() == QLatin1StringView("Name"))
            named = !xml.readElementText().isEmpty();
        else
            xml.skipCurrentElement();
    }
    while (!xml.atEnd()) xml.readNext();
    return named && !xml.hasError();
}

bool davElement(const QXmlStreamReader &xml, QLatin1StringView name) {
    return xml.namespaceUri() == QLatin1StringView("DAV:") && xml.name() == name;
}

struct Properties {
    bool collection = false;
    std::optional<quint64> available;
    std::optional<QSet<QString>> privileges;
};

QSet<QString> readPrivileges(QXmlStreamReader &xml) {
    QSet<QString> privileges;
    while (xml.readNextStartElement()) {
        if (!davElement(xml, QLatin1StringView("privilege"))) {
            xml.skipCurrentElement();
            continue;
        }
        while (xml.readNextStartElement()) {
            if (xml.namespaceUri() == QLatin1StringView("DAV:")) privileges.insert(xml.name().toString());
            xml.skipCurrentElement();
        }
    }
    return privileges;
}

// 按 propstat 单独判断成功状态，不能把未授权或 404 的 quota 属性当作零空间。
void readProperties(QXmlStreamReader &xml, Properties &result) {
    Properties found;
    bool success = false;
    while (xml.readNextStartElement()) {
        if (davElement(xml, QLatin1StringView("status"))) {
            const auto status = xml.readElementText().simplified();
            success = status.startsWith("HTTP/") && status.section(' ', 1, 1) == "200";
        } else if (davElement(xml, QLatin1StringView("prop"))) {
            while (xml.readNextStartElement()) {
                if (davElement(xml, QLatin1StringView("resourcetype"))) {
                    while (xml.readNextStartElement()) {
                        if (davElement(xml, QLatin1StringView("collection"))) found.collection = true;
                        xml.skipCurrentElement();
                    }
                } else if (davElement(xml, QLatin1StringView("current-user-privilege-set"))) {
                    found.privileges = readPrivileges(xml);
                } else if (davElement(xml, QLatin1StringView("quota-available-bytes"))) {
                    bool ok = false;
                    const auto count = xml.readElementText().toULongLong(&ok);
                    if (ok) found.available = count;
                } else {
                    xml.skipCurrentElement();
                }
            }
        } else {
            xml.skipCurrentElement();
        }
    }
    if (success) {
        result.collection |= found.collection;
        if (found.available) result.available = found.available;
        if (found.privileges) result.privileges = found.privileges;
    }
}

bool readDav(const QByteArray &data, const QUrl &directory, StorageCapabilities &result) {
    QXmlStreamReader xml(data);
    if (!xmlRoot(xml, QLatin1StringView("multistatus")) || xml.namespaceUri() != QLatin1StringView("DAV:"))
        return false;
    Properties properties;
    QUrl href;
    int responses = 0;
    while (xml.readNextStartElement()) {
        if (!davElement(xml, QLatin1StringView("response"))) {
            xml.skipCurrentElement();
            continue;
        }
        ++responses;
        while (xml.readNextStartElement()) {
            if (davElement(xml, QLatin1StringView("href")))
                href = QUrl(xml.readElementText().trimmed());
            else if (davElement(xml, QLatin1StringView("propstat")))
                readProperties(xml, properties);
            else
                xml.skipCurrentElement();
        }
    }
    while (!xml.atEnd()) xml.readNext();
    if (xml.hasError() || responses != 1 || !properties.collection) return false;
    if (!href.isValid() || href.isEmpty() ||
        !directory.matches(directory.resolved(href), QUrl::StripTrailingSlash)) return false;
    result.features[List] = Advertised; // Depth 0 验证目录，未枚举子文件。
    // RFC 3744。目录上的 Allow 不能覆盖当前账号缺少的新增、删除成员权限。
    if (properties.privileges && !properties.privileges->contains("all") &&
        !properties.privileges->contains("write")) {
        if (!properties.privileges->contains("bind")) {
            result.features[Upload] = result.features[MakeDirectory] = Unsupported;
            result.features[ServerSideCopy] = Unsupported;
        }
        if (!properties.privileges->contains("unbind")) result.features[Remove] = Unsupported;
    }
    if (properties.available) {
        result.features[QuotaQuery] = Verified;
        result.availableBytes = properties.available;
    }
    return true;
}

void readOptions(QNetworkReply &reply, StorageCapabilities &result) {
    const auto methods = reply.rawHeader("Allow").toUpper().split(',');
    const QMap<QByteArray, Capability> mapping{{"GET", Download}, {"PUT", Upload}, {"COPY", ServerSideCopy},
                                               {"MKCOL", MakeDirectory}, {"DELETE", Remove}};
    for (const auto &method : methods) {
        const auto it = mapping.constFind(method.trimmed());
        if (it != mapping.cend()) result.features[it.value()] = Advertised;
    }
    const auto ranges = reply.rawHeader("Accept-Ranges").trimmed().toLower();
    if (ranges == "bytes") result.features[RangeDownload] = Advertised;
    if (ranges == "none") result.features[RangeDownload] = Unsupported;
    // 目录 ETag、MOVE 或 DAV:2 都不能证明文件条件写入或原子更名。
}

void readQuota(const QJsonObject &json, StorageCapabilities &result) {
    const auto quota = json.value("storageQuota").toObject();
    if (!quota.isEmpty()) {
        bool haveTotal = false, haveUsed = false;
        const auto total = quota.value("limit").toString().toULongLong(&haveTotal);
        const auto used = quota.value("usage").toString().toULongLong(&haveUsed);
        if (haveUsed) result.features[QuotaQuery] = Verified;
        if (haveTotal && haveUsed) result.availableBytes = total - qMin(total, used);
    } else {
        const auto used = json.value("used").toInteger(-1);
        const auto allocation = json.value("allocation").toObject();
        if (used >= 0 && !allocation.isEmpty()) result.features[QuotaQuery] = Verified;
        const auto total = allocation.value("allocated").toInteger(-1);
        if (used >= 0 && total >= 0 && allocation.value(".tag") == "individual")
            result.availableBytes = total - qMin(total, used);
    }
}

bool readList(const QString &provider, const QSet<QByteArray> &scopes,
              const QByteArray &data, StorageCapabilities &result) {
    auto &features = result.features;
    if (provider == Provider::S3) {
        if (!validBucket(data)) return false;
        // 兼容服务对条件写、分段上传等支持不同。ListBucket 不代表 GetObject/PutObject。
        features[List] = Verified;
        return true;
    }
    const auto json = QJsonDocument::fromJson(data).object();
    if (json.isEmpty()) return false;
    bool read = false, write = false;
    if (provider == Provider::GoogleDrive) {
        if (!json.value("files").isArray() || json.value("kind") != "drive#fileList") return false;
        read = write = scopes.contains("https://www.googleapis.com/auth/drive.file");
    } else if (provider == Provider::OneDrive) {
        if (!json.value("value").isArray()) return false;
        read = write = scopes.contains("Files.ReadWrite.AppFolder");
        features[CaseSensitive] = Unsupported;
    } else if (provider == Provider::Dropbox) {
        if (!json.value("entries").isArray() || !json.value("has_more").isBool()) return false;
        read = scopes.contains("files.content.read");
        write = scopes.contains("files.content.write");
        features[CaseSensitive] = Unsupported;
    } else {
        return false;
    }
    features[List] = Verified;
    if (read) {
        features[Download] = features[RangeDownload] = features[RemoteChecksum] = Advertised;
    }
    if (write) {
        features[Upload] = features[Remove] = features[MakeDirectory] = Advertised;
        features[ResumableUpload] = Advertised;
        if (read) features[ServerSideCopy] = Advertised;
    }
    return true;
}
} // namespace

StorageProbe::StorageProbe(QNetworkAccessManager &network, QObject *parent)
    : QObject(parent), network(network) {}

StorageProbe::~StorageProbe() {
    abortRequest();
}

void StorageProbe::abortRequest() {
    if (reply) {
        reply->disconnect(this);
        reply->abort();
        reply->deleteLater();
        reply.clear();
    }
}

void StorageProbe::start(StorageAccount candidate, AccessGrant access, Completion done) {
    account = std::move(candidate);
    grant = std::move(access);
    completion = std::move(done);
    if (const auto valid = account.validate(); !valid) return finish(valid.error());
    if (account.usesOAuth() && (grant.token.isEmpty() || grant.token.contains('\r') || grant.token.contains('\n')))
        return finish(tr("存储服务缺少有效的访问令牌。"));
    QTimer::singleShot(30000, this, [this] { finish(tr("存储服务检测超时。")); });
    if (account.provider == Provider::Local) {
        auto *watcher = new QFutureWatcher<Result>(this);
        connect(watcher, &QFutureWatcher<Result>::finished, this, [this, watcher] {
            auto local = watcher->result();
            if (!local) return finish(local.error());
            result = std::move(*local);
            finish();
        });
        watcher->setFuture(QtConcurrent::run(inspectLocal, account.rootDirectory));
    } else {
        request(account.provider == Provider::WebDav ? Request::Options : Request::List);
    }
}

void StorageProbe::request(Request operation) {
    QNetworkRequest req;
    QByteArray method = "GET", payload;
    const bool quota = operation == Request::Quota;
    if (account.provider == Provider::WebDav) {
        req.setUrl(QUrl(account.endpoint, QUrl::StrictMode));
        req.setRawHeader("Authorization", "Basic " + (account.username + ":" + account.password).toUtf8().toBase64());
        if (operation == Request::Options) {
            method = "OPTIONS";
        } else {
            method = "PROPFIND";
            req.setRawHeader("Depth", "0");
            req.setRawHeader("Content-Type", "application/xml; charset=utf-8");
            payload = R"(<propfind xmlns="DAV:"><prop><resourcetype/><quota-available-bytes/><current-user-privilege-set/></prop></propfind>)";
        }
    } else if (account.provider == Provider::S3) {
        req = s3ListRequest(account, QDateTime::currentDateTimeUtc());
    } else {
        req.setRawHeader("Authorization", "Bearer " + grant.token);
        if (account.provider == Provider::GoogleDrive) {
            req.setUrl(QUrl(quota ? "https://www.googleapis.com/drive/v3/about?fields=storageQuota" :
                "https://www.googleapis.com/drive/v3/files?pageSize=1&fields=kind,files(id)"));
        } else if (account.provider == Provider::OneDrive) {
            req.setUrl(QUrl("https://graph.microsoft.com/v1.0/me/drive/special/approot/children?$top=1&$select=id"));
        } else {
            req.setUrl(QUrl(quota ? "https://api.dropboxapi.com/2/users/get_space_usage" :
                "https://api.dropboxapi.com/2/files/list_folder"));
            method = "POST";
            req.setRawHeader("Content-Type", "application/json");
            payload = quota ? "null" : R"({"path":"","limit":1})";
        }
    }
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    req.setAttribute(QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);
    req.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    req.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    req.setTransferTimeout(15000);
    if (method == "GET") reply = network.get(req);
    else if (method == "POST") reply = network.post(req, payload);
    else reply = network.sendCustomRequest(req, method, payload);
    reply->setReadBufferSize(maxResponse + 1);
    connect(reply, &QNetworkReply::readyRead, this, [this] {
        if (reply->bytesAvailable() > maxResponse) finish(tr("存储服务的检测响应过大。"));
    });
    connect(reply, &QNetworkReply::finished, this, [this, operation] {
        auto *response = reply.data();
        reply.clear();
        response->deleteLater();
        const auto data = response->read(maxResponse + 1);
        if (data.size() > maxResponse) return finish(tr("存储服务的检测响应过大。"));
        received(operation, *response, data);
    });
}

void StorageProbe::received(Request operation, QNetworkReply &response, const QByteArray &data) {
    const int code = response.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const bool success = code >= 200 && code < 300 && response.error() == QNetworkReply::NoError;
    if (operation == Request::Quota) {
        if (success) readQuota(QJsonDocument::fromJson(data).object(), result);
        else if (code == 403 || code == 404 || code == 405) result.features[QuotaQuery] = Unsupported;
        else if (code == 401) return finish(tr("存储账号授权已失效。"));
        return finish();
    }
    if (operation == Request::Options && (success || code == 405 || code == 501)) {
        if (success) readOptions(response, result);
        return request(Request::Properties);
    }
    if (!success) {
        if (code == 401 || code == 403) return finish(tr("存储账号未授权或没有访问该目录的权限。"));
        if (code >= 300 && code < 400) return finish(tr("服务要求重定向，请直接填写最终地址。"));
        return finish(code ? tr("存储服务拒绝了检测请求（HTTP %1）。").arg(code)
                           : tr("无法连接存储服务，请检查网络和证书。"));
    }
    if (operation == Request::Properties) {
        if (code != 207 || !readDav(data, response.url(), result))
            return finish(tr("未能确认 WebDAV 目录，请检查目录地址和访问权限。"));
    } else {
        if (!readList(account.provider, grant.scopes, data, result))
            return finish(tr("存储服务未返回有效的目录响应。"));
        if (account.provider == Provider::GoogleDrive || account.provider == Provider::Dropbox)
            return request(Request::Quota);
    }
    finish();
}

void StorageProbe::finish(QString error) {
    auto done = std::exchange(completion, {});
    if (!done) return;
    abortRequest();
    result.accountId = account.uuid;
    result.checkId = QUuid::createUuid();
    result.checkedAt = QDateTime::currentDateTimeUtc();
    result.expiry = QDeadlineTimer(std::chrono::minutes(5), Qt::PreciseTimer);
    if (error.isEmpty()) done(std::move(result));
    else done(std::unexpected(std::move(error)));
}

} // namespace zml::storage
