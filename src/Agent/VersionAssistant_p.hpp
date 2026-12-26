#pragma once

#include "Agent/InstanceTools.hpp"
#include "InstallVersion/GameInstaller.hpp"
#include "JavaRuntime/JavaRuntimeInstaller.hpp"

class DotMinecraft;
class Instance;

namespace zml::agent::detail {
// 生产接线在安装器取得安装锁并重读 JSON 后校验目标，在提交下载前校验来源。
// 缺少接线时只暴露本地维护和清单查询，不允许替代下载。
using BindInstallChecks = void (*)(GameInstaller &,
                                   std::function<bool(const Version &)>,
                                   std::function<bool(const QUrl &)>);
using BindJavaCheck = void (*)(java::JavaRuntimeInstaller &,
                               std::function<bool()>);
[[nodiscard]] QList<ToolSpec>
versionTools(const InstanceTarget &target, const DotMinecraft &root,
             const Instance &instance, const ModServices &downloads,
             const InstanceServices &services, BindInstallChecks bind,
             BindJavaCheck bindJava);
} // namespace zml::agent::detail
