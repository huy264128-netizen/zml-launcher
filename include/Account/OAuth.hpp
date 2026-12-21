#pragma once
#include "Account/Profile.hpp"
#include <QNetworkAccessManager>
#include <QOAuth2AuthorizationCodeFlow>
#include <QOAuthHttpServerReplyHandler>
#include <QObject>
#include <QString>
#include <QUrl>
#include <QTimer>

// 仅获取微软 OAuth 令牌；Xbox Live、XSTS 和 Minecraft 令牌由 MinecraftAuthSession 交换。
// 在所属 Qt 线程调用，并保持对象存活到认证完成。
class MicrosoftAuth final : public QObject {
  Q_OBJECT

  QNetworkAccessManager network;
  QOAuth2AuthorizationCodeFlow oauth;
  QOAuthHttpServerReplyHandler handler;
  QTimer browserTimeout;
  bool acquiring = false;

public:
  explicit MicrosoftAuth(QObject *parent = nullptr);
  // 打开系统浏览器；认证期间重复调用会被忽略。
  void aquire();

private:
  void onGranted();
  void fail(const QString &message);

signals:
  // accessToken 是微软访问令牌，refreshToken 应交给 Keychain 保存。
  void aquired(QString refreshToken, QString accessToken);
  void failed(QString message);
};

struct MinecraftAuthEndpoints {
  QUrl msTokenUrl{QStringLiteral(
      "https://login.microsoftonline.com/consumers/oauth2/v2.0/token")};
  QUrl xblUrl{QStringLiteral(
      "https://user.auth.xboxlive.com/user/authenticate")};
  QUrl xstsUrl{QStringLiteral(
      "https://xsts.auth.xboxlive.com/xsts/authorize")};
  QUrl mcLoginUrl{QStringLiteral(
      "https://api.minecraftservices.com/authentication/login_with_xbox")};
  QUrl mcEntitlementsUrl{QStringLiteral(
      "https://api.minecraftservices.com/entitlements/mcstore")};
  QUrl mcProfileUrl{QStringLiteral(
      "https://api.minecraftservices.com/minecraft/profile")};
};

// 完整的微软 -> Xbox Live -> XSTS -> Minecraft 令牌交换、所有权检查与资料获取会话。
// 在所属 Qt 线程调用；令牌明文不会写入日志。
class MinecraftAuthSession final : public QObject {
  Q_OBJECT

  QNetworkAccessManager network;
  MicrosoftAuth browserAuth;
  MinecraftAuthEndpoints endpoints;
  bool busy = false;
  MicrosoftOnlineProfile pending;
  QString xblUserHash;

public:
  explicit MinecraftAuthSession(QObject *parent = nullptr);
#ifdef ZML_AUTH_TESTS
  void setEndpoints(MinecraftAuthEndpoints customEndpoints) { endpoints = std::move(customEndpoints); }
#endif
  [[nodiscard]] bool isBusy() const { return busy; }

  // 启动浏览器交互登录并完成全链路认证。
  void signIn();
  // 使用已保存的 refreshToken 静默刷新并重新校验所有权和资料。
  void refresh(const MicrosoftOnlineProfile &profile);
  // 从已有微软令牌继续执行 XBL -> XSTS -> Minecraft 认证链路。
  void exchangeMicrosoftTokens(const QString &refreshToken,
                               const QString &msAccessToken);

private:
  void requestXboxLive(const QString &msAccessToken);
  void requestXsts(const QString &xblToken);
  void requestMinecraftToken(const QString &xstsToken);
  void checkOwnership();
  void fetchProfile();
  void finishSuccess();
  void fail(const QString &message);
  QNetworkRequest makeRequest(const QUrl &url,
                              const QByteArray &contentType = {},
                              const QString &bearerToken = {}) const;

signals:
  void stageChanged(QString message);
  void authenticated(MicrosoftOnlineProfile profile);
  void failed(QString message);
};
