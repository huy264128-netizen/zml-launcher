#pragma once

#include "Agent/Context.hpp"
#include <QJsonObject>
#include <QUrl>

namespace zml::agent {

enum class Protocol { Responses, Gemini };

struct Model {
  static QUrl defaultBaseUrl(Protocol protocol);
  Protocol protocol = Protocol::Responses;
  QUrl baseUrl = defaultBaseUrl(protocol); // 包含 API 版本
  QString name;
  QByteArray apiKey;

  bool operator==(const Model &) const = default;
  [[nodiscard]] std::expected<void, QString> validate() const;
  [[nodiscard]] QUrl endpoint(bool stream = false) const;
  [[nodiscard]] std::expected<QJsonObject, QString>
  encode(const Request &request) const;
  [[nodiscard]] std::expected<Message, QString>
  decode(const QJsonObject &response) const;
};

} // namespace zml::agent
