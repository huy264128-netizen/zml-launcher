#pragma once

#include "CloudStorage/StorageAccount.hpp"
#include "CloudStorage/StorageCapabilities.hpp"
#include <QNetworkAccessManager>
#include <QPointer>
#include <functional>

namespace zml::storage {

struct AccessGrant {
    QByteArray token;
    QSet<QByteArray> scopes;
};

// 单次检测。销毁时取消网络请求，工作线程只持有本地路径的值副本。
class StorageProbe final : public QObject {
public:
    using Result = std::expected<StorageCapabilities, QString>;
    using Completion = std::function<void(Result)>;
    StorageProbe(QNetworkAccessManager &network, QObject *parent);
    ~StorageProbe() override;
    void start(StorageAccount account, AccessGrant grant, Completion done);

private:
    enum class Request { Options, Properties, List, Quota };
    void request(Request operation);
    void received(Request operation, QNetworkReply &response, const QByteArray &data);
    void abortRequest();
    void finish(QString error = {});
    QNetworkAccessManager &network;
    QPointer<QNetworkReply> reply;
    StorageAccount account;
    AccessGrant grant;
    StorageCapabilities result;
    Completion completion;
};

QNetworkRequest s3ListRequest(const StorageAccount &account, const QDateTime &now);

} // namespace zml::storage
