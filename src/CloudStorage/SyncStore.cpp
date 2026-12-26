#include "SyncHttp_p.hpp"

#include <QCoreApplication>
#include <QEventLoop>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QTimer>
#include <QXmlStreamReader>
#include <algorithm>

namespace zml::storage::sync {

void addObject(Inventory &inventory, const QString &name) {
    if (!name.startsWith("r-") && !name.startsWith("b-")) return;
    static const QRegularExpression key(QStringLiteral(
        R"(\A(?:b-[0-9a-f]{64}|r-[0-9a-f]{64}(?:-[0-9a-f]{64}){0,2}\.json)\z)"));
    if (!key.match(name).hasMatch() || inventory.keys.contains(name) || inventory.keys.size() >= maxObjects)
        fail(QCoreApplication::translate("CloudStorage", "同步目录包含重名、异常或过多对象，请检查网盘的冲突副本。"));
    inventory.keys.insert(name);
}

void Response::expect(std::initializer_list<int> accepted) const {
    if (std::ranges::find(accepted, status) != accepted.end()) return;
    if (status == 401 || status == 403) fail(QCoreApplication::translate("CloudStorage", "同步账号授权失效或没有目录权限。"));
    if (status == 409 || status == 412) fail(QCoreApplication::translate("CloudStorage", "云端文件已变化，请重新预览。"));
    if (status == 429) fail(QCoreApplication::translate("CloudStorage", "存储服务限流，请稍后重试。"));
    if (status >= 300 && status < 400) fail(QCoreApplication::translate("CloudStorage", "同步请求被重定向，已停止。请检查服务地址。"));
    fail(QCoreApplication::translate("CloudStorage", "云端同步请求失败（HTTP %1）。重新预览可继续传输。").arg(status));
}

HttpStore::HttpStore(const Session &session, const QString &folder, SyncProgress &progress,
                     QNetworkAccessManager *network)
    : session(session), folder(folder), progress(progress),
      owned(network ? nullptr : std::make_unique<QNetworkAccessManager>()),
      network(network ? *network : *owned) {}

Response HttpStore::request(const QByteArray &method, const QUrl &url, const QByteArray &data,
                            const Headers &headers, qint64 limit, bool authenticate) {
    checkCancelled(progress);
    if (!url.isValid() || url.scheme() != "https" || url.host().isEmpty() ||
        url.authority().contains('@') || url.hasFragment()) fail(QCoreApplication::translate("CloudStorage", "同步服务地址无效。"));
    QNetworkRequest req(url);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    req.setAttribute(QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);
    req.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    req.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    req.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::AlwaysNetwork);
    req.setAttribute(QNetworkRequest::CacheSaveControlAttribute, false);
    req.setTransferTimeout(30000);
    if (authenticate) req.setRawHeader("Authorization", session.authorization);
    req.setRawHeader("Accept-Encoding", "identity");
    for (const auto &[name, value] : headers) req.setRawHeader(name, value);
    auto *reply = method == "GET" ? network.get(req) :
                  method == "POST" && !data.isEmpty() ? network.post(req, data) :
                  method == "PUT" ? network.put(req, data) : network.sendCustomRequest(req, method, data);
    QEventLoop loop;
    QTimer poll, deadline;
    Response response{};
    bool tooLarge = false;
    reply->setReadBufferSize(limit + 1);
    const auto consume = [&] {
        if (!reply->isOpen() || tooLarge) return;
        response.body += reply->read(limit + 1 - response.body.size());
        if (response.body.size() > limit) {
            tooLarge = true;
            reply->abort();
        }
    };
    QObject::connect(reply, &QNetworkReply::readyRead, &loop, consume);
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    QObject::connect(&poll, &QTimer::timeout, &loop, [&] {
        if (progress.cancelled.load()) reply->abort();
    });
    QObject::connect(&deadline, &QTimer::timeout, reply, &QNetworkReply::abort);
    poll.start(100);
    deadline.setSingleShot(true);
    deadline.start(120000);
    if (!reply->isFinished()) loop.exec();
    consume();
    response.status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    response.redirect = reply->attribute(QNetworkRequest::RedirectionTargetAttribute).toUrl();
    const auto error = reply->error();
    reply->deleteLater();
    checkCancelled(progress);
    if (tooLarge) fail(QCoreApplication::translate("CloudStorage", "存储服务响应超出大小限制。"));
    if (!response.status || (response.status < 300 && error != QNetworkReply::NoError))
        fail(QCoreApplication::translate("CloudStorage", "同步连接中断或证书验证失败。请检查网络后重新预览。"));
    return response;
}

namespace {
class LocalStore final : public Store {
public:
    LocalStore(const QString &path, const QString &folder, SyncProgress &progress)
        : root(path), directory(root.filePath(folder)), progress(progress) {}

    Inventory list() override {
        checkDirectory(root, true);
        checkDirectory(directory);
        Inventory result;
        result.exists = directory.exists();
        if (!result.exists) return result;
        if (!directory.isReadable()) fail(QCoreApplication::translate("CloudStorage", "无法读取同步目录。"));
        fileList(directory, [&](const QFileInfo &entry) {
            checkCancelled(progress);
            if (!entry.fileName().startsWith("r-") && !entry.fileName().startsWith("b-")) return;
            checkFile(entry.absoluteFilePath());
            addObject(result, entry.fileName());
        });
        return result;
    }

