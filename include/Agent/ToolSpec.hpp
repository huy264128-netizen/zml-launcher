#pragma once

#include "Agent/Agent.hpp"
#include <variant>

namespace zml::agent {
// 字段均可省略。模型看到的 Schema 与执行前的校验共用同一份字段定义。
struct TextField {
  int maxLength;
};
struct IntegerField {
  int minimum, maximum;
};
struct ToolField {
  QString name, description;
  std::variant<TextField, IntegerField> type;
};

struct ToolSpec {
  QString name, title, description, example;
  QList<ToolField> fields;
  std::function<QJsonObject(const QJsonObject &, std::stop_token)> run;

  [[nodiscard]] bool install(Agent &agent) const;
  [[nodiscard]] QJsonObject invoke(const QJsonObject &args,
                                   std::stop_token token = {}) const;
};
} // namespace zml::agent
