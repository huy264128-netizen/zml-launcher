#include "AppContext/AppCredentials.hpp"
#include "StorageOAuth_p.hpp"

#include <QDesktopServices>
#include <QTimer>

namespace zml::storage {

StorageOAuth::StorageOAuth(QNetworkAccessManager &network, QObject *parent)
    : QObject(parent), flow(&network, this) {}

void StorageOAuth::start(const StorageAccount &account, bool interactive, Completion done) {
    completion = std::move(done);
    if (!account.usesOAuth()) return finish(tr("此服务不使用 OAuth。"));
    if (auto valid = account.validate(!interactive); !valid) return finish(valid.error());
    const bool google = account.provider == Provider::GoogleDrive;
    const bool dropbox = account.provider == Provider::Dropbox;
    if (google) {
        if (account.clientSecret.isEmpty())
            return finish(tr("请填写 Google 桌面应用的 Client Secret。"));
        flow.setAuthorizationUrl(QUrl("https://accounts.google.com/o/oauth2/v2/auth"));
        flow.setTokenUrl(QUrl("https://oauth2.googleapis.com/token"));
        flow.setRequestedScopeTokens({"https://www.googleapis.com/auth/drive.file"});
        flow.setClientIdentifierSharedKey(account.clientSecret);
    } else if (dropbox) {
        flow.setAuthorizationUrl(QUrl("https://www.dropbox.com/oauth2/authorize"));
        flow.setTokenUrl(QUrl("https://api.dropboxapi.com/oauth2/token"));
        flow.setRequestedScopeTokens({"files.metadata.read", "files.content.read", "files.content.write",
                                      "account_info.read"});
    } else {
        const auto tenant = account.clientId == AppCredentials::Microsoft::clientId
                                ? QStringLiteral("consumers") : QStringLiteral("common");
        const auto base = QStringLiteral("https://login.microsoftonline.com/%1/oauth2/v2.0/").arg(tenant);
        flow.setAuthorizationUrl(QUrl(base + "authorize"));
        flow.setTokenUrl(QUrl(base + "token"));
        flow.setRequestedScopeTokens({"Files.ReadWrite.AppFolder", "offline_access"});
    }
    if (!interactive) {
        // Qt 在令牌响应省略 scope 时使用 requestedScopeTokens。不能把初次申请
        // 但未获批准的权限重新加入本次协商。
        QSet<QByteArray> previous;
        for (const auto &scope : account.grantedScopes) previous.insert(scope.toLatin1());
        flow.setRequestedScopeTokens(flow.requestedScopeTokens().intersect(previous));
    }
    flow.setClientIdentifier(account.clientId);
    flow.setPkceMethod(QOAuth2AuthorizationCodeFlow::PkceMethod::S256);
    flow.setAutoRefresh(false);
    flow.setNetworkRequestModifier(this, [](QNetworkRequest &request, QAbstractOAuth::Stage) {
        request.setTransferTimeout(20000);
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
        request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
        request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    });
    flow.setModifyParametersFunction([google, dropbox](QAbstractOAuth::Stage stage,
                                                        QMultiMap<QString, QVariant> *parameters) {
        if (stage == QAbstractOAuth::Stage::RefreshingAccessToken && !google)
            parameters->remove("client_secret");
        if (stage != QAbstractOAuth::Stage::RequestingAuthorization) return;
        if (google) {
            parameters->insert("access_type", "offline");
            parameters->insert("prompt", "consent");
        } else if (dropbox) {
            parameters->insert("token_access_type", "offline");
        } else {
            parameters->insert("prompt", "select_account");
        }
    });
    connect(&flow, &QAbstractOAuth::requestFailed, this, [this] {
        finish(tr("存储账号授权失败，请检查应用注册和账号权限。"));
    });
    connect(&flow, &QAbstractOAuth2::serverReportedErrorOccurred, this, [this] {
        finish(tr("存储服务拒绝了授权，请重新登录。"));
    });
    connect(&flow, &QAbstractOAuth::granted, this, [this] { finish(); });
    QTimer::singleShot(interactive ? 180000 : 30000, this, [this] { finish(tr("存储授权超时。")); });
    if (!interactive) {
        flow.setRefreshToken(account.refreshToken);
        flow.refreshTokens();
        return;
    }

    // Dropbox 回调 URI 必须与注册值完全匹配。
    handler = new QOAuthHttpServerReplyHandler(QHostAddress::LocalHost, dropbox ? 53683 : 0, this);
    if (!handler->isListening()) return finish(tr("无法监听本地授权回调端口。"));
    handler->setCallbackHost(google ? "127.0.0.1" : "localhost");
    handler->setCallbackPath("/");
    handler->setCallbackText(QStringLiteral("<h1>%1</h1><p>%2</p>")
                                 .arg(tr("已收到授权响应").toHtmlEscaped(),
                                      tr("请返回 ZML 查看授权结果。").toHtmlEscaped()));
    flow.setReplyHandler(handler);
    flow.setState(QUuid::createUuid().toString(QUuid::Id128));
    connect(&flow, &QAbstractOAuth::authorizeWithBrowser, this, [this](const QUrl &url) {
        if (!QDesktopServices::openUrl(url)) finish(tr("无法打开授权浏览器。"));
    });
    flow.grant();
}

void StorageOAuth::finish(QString error) {
    auto done = std::exchange(completion, {});
    if (!done) return;
    if (handler) handler->close();
    if (error.isEmpty() && (flow.refreshToken().isEmpty() || flow.token().isEmpty()))
        error = tr("授权缺少访问令牌或刷新令牌，请重新授权。");
    if (!error.isEmpty()) return done(std::unexpected(std::move(error)));
    done(Tokens{flow.refreshToken(), {flow.token().toUtf8(), flow.grantedScopeTokens()}});
}

} // namespace zml::storage
