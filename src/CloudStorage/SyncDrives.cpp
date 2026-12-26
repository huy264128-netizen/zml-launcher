#include "SyncHttp_p.hpp"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QUrlQuery>

namespace zml::storage::sync {
namespace {
constexpr int maxPages = 1024;
const QString driveFiles = QStringLiteral("https://www.googleapis.com/drive/v3/files");
const QString graph = QStringLiteral("https://graph.microsoft.com/v1.0/me/drive/");
const QString appChildren = graph + "special/approot/children";
const QString dropboxApi = QStringLiteral("https://api.dropboxapi.com/2/files/");
const QString dropboxContent = QStringLiteral("https://content.dropboxapi.com/2/files/");

[[noreturn]] void invalidResponse() {
    fail(QCoreApplication::translate("CloudStorage", "网盘返回了无效或不完整的文件信息。"));
}

QByteArray json(const QJsonObject &object) {
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

QJsonObject object(const Response &response) {
    response.expect({200, 201});
    const auto data = QJsonDocument::fromJson(response.body);
    if (!data.isObject()) invalidResponse();
    return data.object();
}

QString identifier(const QJsonObject &entry) {
    static const QRegularExpression safe(QStringLiteral(R"(\A[A-Za-z0-9_!~-][A-Za-z0-9_.!~-]{0,511}\z)"));
    const auto id = entry.value("id").toString();
    if (!safe.match(id).hasMatch()) invalidResponse();
    return id;
}

QString nameOf(const QJsonObject &entry) {
    const auto name = entry.value("name").toString();
    if (name.isEmpty()) invalidResponse();
    return name;
}

class DropboxStore final : public HttpStore {
public:
    using HttpStore::HttpStore;
    Inventory list() override {
        Inventory inventory;
        QString cursor;
        for (int page = 0; page < maxPages; ++page) {
            const auto response = page == 0 ? call("list_folder", {{"path", "/" + folder}, {"recursive", false}})
                                            : call("list_folder/continue", {{"cursor", cursor}});
            if (page == 0 && response.status == 409) {
                const auto error = QJsonDocument::fromJson(response.body).object().value("error").toObject();
                if (error.value(".tag") == "path" && error.value("path").toObject().value(".tag") == "not_found")
                    return {};
            }
            const auto data = object(response);
            if (!data.value("entries").isArray() || !data.value("has_more").isBool()) invalidResponse();
            inventory.exists = true;
            const auto entries = data.value("entries").toArray();
            for (const auto &item : entries) {
                const auto entry = item.toObject();
                const auto name = nameOf(entry);
                if (!name.startsWith("b-") && !name.startsWith("r-")) continue;
                if (entry.value(".tag") != "file") invalidResponse();
                addObject(inventory, name);
            }
            if (!data.value("has_more").toBool()) return inventory;
            const auto next = data.value("cursor").toString();
            if (next.isEmpty() || next == cursor) invalidResponse();
            cursor = next;
        }
        invalidResponse();
    }

    void createFolder() override {
        const auto result = object(call("create_folder_v2", {{"path", "/" + folder}, {"autorename", false}}));
        if (nameOf(result.value("metadata").toObject()) != folder) invalidResponse();
    }

    QByteArray read(const QString &key, qint64 limit) override {
        const auto response = request("POST", QUrl(dropboxContent + "download"), {},
            {{"Dropbox-API-Arg", json({{"path", "/" + folder + "/" + key}})}}, limit);
        response.expect({200});
        return response.body;
    }

    void create(const QString &key, const QByteArray &data) override {
        const auto args = json({{"path", "/" + folder + "/" + key}, {"mode", "add"},
                                {"autorename", false}, {"strict_conflict", true}, {"mute", true}});
        const auto entry = object(request("POST", QUrl(dropboxContent + "upload"), data,
            {{"Dropbox-API-Arg", args}, {"Content-Type", "application/octet-stream"}}));
        if (nameOf(entry) != key || entry.value("size").toInteger(-1) != data.size()) invalidResponse();
    }

private:
    Response call(const QString &name, const QJsonObject &args) {
        return request("POST", QUrl(dropboxApi + name), json(args), {{"Content-Type", "application/json"}}, maxListing);
    }
};

class DriveStore final : public HttpStore {
public:
    using HttpStore::HttpStore;

    Inventory list() override {
        const auto previous = folderId;
        folderId.clear();
        ids.clear();
        Inventory inventory;
        enumerate(true, inventory);
        if (!previous.isEmpty() && previous != folderId) fail(QCoreApplication::translate("CloudStorage", "云端同步目录已被替换，请重新预览。"));
        inventory.exists = !folderId.isEmpty();
        if (inventory.exists) enumerate(false, inventory);
        return inventory;
    }

    void createFolder() override {
        const QJsonObject metadata = google()
            ? QJsonObject{{"name", folder}, {"mimeType", "application/vnd.google-apps.folder"}, {"parents", QJsonArray{"root"}}}
            : QJsonObject{{"name", folder}, {"folder", QJsonObject{}}, {"@microsoft.graph.conflictBehavior", "fail"}};
        const auto entry = object(request("POST", QUrl(google() ? driveFiles + "?fields=id,name" : appChildren),
                                          json(metadata), {{"Content-Type", "application/json"}}));
        if (nameOf(entry) != folder) invalidResponse();
        folderId = identifier(entry);
    }

    QByteArray read(const QString &key, qint64 limit) override {
        const auto id = ids.value(key);
        if (id.isEmpty()) invalidResponse();
        const QUrl url(google() ? driveFiles + "/" + id + "?alt=media" : graph + "items/" + id + "/content");
        auto response = request("GET", url, {}, {}, limit);
        if (!google() && response.status == 302) {
            // Graph 的一次性下载地址仅允许微软 HTTPS 域，禁止携带 OAuth 请求头或继续重定向。
            const auto &redirect = response.redirect;
            const auto host = redirect.host();
            if (redirect.port(443) != 443 || (!host.endsWith(".1drv.com") && !host.endsWith(".sharepoint.com") &&
                                              !host.endsWith(".onedrive.com"))) invalidResponse();
            response = request("GET", redirect, {}, {}, limit, false);
        }
        response.expect({200});
        return response.body;
    }

    void create(const QString &key, const QByteArray &data) override {
        if (ids.contains(key) || folderId.isEmpty()) invalidResponse();
        Response response{};
        if (google()) {
            const auto boundary = "zml-" + QUuid::createUuid().toByteArray(QUuid::Id128);
            const auto metadata = json({{"name", key}, {"parents", QJsonArray{folderId}}});
            const auto body = "--" + boundary + "\r\nContent-Type: application/json; charset=UTF-8\r\n\r\n" +
                metadata + "\r\n--" + boundary + "\r\nContent-Type: application/octet-stream\r\n\r\n" +
                data + "\r\n--" + boundary + "--\r\n";
            response = request("POST", QUrl("https://www.googleapis.com/upload/drive/v3/files?uploadType=multipart&fields=id,name,size"),
                               body, {{"Content-Type", "multipart/related; boundary=" + boundary}});
        } else {
            const auto url = graph + "items/" + folderId + ":/" + key + ":/content?@microsoft.graph.conflictBehavior=fail";
            response = request("PUT", QUrl(url), data,
                               {{"Content-Type", "application/octet-stream"}, {"If-None-Match", "*"}});
            response.expect({201});
        }
        const auto entry = object(response);
        const auto size = google() ? entry.value("size").toString().toLongLong() : entry.value("size").toInteger(-1);
        if (nameOf(entry) != key || size != data.size()) invalidResponse();
        ids.insert(key, identifier(entry));
    }

private:
    bool google() const { return session.provider == Provider::GoogleDrive; }

    void enumerate(bool root, Inventory &inventory) {
        QString next;
        for (int page = 0; page < maxPages; ++page) {
            QUrl url;
            if (google()) {
                url = QUrl(driveFiles);
                auto query = "'" + (root ? QStringLiteral("root") : folderId) + "' in parents and trashed = false";
                if (root) query += " and name = '" + folder + "'";
                QUrlQuery parameters;
                parameters.addQueryItem("q", query);
                parameters.addQueryItem("pageSize", "1000");
                parameters.addQueryItem("fields", "nextPageToken,incompleteSearch,files(id,name,mimeType)");
                if (!next.isEmpty()) parameters.addQueryItem("pageToken", QString::fromLatin1(QUrl::toPercentEncoding(next)));
                url.setQuery(parameters);
            } else {
                const auto path = root ? appChildren : graph + "items/" + folderId + "/children";
                url = QUrl(next.isEmpty() ? path + "?$select=id,name,folder,file&$top=200" : next, QUrl::StrictMode);
                if (url.authority() != "graph.microsoft.com" || !url.path().startsWith("/v1.0/")) invalidResponse();
            }
            const auto data = object(request("GET", url, {}, {}, maxListing));
            const auto entries = data.value(google() ? "files" : "value");
            if (!entries.isArray() || data.value("incompleteSearch").toBool()) invalidResponse();
            for (const auto &item : entries.toArray()) {
                const auto entry = item.toObject();
                const auto name = nameOf(entry);
                const bool directory = google() ? entry.value("mimeType") == "application/vnd.google-apps.folder"
                                                : entry.value("folder").isObject();
                if (root) {
                    if (name != folder) continue;
                    if (!directory || !folderId.isEmpty()) fail(QCoreApplication::translate("CloudStorage", "网盘存在重名的同步目录，已停止。"));
                    folderId = identifier(entry);
                } else {
                    if (!name.startsWith("b-") && !name.startsWith("r-")) continue;
                    if (directory || (!google() && !entry.value("file").isObject())) invalidResponse();
                    addObject(inventory, name);
                    ids.insert(name, identifier(entry));
                }
            }
            const auto token = data.value(google() ? "nextPageToken" : "@odata.nextLink");
            if (token.isUndefined()) return;
            if (!token.isString() || token.toString().isEmpty() || token.toString() == next) invalidResponse();
            next = token.toString();
        }
        invalidResponse();
    }

    QString folderId;
    QHash<QString, QString> ids;
};
} // namespace

std::unique_ptr<Store> driveStore(const Session &session, const QString &folder, SyncProgress &progress,
                                 QNetworkAccessManager *network) {
    if (session.provider == Provider::GoogleDrive || session.provider == Provider::OneDrive)
        return std::make_unique<DriveStore>(session, folder, progress, network);
    if (session.provider == Provider::Dropbox)
        return std::make_unique<DropboxStore>(session, folder, progress, network);
    fail(QCoreApplication::translate("CloudStorage", "此存储服务尚未确认读写能力，已停止同步。"));
}
} // namespace zml::storage::sync
