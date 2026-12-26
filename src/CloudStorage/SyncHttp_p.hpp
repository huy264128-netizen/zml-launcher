#pragma once
#include "Sync_p.hpp"

namespace zml::storage::sync {
void addObject(Inventory &inventory, const QString &name);

struct Response {
    int status;
    QByteArray body;
    QUrl redirect;
    void expect(std::initializer_list<int> accepted) const;
};

// 创建和调用均在同一工作线程。一次只缓冲一个有上限的响应。
class HttpStore : public Store {
public:
    HttpStore(const Session &session, const QString &folder, SyncProgress &progress, QNetworkAccessManager *network);

protected:
    using Headers = QList<QPair<QByteArray, QByteArray>>;
    Response request(const QByteArray &method, const QUrl &url, const QByteArray &data = {},
                     const Headers &headers = {}, qint64 limit = 256 * 1024, bool authenticate = true);
    Session session;
    QString folder;
    SyncProgress &progress;

private:
    std::unique_ptr<QNetworkAccessManager> owned;
    QNetworkAccessManager &network;
};

std::unique_ptr<Store> s3Store(const Session &session, const QString &folder, SyncProgress &progress,
                              QNetworkAccessManager *network);
std::unique_ptr<Store> driveStore(const Session &session, const QString &folder, SyncProgress &progress,
                                 QNetworkAccessManager *network);
} // namespace zml::storage::sync
