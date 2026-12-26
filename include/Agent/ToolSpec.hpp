#pragma once

#include "Agent/Agent.hpp"
#include <variant>

namespace zml::agent {
// 模型看到的 Schema 与执行前的校验共用同一份字段定义。
struct TextField {
  int maxLength;
};
struct IntegerField {
  int minimum, maximum;
};
struct ChoiceField {
  QStringList values;
};
struct StringListField {
  int minimum, maximum, maxLength;
};
struct ToolField {
  QString name, description;
  std::variant<TextField, IntegerField, ChoiceField, StringListField> type;
  bool required = false;
};

using QueryTool =
    std::function<QJsonObject(const QJsonObject &, std::stop_token)>;
struct ToolSpec {
  // title 和 example 用于界面。description 和字段说明只发给模型。
  QString name, title, description, example;
  QList<ToolField> fields;
  QueryTool run;
  ReviewTool prepare;
  AsyncTool query;
  bool asksUser = false;
  ToolGate gate;

  [[nodiscard]] QJsonObject schema() const;
  [[nodiscard]] bool install(Agent &agent) const;
  [[nodiscard]] QJsonObject invoke(const QJsonObject &args,
                                   std::stop_token token = {}) const;
  void invokeAsync(QObject *owner, const QJsonObject &args,
                   std::stop_token token, ToolCompletion done) const;
  [[nodiscard]] std::expected<ToolReview, QJsonObject>
  preview(const QJsonObject &args, std::stop_token token = {}) const;

private:
  [[nodiscard]] QJsonObject validate(const QJsonObject &args) const;
};
} // namespace zml::agent
