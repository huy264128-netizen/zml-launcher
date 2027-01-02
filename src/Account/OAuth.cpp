#include "Account/OAuth.hpp"
#include "AppContext/AppCredentials.hpp"

#include <QDateTime>
#include <QDesktopServices>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QUrl>
#include <QUrlQuery>
#include <QUuid>

namespace {
QString extractXuidFromJwt(const QString &jwt) {
  const auto parts = jwt.split('.');
  if (parts.size() < 2)
    return {};
  const auto decoded = QByteArray::fromBase64(
      parts[1].toLatin1(), QByteArray::Base64UrlEncoding);
  const auto doc = QJsonDocument::fromJson(decoded);
  if (!doc.isObject())
    return {};
  const auto obj = doc.object();
  if (obj["xuid"].isString())
    return obj["xuid"].toString();
  if (obj["puid"].isString())
    return obj["puid"].toString();
  return {};
}

QUuid parseMojangUuid(const QString &raw) {
  QString clean = raw.trimmed();
  clean.remove('-');
  if (clean.size() != 32)
    return {};
  const QString formatted =
      QStringLiteral("{%1-%2-%3-%4-%5}")
          .arg(clean.mid(0, 8), clean.mid(8, 4), clean.mid(12, 4),
               clean.mid(16, 4), clean.mid(20, 12));
  return QUuid::fromString(formatted);
}

QString xstsErrorMessage(qint64 xerr) {
  switch (xerr) {
  case 2148916233LL:
    return QObject::tr("该微软账号尚未创建 Xbox 档案，请先登录 Xbox 创建玩家代号。");
  case 2148916235LL:
    return QObject::tr("Xbox Live 在当前账号所在国家或地区不可用。");
  case 2148916236LL:
  case 2148916237LL:
    return QObject::tr("该账号需要在 Xbox 页面完成成人验证。");
  case 2148916238LL:
    return QObject::tr("未成年人账号需要由家长加入微软家庭组后才能登录。");
  default:
    return {};
  }
}
} // namespace

MicrosoftAuth::MicrosoftAuth(QObject *parent)
    : QObject(parent), network(this), oauth(&network, this),
      handler(QHostAddress::LocalHost, 0, this) {
  // 仅在用户发起登录时监听回环地址。
  handler.close();
  // 应用注册需配置桌面客户端回调 http://localhost/。
  // 微软对 localhost 回调忽略端口，允许使用系统分配的空闲端口。
  handler.setCallbackHost(QStringLiteral("localhost"));
  handler.setCallbackPath(QStringLiteral("/"));
  handler.setCallbackText(QStringLiteral(
      "<html><body>Sign-in response received. You can return to ZML.</body></html>"));
  browserTimeout.setSingleShot(true);
  connect(&browserTimeout, &QTimer::timeout, this, [this] {
    fail(tr("等待浏览器授权超时，请重试。"));
  });
  connect(&oauth, &QAbstractOAuth::statusChanged, this, [this](QAbstractOAuth::Status status) {
    if (status == QAbstractOAuth::Status::TemporaryCredentialsReceived)
      browserTimeout.stop(); // 令牌请求另有网络超时。
  });
  oauth.setReplyHandler(&handler);
  oauth.setClientIdentifier(AppCredentials::Microsoft::clientId);
  oauth.setAuthorizationUrl(QUrl(QStringLiteral(
      "https://login.microsoftonline.com/consumers/oauth2/v2.0/authorize")));
  const QUrl tokenUrl(QStringLiteral(
      "https://login.microsoftonline.com/consumers/oauth2/v2.0/token"));
  oauth.setTokenUrl(tokenUrl);
  oauth.setRequestedScopeTokens({QByteArrayLiteral("XboxLive.signin"),
                                 QByteArrayLiteral("offline_access")});
  oauth.setPkceMethod(QOAuth2AuthorizationCodeFlow::PkceMethod::S256);
  // 令牌交由调用方管理，避免后台刷新产生未交付的新令牌。
  oauth.setAutoRefresh(false);
  network.setTransferTimeout(30000);
  oauth.setModifyParametersFunction(
      [](QAbstractOAuth::Stage stage,
         QMultiMap<QString, QVariant> *parameters) {
        if (stage == QAbstractOAuth::Stage::RequestingAuthorization) {
          parameters->replace(QStringLiteral("prompt"),
                              QStringLiteral("select_account"));
        }
      });

  connect(&oauth, &QAbstractOAuth::authorizeWithBrowser, this,
          [this](const QUrl &url) {
            if (!QDesktopServices::openUrl(url))
              fail(tr("无法打开登录浏览器。"));
          });
  connect(&oauth, &QAbstractOAuth::granted, this, &MicrosoftAuth::onGranted);
  connect(&oauth, &QAbstractOAuth::requestFailed, this,
          [this](QAbstractOAuth::Error error) {
            fail(tr("微软认证请求失败（错误码 %1）。").arg(static_cast<int>(error)));
          });
  connect(&oauth, &QAbstractOAuth2::serverReportedErrorOccurred, this,
          [this](const QString &error, const QString &, const QUrl &) {
            // 不转发服务端原始描述或 URL，避免敏感响应进入日志。
            fail(error == QStringLiteral("access_denied")
                     ? tr("微软登录已取消或未获授权。")
                     : tr("微软服务器拒绝了认证请求。"));
          });
}

