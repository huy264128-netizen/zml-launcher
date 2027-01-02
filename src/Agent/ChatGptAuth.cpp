#include "Agent/ChatGptAuth.hpp"
#include <QCryptographicHash>
#include <QDateTime>
#include <QDesktopServices>
#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRandomGenerator>
#include <QTcpServer>
#include <QTcpSocket>
#include <QUrlQuery>
#include <array>

namespace zml::agent {
namespace {
QByteArray randomBase64Url(int byteCount) {
  QByteArray bytes(byteCount, Qt::Uninitialized);
  auto *rng = QRandomGenerator::system();
  for (int i = 0; i < byteCount; i += 4) {
    const quint32 value = rng->generate();
    const int remain = qMin(4, byteCount - i);
    for (int j = 0; j < remain; ++j)
      bytes[i + j] = static_cast<char>((value >> (j * 8)) & 0xff);
  }
  return bytes.toBase64(QByteArray::Base64UrlEncoding |
                        QByteArray::OmitTrailingEquals);
}

QNetworkRequest makeTokenRequest(const QUrl &url) {
  QNetworkRequest request(url);
  request.setTransferTimeout(30000);
  request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                       QNetworkRequest::ManualRedirectPolicy);
  request.setAttribute(QNetworkRequest::CookieLoadControlAttribute,
                       QNetworkRequest::Manual);
  request.setAttribute(QNetworkRequest::CookieSaveControlAttribute,
                       QNetworkRequest::Manual);
  request.setHeader(QNetworkRequest::ContentTypeHeader,
                    QStringLiteral("application/x-www-form-urlencoded"));
  request.setRawHeader("Accept", "application/json");
  return request;
}

void writeHttpResponse(QTcpSocket *socket, const QByteArray &status,
                       const QByteArray &body) {
  const QByteArray response =
      "HTTP/1.1 " + status +
      "\r\nConnection: close\r\nContent-Type: text/html; charset=utf-8\r\n"
      "Content-Length: " +
      QByteArray::number(body.size()) + "\r\n\r\n" + body;
  socket->write(response);
  socket->disconnectFromHost();
}
} // namespace

ChatGptAuth::ChatGptAuth(QObject *parent) : QObject(parent) {
  timeout.setSingleShot(true);
  connect(&timeout, &QTimer::timeout, this,
          [this] { fail(tr("等待 ChatGPT 浏览器登录超时，请重试。")); });
}

ChatGptAuth::~ChatGptAuth() { stopInternal(); }

void ChatGptAuth::setEndpoints(ChatGptAuthEndpoints next) {
  endpoints = std::move(next);
}

quint16 ChatGptAuth::listeningPort() const {
  return server && server->isListening() ? server->serverPort() : 0;
}

void ChatGptAuth::extractJwtMetadata(const QByteArray &jwt, QString &accountId,
                                     QString &email, qint64 &expiresAt) {
  const auto parts = jwt.split('.');
  if (parts.size() < 2)
    return;
  const auto decoded =
      QByteArray::fromBase64(parts[1], QByteArray::Base64UrlEncoding);
  const auto doc = QJsonDocument::fromJson(decoded);
  if (!doc.isObject())
    return;
  const auto obj = doc.object();
  if (accountId.isEmpty()) {
    const auto authClaim =
        obj[QStringLiteral("https://api.openai.com/auth")].toObject();
    const auto id =
        authClaim[QStringLiteral("chatgpt_account_id")].toString().trimmed();
    if (!id.isEmpty())
      accountId = id;
  }
  if (email.isEmpty()) {
    const auto addr = obj[QStringLiteral("email")].toString().trimmed();
    if (!addr.isEmpty())
      email = addr;
  }
  if (expiresAt <= 0) {
    const auto exp = obj[QStringLiteral("exp")].toInteger(0);
    if (exp > 0)
      expiresAt = exp;
  }
}

