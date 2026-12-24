#pragma once
#include "Agent/ToolSpec.hpp"
#include "ModLibrary/InstanceMods.hpp"

class AppContext;
namespace zml::agent {
// GUI 线程取得快照。目录只用于本地标识和读取固定文件，不作为模型参数。
struct InstanceTarget {
  QString directory, name, minecraft;
  QJsonObject info;
  std::function<QJsonObject()> java;
  std::function<QList<InstalledModRecord>()> mods;
};
using InstanceSource = std::function<QList<InstanceTarget>()>;
[[nodiscard]] QList<InstanceTarget> instanceTargets(const AppContext &context);
[[nodiscard]] QList<ToolSpec> instanceTools(const InstanceTarget &target);
} // namespace zml::agent