void MicrosoftAuth::aquire() {
  if (acquiring)
    return;

  acquiring = true;
  if (!handler.listen(QHostAddress::LocalHost, 0)) {
    fail(tr("无法监听本地登录回调端口。"));
    return;
  }
  // 清除旧令牌，避免新响应缺字段时误用上一个账号的数据。
  oauth.setToken({});
  oauth.setRefreshToken({});
  oauth.setState(QUuid::createUuid().toString(QUuid::Id128));
  browserTimeout.start(180000);
  oauth.grant();
}

void MicrosoftAuth::onGranted() {
  if (!acquiring)
    return;
  const QString refreshToken = oauth.refreshToken();
  const QString accessToken = oauth.token();
  if (refreshToken.isEmpty() || accessToken.isEmpty()) {
    fail(tr("微软认证响应缺少访问令牌或刷新令牌。"));
    return;
  }
  acquiring = false;
  browserTimeout.stop();
  handler.close();
  emit aquired(refreshToken, accessToken);
}

void MicrosoftAuth::fail(const QString &message) {
  if (!acquiring)
    return;
  acquiring = false;
  browserTimeout.stop();
  handler.close();
  emit failed(message);
}

MinecraftAuthSession::MinecraftAuthSession(QObject *parent)
    : QObject(parent), network(this), browserAuth(this) {
  network.setTransferTimeout(30000);
  connect(&browserAuth, &MicrosoftAuth::aquired, this,
          [this](const QString &refreshToken, const QString &accessToken) {
            if (!busy)
              return;
            pending.refreshToken = refreshToken;
            requestXboxLive(accessToken);
          });
  connect(&browserAuth, &MicrosoftAuth::failed, this,
          [this](const QString &message) { fail(message); });
}

QNetworkRequest
MinecraftAuthSession::makeRequest(const QUrl &url, const QByteArray &contentType,
                                  const QString &bearerToken) const {
  QNetworkRequest request(url);
  request.setTransferTimeout(30000);
  request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                       QNetworkRequest::ManualRedirectPolicy);
  request.setRawHeader("Accept", "application/json");
  if (!contentType.isEmpty())
    request.setHeader(QNetworkRequest::ContentTypeHeader, contentType);
  if (!bearerToken.isEmpty())
    request.setRawHeader("Authorization",
                         ("Bearer " + bearerToken).toUtf8());
  return request;
}

void MinecraftAuthSession::signIn() {
  if (busy)
    return;
  busy = true;
  pending = MicrosoftOnlineProfile{};
  xblUserHash.clear();
  emit stageChanged(tr("正在打开浏览器进行微软登录…"));
  browserAuth.aquire();
}