void ChatGptAuth::signIn() {
  if (active)
    return;
  active = true;
  codeVerifier = randomBase64Url(32);
  expectedState = QString::fromLatin1(randomBase64Url(16));

  server = new QTcpServer(this);
  connect(server, &QTcpServer::newConnection, this,
          &ChatGptAuth::handleConnection);
  if (!server->listen(QHostAddress::LocalHost, endpoints.callbackPort)) {
    fail(tr("无法监听本地回调端口 %1，请关闭占用该端口的程序后重试。")
             .arg(endpoints.callbackPort));
    return;
  }

  activeRedirectUri = QStringLiteral("http://localhost:%1/auth/callback")
                          .arg(server->serverPort());
  const auto challenge =
      QCryptographicHash::hash(codeVerifier, QCryptographicHash::Sha256)
          .toBase64(QByteArray::Base64UrlEncoding |
                    QByteArray::OmitTrailingEquals);

  QUrl url = endpoints.authorizeUrl;
  QUrlQuery query;
  query.addQueryItem(QStringLiteral("response_type"), QStringLiteral("code"));
  query.addQueryItem(QStringLiteral("client_id"), endpoints.clientId);
  query.addQueryItem(QStringLiteral("redirect_uri"), activeRedirectUri);
  query.addQueryItem(QStringLiteral("scope"),
                     QStringLiteral("openid profile email offline_access"));
  query.addQueryItem(QStringLiteral("code_challenge"),
                     QString::fromLatin1(challenge));
  query.addQueryItem(QStringLiteral("code_challenge_method"),
                     QStringLiteral("S256"));
  query.addQueryItem(QStringLiteral("state"), expectedState);
  query.addQueryItem(QStringLiteral("id_token_add_organizations"),
                     QStringLiteral("true"));
  query.addQueryItem(QStringLiteral("codex_cli_simplified_flow"),
                     QStringLiteral("true"));
  query.addQueryItem(QStringLiteral("originator"),
                     QStringLiteral("codex_cli_rs"));
  url.setQuery(query);

  timeout.start(180000);
  const bool opened = endpoints.openBrowser ? endpoints.openBrowser(url)
                                            : QDesktopServices::openUrl(url);
  if (!opened)
    fail(tr("无法打开浏览器进行 ChatGPT 登录。"));
}

void ChatGptAuth::handleConnection() {
  while (server && server->hasPendingConnections()) {
    auto *socket = server->nextPendingConnection();
    connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
    connect(socket, &QTcpSocket::readyRead, this,
            [this, socket, buffer = QByteArray{}]() mutable {
              buffer += socket->readAll();
              const auto headerEnd = buffer.indexOf("\r\n\r\n");
              if (headerEnd < 0)
                return;
              const auto firstLineEnd = buffer.indexOf("\r\n");
              const auto requestLine =
                  QString::fromLatin1(buffer.left(firstLineEnd));
              const auto parts = requestLine.split(' ');
              if (parts.size() < 2) {
                writeHttpResponse(
                    socket, "400 Bad Request",
                    "<html><body>" + tr("请求无效。").toHtmlEscaped().toUtf8() +
                        "</body></html>");
                return;
              }
              const QUrl target = QUrl::fromEncoded(parts[1].toLatin1());
              if (target.path() != QStringLiteral("/auth/callback")) {
                writeHttpResponse(
                    socket, "404 Not Found",
                    "<html><body>" + tr("未找到页面").toHtmlEscaped().toUtf8() +
                        "</body></html>");
                return;
              }
              const QUrlQuery query(target);
              const auto error = query.queryItemValue(QStringLiteral("error"));
              const auto state = query.queryItemValue(QStringLiteral("state"));
              const auto code = query.queryItemValue(QStringLiteral("code"));
              const auto page = [](const QString &title, const QString &text) {
                return QStringLiteral("<!doctype html><html><body><h2>%1</h2>"
                                      "<p>%2</p></body></html>")
                    .arg(title.toHtmlEscaped(), text.toHtmlEscaped())
                    .toUtf8();
              };
              if (!error.isEmpty()) {
                writeHttpResponse(socket, "200 OK",
                                  page(tr("登录已取消"),
                                       tr("可以关闭此标签页，返回 ZML 启动器。")));
                fail(error == QStringLiteral("access_denied")
                         ? tr("ChatGPT 登录已取消或未获授权。")
                         : tr("ChatGPT 授权被拒绝。"));
                return;
              }
              if (state != expectedState || code.isEmpty()) {
                writeHttpResponse(socket, "400 Bad Request",
                                  page(tr("登录回调无效"),
                                       tr("状态不匹配或缺少授权码。")));
                fail(tr("ChatGPT 登录回调校验失败，请重试。"));
                return;
              }
              writeHttpResponse(socket, "200 OK",
                                page(tr("已收到授权码"),
                                     tr("请返回 ZML 查看登录结果。登录成功后会自动保存凭据。")));
              if (server) {
                server->close();
                server->deleteLater();
                server = nullptr;
              }
              timeout.stop();
              exchangeCode(code, activeRedirectUri);
            });
  }
}

