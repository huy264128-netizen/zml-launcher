#pragma once
#include "Agent/Model.hpp"
#include <QJsonArray>

namespace zml::agent {
// 每次模型请求独立解析。字节先按 SSE 事件拼接，避免拆开 UTF-8 字符。
class Stream {
public:
  explicit Stream(Protocol protocol) : protocol(protocol) {}
  [[nodiscard]] std::expected<QString, QString> feed(QByteArray bytes,
                                                     bool eof = false);
  [[nodiscard]] QJsonObject response() const;

private:
  bool dispatch(const QJsonObject &event, QString &delta);
  Protocol protocol;
  QByteArray pending, data;
  QJsonObject completed;
  QJsonArray parts;
  QString reason;
};
} // namespace zml::agent
