#include "Agent/ToolSpec.hpp"
#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>
#include <algorithm>
#include <cmath>

namespace zml::agent {
QJsonObject ToolSpec::schema() const {
  QJsonObject properties;
  QJsonArray required;
  for (const auto &field : fields) {
    if (field.name.isEmpty() || properties.contains(field.name))
      return {};
    QJsonObject rule{{"description", field.description}};
    if (const auto *text = std::get_if<TextField>(&field.type)) {
      if (text->maxLength <= 0)
        return {};
      rule["type"] = "string";
      rule["maxLength"] = text->maxLength;
    } else if (const auto *choice = std::get_if<ChoiceField>(&field.type)) {
      if (choice->values.isEmpty() || choice->values.contains(QString{}) ||
          QSet<QString>(choice->values.cbegin(), choice->values.cend())
                  .size() != choice->values.size())
        return {};
      rule["type"] = "string";
      rule["enum"] = QJsonArray::fromStringList(choice->values);
    } else if (const auto *list = std::get_if<StringListField>(&field.type)) {
      if (list->minimum < 0 || list->minimum > list->maximum ||
          list->maxLength <= 0)
        return {};
      rule["type"] = "array";
      rule["minItems"] = list->minimum;
      rule["maxItems"] = list->maximum;
      rule["uniqueItems"] = true;
      rule["items"] =
          QJsonObject{{"type", "string"}, {"maxLength", list->maxLength}};
    } else {
      auto range = std::get<IntegerField>(field.type);
      if (range.minimum > range.maximum)
        return {};
      rule["type"] = "integer";
      rule["minimum"] = range.minimum;
      rule["maximum"] = range.maximum;
    }
    properties[field.name] = rule;
    if (field.required)
      required.append(field.name);
  }
  QJsonObject result{{"type", "object"},
                     {"properties", properties},
                     {"additionalProperties", false}};
  if (!required.isEmpty())
    result["required"] = required;
  return result;
}

bool ToolSpec::install(Agent &agent) const {
  const auto parameters = schema();
  if (parameters.isEmpty() || bool(run) + bool(prepare) + bool(query) != 1 ||
      (asksUser && !query))
    return false;
  ToolDefinition def{
      name, description,
      QString::fromUtf8(
          QJsonDocument(parameters).toJson(QJsonDocument::Compact))};
  ToolGate check;
  if (gate)
    check = [spec = *this](const QJsonObject &args) {
      // 无效参数仍由 invoke / preview 返回字段错误，无需询问用户。
      return spec.validate(args).isEmpty() && spec.gate(args);
    };
  if (prepare)
    return agent.addReviewedTool(
        std::move(def),
        [spec = *this](const QJsonObject &args, std::stop_token token) {
          return spec.preview(args, token);
        },
        std::move(check));
  if (query)
    return agent.addAsyncTool(
        std::move(def),
        [spec = *this](QObject *owner, const QJsonObject &args,
                       std::stop_token token, ToolCompletion done) {
          spec.invokeAsync(owner, args, token, std::move(done));
        },
        asksUser, std::move(check));
  return agent.addTool(
      std::move(def),
      [spec = *this](const QJsonObject &args, std::stop_token token) {
        auto json = QJsonDocument(spec.invoke(args, token))
                        .toJson(QJsonDocument::Compact);
        if (json.size() > 24 * 1024)
          return QString::fromUtf8(QJsonDocument(QJsonObject{
              {"error", QCoreApplication::translate("Agent", "结果过大，请缩小查询范围。")}})
              .toJson(QJsonDocument::Compact));
        return QString::fromUtf8(json);
      },
      std::move(check));
}

QJsonObject ToolSpec::validate(const QJsonObject &args) const {
  for (const auto &field : fields)
    if (field.required && !args.contains(field.name))
      return {{"error", QCoreApplication::translate("Agent", "缺少必填参数")}, {"field", field.name}};
  for (auto it = args.begin(); it != args.end(); ++it) {
    auto field = std::ranges::find(fields, it.key(), &ToolField::name);
    if (field == fields.end())
      return {{"error", QCoreApplication::translate("Agent", "不支持该参数")}};
    const auto value = it.value();
    if (const auto *text = std::get_if<TextField>(&field->type)) {
      if (!value.isString() || !value.toString().isValidUtf16() ||
          value.toString().contains(QChar::Null) ||
          value.toString().toUcs4().size() > text->maxLength)
        return {{"error", QCoreApplication::translate("Agent", "字符串格式或长度不正确")}, {"field", field->name}};
    } else if (const auto *choice = std::get_if<ChoiceField>(&field->type)) {
      if (!value.isString() || !choice->values.contains(value.toString()))
        return {{"error", QCoreApplication::translate("Agent", "不支持该选项")}, {"field", field->name}};
    } else if (const auto *list = std::get_if<StringListField>(&field->type)) {
      const auto entries = value.toArray();
      if (!value.isArray() || entries.size() < list->minimum ||
          entries.size() > list->maximum)
        return {{"error", QCoreApplication::translate("Agent", "选项数量超出范围")}, {"field", field->name}};
      QSet<QString> seen;
      for (const auto &entry : entries) {
        const auto text = entry.toString();
        if (text.trimmed().isEmpty() || !text.isValidUtf16() ||
            text.contains(QChar::Null) ||
            text.toUcs4().size() > list->maxLength ||
            seen.contains(text.trimmed()))
          return {{"error", QCoreApplication::translate("Agent", "选项为空、过长或重复")}, {"field", field->name}};
        seen.insert(text.trimmed());
      }
    } else {
      auto range = std::get<IntegerField>(field->type);
      const auto n = value.toDouble();
      if (!value.isDouble() || !std::isfinite(n) || std::trunc(n) != n ||
          n < range.minimum || n > range.maximum)
        return {{"error", QCoreApplication::translate("Agent", "整数参数超出范围")}, {"field", field->name}};
    }
  }
  return {};
}

QJsonObject ToolSpec::invoke(const QJsonObject &args,
                             std::stop_token token) const {
  if (auto error = validate(args); !error.isEmpty())
    return error;
  if (token.stop_requested() || !run || prepare || query)
    return {{"error", QCoreApplication::translate("Agent", "工具不可用或需要用户确认")}};
  return run(args, token);
}

void ToolSpec::invokeAsync(QObject *owner, const QJsonObject &args,
                           std::stop_token token, ToolCompletion done) const {
  if (auto error = validate(args); !error.isEmpty())
    return done(error);
  if (!owner || token.stop_requested() || !query || run || prepare)
    return done({{"error", QCoreApplication::translate("Agent", "当前查询不可用")}});
  query(owner, args, token, std::move(done));
}

std::expected<ToolReview, QJsonObject>
ToolSpec::preview(const QJsonObject &args, std::stop_token token) const {
  if (auto error = validate(args); !error.isEmpty())
    return std::unexpected(error);
  if (token.stop_requested() || !prepare || run || query)
    return std::unexpected(QJsonObject{{"error", QCoreApplication::translate("Agent", "当前操作不可用")}});
  return prepare(args, token);
}
} // namespace zml::agent