void ChatGptAuth::exchangeCode(const QString &code,
                               const QString &redirectUri) {
  QUrlQuery form;
  form.addQueryItem(QStringLiteral("grant_type"),
                    QStringLiteral("authorization_code"));
  form.addQueryItem(QStringLiteral("client_id"), endpoints.clientId);
  form.addQueryItem(QStringLiteral("code"), code);
  form.addQueryItem(QStringLiteral("code_verifier"),
                    QString::fromLatin1(codeVerifier));
  form.addQueryItem(QStringLiteral("redirect_uri"), redirectUri);

  reply = network.post(
      makeTokenRequest(endpoints.tokenUrl),
      form.toString(QUrl::FullyEncoded).toUtf8().replace("+", "%2B"));
  connect(reply, &QNetworkReply::finished, this, [this, r = reply.data()] {
    handleTokenReply(r, {});
  });
}

QString ChatGptRefreshPool::rejection(const QByteArray &refreshToken) const {
  if (refreshToken.isEmpty())
    return {};
  return rejected.value(QCryptographicHash::hash(refreshToken, QCryptographicHash::Sha256));
}

void ChatGptRefreshPool::subscribe(ChatGptAuth *client,
                                   const QByteArray &refreshToken) {
  auto &waiting = pending[refreshToken];
  waiting.append(client);
  if (waiting.size() > 1)
    return;

  // 只记住服务端明确判定失效的令牌指纹，不缓存通用 401 或网络错误。
  if (const auto error = rejection(refreshToken); !error.isEmpty()) {
    QTimer::singleShot(0, this, [this, refreshToken, error] {
      finish(refreshToken, {}, error);
    });
    return;
  }

  // 即使全部订阅者取消，服务器也可能已使旧令牌失效，仍须完成保存。
  auto *job = new ChatGptAuth(this);
  job->setEndpoints(endpoints);
  connect(job, &ChatGptAuth::failed, this,
          [this, job, refreshToken](const QString &err) {
            job->deleteLater();
            if (job->terminalRejection) {
              rejected.insert(QCryptographicHash::hash(refreshToken, QCryptographicHash::Sha256), err);
              emit signInRequired();
            }
            finish(refreshToken, {}, err);
          });
  connect(job, &ChatGptAuth::authenticated, this,
          [this, job, refreshToken](const ChatGptTokens &tokens) {
            job->deleteLater();
            persist(refreshToken, tokens, [this, refreshToken, tokens](QString err) {
              finish(refreshToken, tokens, err);
            });
          });
  job->refresh(refreshToken);
}

void ChatGptRefreshPool::finish(const QByteArray &previous,
                                const ChatGptTokens &tokens,
                                const QString &error) {
  const auto subscribers = pending.take(previous);
  if (!tokens.accessToken.isEmpty())
    emit rotated(previous, tokens);
  for (const auto &client : subscribers) {
    if (!client || client->subscription != this || client->pendingToken != previous)
      continue;
    if (!error.isEmpty()) {
      client->fail(error);
    } else {
      client->stopInternal();
      emit client->authenticated(tokens);
    }
  }
}

void ChatGptAuth::refresh(const QByteArray &refreshToken,
                          ChatGptRefreshPool *pool) {
  if (active)
    return;
  if (refreshToken.isEmpty()) {
    emit failed(tr("缺少 ChatGPT 刷新令牌，请重新登录。"));
    return;
  }
  active = true;
  if (pool) {
    subscription = pool;
    pendingToken = refreshToken;
    pool->subscribe(this, refreshToken);
    return;
  }
  QUrlQuery form;
  form.addQueryItem(QStringLiteral("grant_type"),
                    QStringLiteral("refresh_token"));
  form.addQueryItem(QStringLiteral("client_id"), endpoints.clientId);
  form.addQueryItem(QStringLiteral("refresh_token"),
                    QString::fromUtf8(refreshToken));

  reply = network.post(
      makeTokenRequest(endpoints.tokenUrl),
      form.toString(QUrl::FullyEncoded).toUtf8().replace("+", "%2B"));
  connect(reply, &QNetworkReply::finished, this,
          [this, r = reply.data(), refreshToken] {
            handleTokenReply(r, refreshToken);
          });
}

