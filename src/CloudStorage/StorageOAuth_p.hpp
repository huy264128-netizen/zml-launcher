#pragma once

#include "StorageProbe_p.hpp"
#include <QCoreApplication>
#include <QOAuth2AuthorizationCodeFlow>
#include <QOAuthHttpServerReplyHandler>

namespace zml::storage {

// 每次登录/刷新使用独立的 flow，不复用 MinecraftAuthSession 或上一账号的授权。
class StorageOAuth final : public QObject {
  Q_DECLARE_TR_FUNCTIONS(zml::storage::StorageOAuth)
public:
    struct Tokens {
        QString refreshToken;
        AccessGrant access;
    };
    using Completion = std::function<void(std::expected<Tokens, QString>)>;
    StorageOAuth(QNetworkAccessManager &network, QObject *parent);
    void start(const StorageAccount &account, bool interactive, Completion done);

private:
    void finish(QString error = {});
    QOAuth2AuthorizationCodeFlow flow;
    QOAuthHttpServerReplyHandler *handler = nullptr;
    Completion completion;
};

} // namespace zml::storage