    void createFolder() override {
        checkDirectory(root, true);
        makeDirectory(directory);
    }

    QByteArray read(const QString &key, qint64 limit) override {
        checkCancelled(progress);
        return readFile(directory.filePath(key), limit);
    }

    void create(const QString &key, const QByteArray &data) override {
        checkCancelled(progress);
        publishNew(directory.filePath(key), data);
    }

private:
    QDir root, directory;
    SyncProgress &progress;
};

bool dav(const QXmlStreamReader &xml, const char *name) {
    return xml.namespaceUri() == QLatin1StringView("DAV:") && xml.name() == QLatin1StringView(name);
}

bool okStatus(QXmlStreamReader &xml) {
    const auto line = xml.readElementText().simplified();
    return line.startsWith("HTTP/") && line.section(' ', 1, 1) == "200";
}

Inventory davList(const QUrl &folder, const QByteArray &bytes) {
    const auto invalid = [] { fail(QCoreApplication::translate("CloudStorage", "WebDAV 未返回完整有效的同步目录。")); };
    QXmlStreamReader xml(bytes);
    while (!xml.atEnd() && !xml.isStartElement()) {
        if (xml.readNext() == QXmlStreamReader::DTD) invalid();
    }
    if (!dav(xml, "multistatus")) invalid();
    Inventory inventory;
    while (xml.readNextStartElement()) {
        if (!dav(xml, "response")) { xml.skipCurrentElement(); continue; }
        QUrl href;
        bool ok = false, collection = false;
        while (xml.readNextStartElement()) {
            if (dav(xml, "href")) {
                if (!href.isEmpty()) invalid();
                href = QUrl(xml.readElementText().trimmed(), QUrl::StrictMode);
            } else if (dav(xml, "propstat")) {
                bool success = false, directory = false;
                while (xml.readNextStartElement()) {
                    if (dav(xml, "status")) success = okStatus(xml);
                    else if (dav(xml, "prop")) {
                        while (xml.readNextStartElement()) {
                            if (dav(xml, "resourcetype")) {
                                while (xml.readNextStartElement()) {
                                    if (dav(xml, "collection")) directory = true;
                                    xml.skipCurrentElement();
                                }
                            } else xml.skipCurrentElement();
                        }
                    } else xml.skipCurrentElement();
                }
                ok |= success;
                collection |= success && directory;
            } else if (dav(xml, "status")) {
                if (!okStatus(xml)) invalid();
                ok = true;
            } else xml.skipCurrentElement();
        }
        if (!ok || !href.isValid() || href.isEmpty() || href.hasQuery() || href.hasFragment()) invalid();
        const auto resolved = folder.resolved(href);
        if (resolved.matches(folder, QUrl::StripTrailingSlash)) {
            if (inventory.exists || !collection) invalid();
            inventory.exists = true;
        } else {
            if (resolved.scheme() != folder.scheme() || resolved.authority() != folder.authority() ||
                !resolved.path().startsWith(folder.path())) invalid();
            const auto key = resolved.path().mid(folder.path().size());
            if (collection && !key.startsWith("b-") && !key.startsWith("r-")) continue;
            if (collection || key.isEmpty() || key.contains('/')) invalid();
            addObject(inventory, key);
        }
    }
    while (!xml.atEnd()) xml.readNext();
    if (!inventory.exists || xml.hasError()) invalid();
    return inventory;
}

class DavStore final : public HttpStore {
public:
    using HttpStore::HttpStore;
    Inventory list() override {
        const QByteArray body = R"(<propfind xmlns="DAV:"><prop><resourcetype/></prop></propfind>)";
        const auto response = request("PROPFIND", url(), body,
            {{"Depth", "1"}, {"Content-Type", "application/xml; charset=utf-8"}}, maxListing);
        if (response.status == 404) return {};
        response.expect({207});
        return davList(url(), response.body);
    }

    void createFolder() override {
        const auto response = request("MKCOL", url());
        response.expect({201});
    }

    QByteArray read(const QString &key, qint64 limit) override {
        const auto response = request("GET", url(key), {}, {}, limit);
        response.expect({200});
        return response.body;
    }

    void create(const QString &key, const QByteArray &data) override {
        // 永不更新已有对象，条件头只是额外保护。不同内容具有不同的对象名。
        const auto response = request("PUT", url(key), data,
            {{"Content-Type", "application/octet-stream"}, {"If-None-Match", "*"}});
        response.expect({201});
    }

private:
    QUrl url(const QString &key = {}) const {
        auto result = session.endpoint;
        auto path = result.path(QUrl::FullyEncoded);
        if (!path.endsWith('/')) path += '/';
        result.setPath(path + folder + '/' + key, QUrl::StrictMode);
        return result;
    }
};
} // namespace

std::unique_ptr<Store> openStore(const Session &session, const QUuid &channel, SyncProgress &progress,
                                 QNetworkAccessManager *network) {
    const auto folder = "zml-sync-v1-" + channel.toString(QUuid::Id128);
    if (session.provider == Provider::Local) return std::make_unique<LocalStore>(session.root, folder, progress);
    if (session.provider == Provider::WebDav) return std::make_unique<DavStore>(session, folder, progress, network);
    if (session.provider == Provider::S3 && session.s3) return s3Store(session, folder, progress, network);
    return driveStore(session, folder, progress, network);
}
} // namespace zml::storage::sync