void MinecraftAuthSession::exchangeMicrosoftTokens(const QString &refreshToken,
                                                   const QString &msAccessToken) {
  if (busy)
    return;
  if (msAccessToken.isEmpty()) {
    emit failed(tr("缺少微软访问令牌。"));
    return;
  }
  busy = true;
  pending = MicrosoftOnlineProfile{};
  pending.refreshToken = refreshToken;
  xblUserHash.clear();
  requestXboxLive(msAccessToken);
}

void MinecraftAuthSession::refresh(const MicrosoftOnlineProfile &profile) {
  if (busy)
    return;
  if (profile.refreshToken.isEmpty()) {
    emit failed(tr("该微软账号缺少刷新令牌，请重新登录。"));
    return;
  }
  busy = true;
  pending = profile;
  pending.invalidateSession();
  pending.xuid.clear();
  xblUserHash.clear();
  emit stageChanged(tr("正在刷新微软令牌…"));

  QUrlQuery form;
  form.addQueryItem(QStringLiteral("client_id"),
                    AppCredentials::Microsoft::clientId);
  form.addQueryItem(QStringLiteral("grant_type"),
                    QStringLiteral("refresh_token"));
  form.addQueryItem(QStringLiteral("refresh_token"), profile.refreshToken);
  form.addQueryItem(QStringLiteral("scope"),
                    QStringLiteral("XboxLive.signin offline_access"));

  auto *reply = network.post(
      makeRequest(endpoints.msTokenUrl, "application/x-www-form-urlencoded"),
      form.toString(QUrl::FullyEncoded).toUtf8().replace("+", "%2B"));
  connect(reply, &QNetworkReply::finished, this, [this, reply] {
    reply->deleteLater();
    if (!busy)
      return;
    const int status =
        reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const auto doc = QJsonDocument::fromJson(reply->readAll());
    if (reply->error() != QNetworkReply::NoError || status != 200 ||
        !doc.isObject()) {
      const auto err = doc.object()["error"].toString();
      if (err == QStringLiteral("invalid_grant"))
        fail(tr("微软登录已过期或被撤销，请重新登录。"));
      else
        fail(tr("刷新微软令牌失败（HTTP %1）。").arg(status));
      return;
    }
    const auto obj = doc.object();
    const auto accessToken = obj["access_token"].toString();
    const auto newRefresh = obj["refresh_token"].toString();
    if (accessToken.isEmpty()) {
      fail(tr("刷新微软令牌响应缺少访问令牌。"));
      return;
    }
    if (!newRefresh.isEmpty())
      pending.refreshToken = newRefresh;
    requestXboxLive(accessToken);
  });
}

void MinecraftAuthSession::requestXboxLive(const QString &msAccessToken) {
  emit stageChanged(tr("正在连接 Xbox Live…"));
  const QJsonObject payload{
      {QStringLiteral("Properties"),
       QJsonObject{{QStringLiteral("AuthMethod"), QStringLiteral("RPS")},
                   {QStringLiteral("SiteName"),
                    QStringLiteral("user.auth.xboxlive.com")},
                   {QStringLiteral("RpsTicket"),
                    QStringLiteral("d=") + msAccessToken}}},
      {QStringLiteral("RelyingParty"),
       QStringLiteral("http://auth.xboxlive.com")},
      {QStringLiteral("TokenType"), QStringLiteral("JWT")}};

  auto *reply =
      network.post(makeRequest(endpoints.xblUrl, "application/json"),
                   QJsonDocument(payload).toJson(QJsonDocument::Compact));
  connect(reply, &QNetworkReply::finished, this, [this, reply] {
    reply->deleteLater();
    if (!busy)
      return;
    const int status =
        reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const auto doc = QJsonDocument::fromJson(reply->readAll());
    if (reply->error() != QNetworkReply::NoError || status != 200 ||
        !doc.isObject()) {
      fail(tr("Xbox Live 认证失败（HTTP %1）。").arg(status));
      return;
    }
    const auto obj = doc.object();
    const auto token = obj["Token"].toString();
    const auto notAfter =
        QDateTime::fromString(obj["NotAfter"].toString(), Qt::ISODateWithMs);
    const auto xui =
        obj["DisplayClaims"].toObject()["xui"].toArray();
    const auto uhs = xui.isEmpty() ? QString{} : xui.first().toObject()["uhs"].toString();
    if (token.isEmpty() || uhs.isEmpty()) {
      fail(tr("Xbox Live 响应缺少令牌或用户哈希。"));
      return;
    }
    pending.xboxLiveToken = {
        token, notAfter.isValid()
                   ? notAfter.toUTC()
                   : QDateTime::currentDateTimeUtc().addSecs(3600)};
    xblUserHash = uhs;
    requestXsts(token);
  });
}

