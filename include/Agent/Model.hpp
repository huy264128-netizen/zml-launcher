#pragma once

#include "Agent/Context.hpp"
#include <QJsonObject>
#include <QUrl>

namespace zml::agent {

enum class Protocol { Responses, Gemini, ChatGpt };

struct Model {
  static QUrl defaultBaseUrl(Protocol protocol);
  Protocol protocol = Protocol::Responses;
  QUrl baseUrl = defaultBaseUrl(protocol); // 包含 API 版本
  QString name;
  QByteArray apiKey;       // Responses/Gemini 密钥；ChatGpt 为 OAuth access_token
  QByteArray refreshToken; // ChatGpt OAuth refresh_token
  QString accountId;       // ChatGpt ChatGPT-Account-ID
  qint64 tokenExpiresAt = 0;
  QString accountLabel;    // ChatGpt 已登录账号标识（如邮箱）

  bool operator==(const Model &) const = default;
  [[nodiscard]] std::expected<void, QString> validateService() const;
  [[nodiscard]] std::expected<void, QString> validate() const;
  [[nodiscard]] QUrl normalizedBaseUrl() const;
  [[nodiscard]] QUrl endpoint(bool stream = false) const;
  [[nodiscard]] QUrl modelsEndpoint() const;
  [[nodiscard]] std::expected<QJsonObject, QString>
  encode(const Request &request) const;
  [[nodiscard]] std::expected<Message, QString>
  decode(const QJsonObject &response) const;
};

} // namespace zml::agent
