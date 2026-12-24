#include "Agent/ToolSpec.hpp"
#include <QJsonDocument>
#include <algorithm>
#include <cmath>

namespace zml::agent {
bool ToolSpec::install(Agent &agent) const {
  if (!run)
    return false;
  QJsonObject properties;
  for (const auto &field : fields) {
    if (field.name.isEmpty() || properties.contains(field.name))
      return false;
    QJsonObject schema{{"description", field.description}};
    if (const auto *text = std::get_if<TextField>(&field.type)) {
      schema["type"] = "string";
      schema["maxLength"] = text->maxLength;
    } else {
      auto range = std::get<IntegerField>(field.type);
      schema["type"] = "integer";
      schema["minimum"] = range.minimum;
      schema["maximum"] = range.maximum;
    }
    properties[field.name] = schema;
  }
  QJsonObject schema{{"type", "object"},
                     {"properties", properties},
                     {"additionalProperties", false}};
  return agent.addTool(
      {name, description,
       QString::fromUtf8(QJsonDocument(schema).toJson(QJsonDocument::Compact))},
      [spec = *this](const QJsonObject &args, std::stop_token token) {
        return QString::fromUtf8(QJsonDocument(spec.invoke(args, token))
                                     .toJson(QJsonDocument::Compact));
      });
}

QJsonObject ToolSpec::invoke(const QJsonObject &args,
                             std::stop_token token) const {
  for (auto it = args.begin(); it != args.end(); ++it) {
    auto field = std::ranges::find(fields, it.key(), &ToolField::name);
    if (field == fields.end())
      return {{"error", "不支持该参数"}};
    const auto value = it.value();
    if (const auto *text = std::get_if<TextField>(&field->type)) {
      if (!value.isString() ||
          value.toString().toUcs4().size() > text->maxLength)
        return {{"error", "字符串格式或长度不正确"}, {"field", field->name}};
    } else {
      auto range = std::get<IntegerField>(field->type);
      const auto n = value.toDouble();
      if (!value.isDouble() || std::trunc(n) != n || n < range.minimum ||
          n > range.maximum)
        return {{"error", "整数参数超出范围"}, {"field", field->name}};
    }
  }
  if (token.stop_requested() || !run)
    return {{"error", "工具不可用"}};
  return run(args, token);
}
} // namespace zml::agent
