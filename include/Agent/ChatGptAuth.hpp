#pragma once

#include "Agent/Model.hpp"
#include <QByteArray>
#include <QHash>
#include <QNetworkAccessManager>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QTimer>
#include <QUrl>
#include <functional>

class QNetworkReply;
class QTcpServer;

namespace zml::agent {

class ChatGptAuth;

struct ChatGptTokens {
  QByteArray accessToken;
  QByteArray refreshToken;
  QString accountId;
  qint64 expiresAt = 0; // UTC epoch seconds
  QString email;
  void applyTo(Model &model) const {
    model.apiKey = accessToken;
    model.refreshToken = refreshToken;
    model.tokenExpiresAt = expiresAt;
    if (!accountId.isEmpty())
      model.accountId = accountId;
    if (!email.isEmpty())
      model.accountLabel = email;
  }
};

struct ChatGptAuthEndpoints {
  QUrl authorizeUrl{QStringLiteral("https://auth.openai.com/oauth/authorize")};
  QUrl tokenUrl{QStringLiteral("https://auth.openai.com/oauth/token")};
  QString clientId{QStringLiteral("app_EMoamEEZ73f0CkXaXp7hrann")};
  quint16 callbackPort = 1455;
  // 为空时调用 QDesktopServices::openUrl。
  std::function<bool(const QUrl &)> openBrowser;
};

// 每个设置服务拥有一个续期队列。取消某个请求只移除订阅，不中止已提交的轮换。
class ChatGptRefreshPool final : public QObject {
  Q_OBJECT
public:
  using Completion = std::function<void(QString)>;
  using Persist = std::function<void(const QByteArray &, const ChatGptTokens &,
                                     Completion)>;
  ChatGptRefreshPool(Persist persist, QObject *parent)
      : QObject(parent), persist(std::move(persist)) {}
  void setEndpoints(ChatGptAuthEndpoints value) { endpoints = std::move(value); }

  [[nodiscard]] QString rejection(const QByteArray &refreshToken) const;

signals:
  void signInRequired();
  void rotated(const QByteArray &previous, const zml::agent::ChatGptTokens &tokens);

private:
  friend class ChatGptAuth;
  void subscribe(ChatGptAuth *client, const QByteArray &refreshToken);
  void finish(const QByteArray &previous, const ChatGptTokens &tokens,
              const QString &error);
  ChatGptAuthEndpoints endpoints;
  Persist persist;
  QHash<QByteArray, QString> rejected;
  QHash<QByteArray, QList<QPointer<ChatGptAuth>>> pending;
};

class ChatGptAuth final : public QObject {
  Q_OBJECT
public:
  explicit ChatGptAuth(QObject *parent = nullptr);
  ~ChatGptAuth() override;

  void setEndpoints(ChatGptAuthEndpoints endpoints);
  [[nodiscard]] bool busy() const { return active; }
  [[nodiscard]] quint16 listeningPort() const;

  void signIn();
  void refresh(const QByteArray &refreshToken, ChatGptRefreshPool *pool = nullptr);
  void cancel();

  static void extractJwtMetadata(const QByteArray &jwt, QString &accountId,
                                 QString &email, qint64 &expiresAt);

signals:
  void authenticated(const zml::agent::ChatGptTokens &tokens);
  void failed(const QString &reason);
  void canceled();

private:
  friend class ChatGptRefreshPool;
  void handleConnection();
  void exchangeCode(const QString &code, const QString &redirectUri);
  void handleTokenReply(QNetworkReply *tokenReply,
                        const QByteArray &fallbackRefresh);
  void stopInternal();
  void fail(const QString &reason);

  ChatGptAuthEndpoints endpoints;
  QNetworkAccessManager network;
  QTcpServer *server = nullptr;
  QPointer<QNetworkReply> reply;
  QTimer timeout;
  QByteArray codeVerifier;
  QString expectedState;
  QString activeRedirectUri;
  QPointer<ChatGptRefreshPool> subscription;
  QByteArray pendingToken;
  bool terminalRejection = false;
  bool active = false;
};

} // namespace zml::agent
