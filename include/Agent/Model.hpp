#pragma once

#include "Agent/Context.hpp"
#include <QJsonObject>
#include <QUrl>
#include <optional>

namespace zml::agent {

enum class Protocol { Responses, Gemini, ChatGpt, ChatCompletions };

// 仅声明模型的接口能力，不代表任何本机工具权限。
enum class ToolMode { Named = 1, Automatic = 2, Disabled = 3 };
struct ModelCapabilities {
  bool requiresKey, requiresStream, supportsTools, supportsNamedTool;
};

struct ServicePreset {
  QString title;
  QUrl baseUrl;
  QString suggestedModel;
};

[[nodiscard]] QString protocolId(Protocol protocol);
[[nodiscard]] std::optional<Protocol> parseProtocol(QStringView id);

struct Model {
  static QUrl defaultBaseUrl(Protocol protocol);
  static QList<ServicePreset> chatPresets();
  Protocol protocol = Protocol::Responses;
  QUrl baseUrl = defaultBaseUrl(protocol); // 包含 API 版本
  QString name;
  QByteArray apiKey;       // API 密钥；ChatGpt 为 OAuth access_token
  QByteArray refreshToken; // ChatGpt OAuth refresh_token
  QString accountId;       // ChatGpt ChatGPT-Account-ID
  qint64 tokenExpiresAt = 0;
  QString accountLabel;    // ChatGpt 已登录账号标识（如邮箱）

  ToolMode toolMode = ToolMode::Named;

  bool operator==(const Model &) const = default;
  [[nodiscard]] ModelCapabilities capabilities() const;
  // 可显式请求的档位。空字符串表示沿用服务默认值，不发送强度参数。
  [[nodiscard]] QStringList reasoningEfforts(bool withTools = false) const;
  [[nodiscard]] std::expected<void, QString>
  validateReasoningEffort(const QString &effort) const;
  [[nodiscard]] std::expected<void, QString> validateService() const;
  [[nodiscard]] std::expected<void, QString> validate() const;
  [[nodiscard]] QUrl normalizedBaseUrl() const;
  [[nodiscard]] QUrl endpoint(bool stream = false) const;
  [[nodiscard]] QUrl modelsEndpoint() const;
  [[nodiscard]] std::expected<QJsonObject, QString>
  encode(const Request &request, const QString &reasoningEffort = {}) const;
  [[nodiscard]] std::expected<Message, QString>
  decode(const QJsonObject &response) const;
};

} // namespace zml::agent
