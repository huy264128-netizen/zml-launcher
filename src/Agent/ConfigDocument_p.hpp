#pragma once

#include <QJsonValue>
#include <QMap>
#include <functional>
#include <optional>

namespace zml::agent::detail::config {
struct Scalar {
  qsizetype start;
  QByteArray literal;
  QString type;
  QJsonValue value;
};
using Document = QMap<QString, Scalar>;
using CheckTable = std::function<bool(const QString &)>;

// 仅替换现有标量。偏移量指向原始 UTF-8 字节，未选中的内容不参与序列化。
[[nodiscard]] std::optional<Document> parse(const QByteArray &bytes,
                                            const QString &format,
                                            const CheckTable &checkTable);
[[nodiscard]] QByteArray encode(const Scalar &field, const QJsonValue &after);
} // namespace zml::agent::detail::config