void MinecraftAuthSession::requestXsts(const QString &xblToken) {
  emit stageChanged(tr("正在获取 XSTS 授权…"));
  const QJsonObject payload{
      {QStringLiteral("Properties"),
       QJsonObject{{QStringLiteral("SandboxId"), QStringLiteral("RETAIL")},
                   {QStringLiteral("UserTokens"), QJsonArray{xblToken}}}},
      {QStringLiteral("RelyingParty"),
       QStringLiteral("rp://api.minecraftservices.com/")},
      {QStringLiteral("TokenType"), QStringLiteral("JWT")}};

  auto *reply =
      network.post(makeRequest(endpoints.xstsUrl, "application/json"),
                   QJsonDocument(payload).toJson(QJsonDocument::Compact));
  connect(reply, &QNetworkReply::finished, this, [this, reply] {
    reply->deleteLater();
    if (!busy)
      return;
    const int status =
        reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const auto doc = QJsonDocument::fromJson(reply->readAll());
    if (status == 401 && doc.isObject()) {
      const auto xerr = doc.object()["XErr"].toInteger(0);
      const auto known = xstsErrorMessage(xerr);
      fail(known.isEmpty()
               ? tr("XSTS 认证被拒绝（XErr %1）。").arg(xerr)
               : known);
      return;
    }
    if (reply->error() != QNetworkReply::NoError || status != 200 ||
        !doc.isObject()) {
      fail(tr("XSTS 授权失败（HTTP %1）。").arg(status));
      return;
    }
    const auto obj = doc.object();
    const auto token = obj["Token"].toString();
    const auto notAfter =
        QDateTime::fromString(obj["NotAfter"].toString(), Qt::ISODateWithMs);
    const auto xui =
        obj["DisplayClaims"].toObject()["xui"].toArray();
    const auto xuiObj = xui.isEmpty() ? QJsonObject{} : xui.first().toObject();
    const auto uhs = xuiObj["uhs"].toString();
    if (token.isEmpty() || uhs.isEmpty() || uhs != xblUserHash) {
      fail(tr("XSTS 响应令牌无效或用户哈希不匹配。"));
      return;
    }
    if (const auto xid = xuiObj["xid"].toString(); !xid.isEmpty())
      pending.xuid = xid;
    pending.xstsToken = {
        token, notAfter.isValid()
                   ? notAfter.toUTC()
                   : QDateTime::currentDateTimeUtc().addSecs(3600)};
    requestMinecraftToken(token);
  });
}

void MinecraftAuthSession::requestMinecraftToken(const QString &xstsToken) {
  emit stageChanged(tr("正在获取 Minecraft 访问令牌…"));
  const QJsonObject payload{
      {QStringLiteral("identityToken"),
       QStringLiteral("XBL3.0 x=") + xblUserHash + QStringLiteral(";") +
           xstsToken}};

  auto *reply =
      network.post(makeRequest(endpoints.mcLoginUrl, "application/json"),
                   QJsonDocument(payload).toJson(QJsonDocument::Compact));
  connect(reply, &QNetworkReply::finished, this, [this, reply] {
    reply->deleteLater();
    if (!busy)
      return;
    const int status =
        reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const auto doc = QJsonDocument::fromJson(reply->readAll());
    if (reply->error() != QNetworkReply::NoError || status != 200 ||
        !doc.isObject()) {
      fail(tr("获取 Minecraft 访问令牌失败（HTTP %1）。").arg(status));
      return;
    }
    const auto obj = doc.object();
    const auto token = obj["access_token"].toString();
    const auto expiresIn = obj["expires_in"].toInteger(0);
    if (token.trimmed().isEmpty() || token == "0" || expiresIn <= 60) {
      fail(tr("Minecraft 认证响应缺少有效访问令牌。"));
      return;
    }
    pending.minecraftAccessToken = {
        token, QDateTime::currentDateTimeUtc().addSecs(expiresIn)};
    if (pending.xuid.isEmpty())
      pending.xuid = extractXuidFromJwt(token);
    checkOwnership();
  });
}