void ChatGptAuth::handleTokenReply(QNetworkReply *tokenReply,
                                   const QByteArray &fallbackRefresh) {
  if (!active || reply != tokenReply)
    return;
  reply = nullptr;
  tokenReply->deleteLater();
  const int status =
      tokenReply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
  const auto body = tokenReply->readAll();
  const auto doc = QJsonDocument::fromJson(body);
  if (tokenReply->error() != QNetworkReply::NoError || status < 200 ||
      status >= 300 || !doc.isObject()) {
    // 只映射已知错误，避免服务端回显凭据或其他敏感信息。
    const auto error = doc.object().value("error");
    const auto err = error.isObject() ? error.toObject().value("code").toString()
                                      : error.toString(doc.object().value("code").toString());
    terminalRejection = !fallbackRefresh.isEmpty() &&
                        (status == 400 || status == 401) &&
                        (err == "refresh_token_reused" || err == "refresh_token_expired" ||
                         err == "refresh_token_revoked" || err == "invalid_grant");
    if (err == "refresh_token_reused")
      fail(tr("ChatGPT 刷新令牌已被使用，请重新登录。"));
    else if (err == "refresh_token_expired")
      fail(tr("ChatGPT 刷新令牌已过期，请重新登录。"));
    else if (err == "refresh_token_revoked")
      fail(tr("ChatGPT 登录已被撤销，请重新登录。"));
    else if (err == "invalid_grant")
      fail(tr("ChatGPT 登录已过期或被撤销，请重新登录。"));
    else if (status == 401 && !fallbackRefresh.isEmpty())
      fail(tr("ChatGPT 令牌刷新被拒绝 (HTTP 401)，请重新登录。"));
    else if (status > 0)
      fail(tr("获取 ChatGPT 令牌失败 (HTTP %1)。").arg(status));
    else
      fail(tr("无法连接 ChatGPT 登录服务，请检查网络。"));
    return;
  }

  const auto obj = doc.object();
  ChatGptTokens tokens;
  tokens.accessToken =
      obj[QStringLiteral("access_token")].toString().toUtf8();
  tokens.refreshToken =
      obj[QStringLiteral("refresh_token")].toString().toUtf8();
  if (tokens.refreshToken.isEmpty())
    tokens.refreshToken = fallbackRefresh;
  const auto idToken = obj[QStringLiteral("id_token")].toString().toUtf8();
  const auto expiresIn = obj[QStringLiteral("expires_in")].toInteger(0);

  if (!idToken.isEmpty()) {
    qint64 idExpiry = 0;
    extractJwtMetadata(idToken, tokens.accountId, tokens.email, idExpiry);
  }
  if (!tokens.accessToken.isEmpty())
    extractJwtMetadata(tokens.accessToken, tokens.accountId, tokens.email,
                       tokens.expiresAt);
  if (tokens.expiresAt <= 0 && expiresIn > 0)
    tokens.expiresAt = QDateTime::currentSecsSinceEpoch() + expiresIn;

  if (tokens.accessToken.isEmpty()) {
    fail(tr("ChatGPT 登录响应缺少访问令牌。"));
    return;
  }
  stopInternal();
  emit authenticated(tokens);
}

void ChatGptAuth::cancel() {
  if (!active)
    return;
  stopInternal();
  emit canceled();
}

void ChatGptAuth::stopInternal() {
  active = false;
  subscription = nullptr;
  pendingToken.clear();
  timeout.stop();
  codeVerifier.clear();
  expectedState.clear();
  activeRedirectUri.clear();
  if (server) {
    server->close();
    server->deleteLater();
    server = nullptr;
  }
  if (reply) {
    reply->disconnect(this);
    reply->abort();
    reply->deleteLater();
    reply = nullptr;
  }
}

void ChatGptAuth::fail(const QString &reason) {
  if (!active)
    return;
  stopInternal();
  emit failed(reason);
}

} // namespace zml::agent
