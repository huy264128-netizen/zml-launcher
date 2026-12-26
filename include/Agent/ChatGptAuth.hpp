#pragma once

#include <QByteArray>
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

struct ChatGptTokens {
  QByteArray accessToken;
  QByteArray refreshToken;
  QString accountId;
  qint64 expiresAt = 0; // UTC epoch seconds
  QString email;
};

struct ChatGptAuthEndpoints {
  QUrl authorizeUrl{QStringLiteral("https://auth.openai.com/oauth/authorize")};
  QUrl tokenUrl{QStringLiteral("https://auth.openai.com/oauth/token")};
  QString clientId{QStringLiteral("app_EMoamEEZ73f0CkXaXp7hrann")};
  quint16 callbackPort = 1455;
  // 为空时调用 QDesktopServices::openUrl。
  std::function<bool(const QUrl &)> openBrowser;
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
  void refresh(const QByteArray &refreshToken);
  void cancel();

  static void extractJwtMetadata(const QByteArray &jwt, QString &accountId,
                                 QString &email, qint64 &expiresAt);

signals:
  void authenticated(const zml::agent::ChatGptTokens &tokens);
  void failed(const QString &reason);
  void canceled();

private:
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
  bool active = false;
};

} // namespace zml::agent