void MinecraftAuthSession::checkOwnership() {
  emit stageChanged(tr("正在检查 Minecraft: Java Edition 所有权…"));
  auto *reply = network.get(makeRequest(endpoints.mcEntitlementsUrl, {},
                                        pending.minecraftAccessToken.value));
  connect(reply, &QNetworkReply::finished, this, [this, reply] {
    reply->deleteLater();
    if (!busy)
      return;
    const int status =
        reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const auto doc = QJsonDocument::fromJson(reply->readAll());
    if (reply->error() != QNetworkReply::NoError || status != 200 ||
        !doc.isObject()) {
      fail(tr("检查游戏所有权失败（HTTP %1）。").arg(status));
      return;
    }
    bool ownsJava = false;
    for (const auto &entry : doc.object()["items"].toArray()) {
      const auto name = entry.toObject()["name"].toString();
      if (name == QStringLiteral("product_minecraft") ||
          name == QStringLiteral("game_minecraft")) {
        ownsJava = true;
        break;
      }
    }
    if (!ownsJava) {
      fail(tr("该微软账号未拥有 Minecraft: Java Edition。"));
      return;
    }
    fetchProfile();
  });
}

void MinecraftAuthSession::fetchProfile() {
  emit stageChanged(tr("正在获取 Minecraft 玩家资料…"));
  auto *reply = network.get(makeRequest(endpoints.mcProfileUrl, {},
                                        pending.minecraftAccessToken.value));
  connect(reply, &QNetworkReply::finished, this, [this, reply] {
    reply->deleteLater();
    if (!busy)
      return;
    const int status =
        reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (status == 404) {
      fail(tr("该微软账号尚未创建 Minecraft 玩家档案。"));
      return;
    }
    const auto doc = QJsonDocument::fromJson(reply->readAll());
    if (reply->error() != QNetworkReply::NoError || status != 200 ||
        !doc.isObject()) {
      fail(tr("获取 Minecraft 玩家资料失败（HTTP %1）。").arg(status));
      return;
    }
    const auto obj = doc.object();
    const auto name = obj["name"].toString().trimmed();
    const auto id = parseMojangUuid(obj["id"].toString());
    if (name.isEmpty() || id.isNull()) {
      fail(tr("Minecraft 玩家资料缺少有效的用户名或 UUID。"));
      return;
    }
    if (!pending.uuid.isNull() && pending.uuid != id) {
      fail(tr("刷新返回的玩家 UUID 与所选账号不符，请重新登录。"));
      return;
    }
    if (pending.minecraftAccessToken.isExpired()) {
      fail(tr("游戏令牌已过期，请重新登录。"));
      return;
    }
    pending.username = name;
    pending.displayName = name;
    pending.uuid = id;
    pending.skins = obj.value("skins");
    auto &account = pending.verifiedAccount;
    account.username = name;
    account.uuid = id;
    account.accessToken = pending.minecraftAccessToken.value;
    account.markVerified(pending.minecraftAccessToken.expiresAt);
    account.xuid = pending.xuid;
    account.clientId = AppCredentials::Microsoft::clientId;
    finishSuccess();
  });
}

void MinecraftAuthSession::finishSuccess() {
  if (!busy)
    return;
  busy = false;
  auto result = pending;
  pending = {};
  xblUserHash.clear();
  emit stageChanged(tr("微软正版登录完成：%1").arg(result.username));
  emit authenticated(std::move(result));
}

void MinecraftAuthSession::fail(const QString &message) {
  if (!busy)
    return;
  busy = false;
  pending = {};
  xblUserHash.clear();
  emit failed(message);
}
