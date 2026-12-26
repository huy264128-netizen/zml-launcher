#include "VersionAssistant_p.hpp"

// assistant_mod_support 不链接 Java 安装、启动控制器和实例存储。其调用方
// 没有这些服务，不应暴露版本工具。正式入口和 offline_test 均不使用此替身。
namespace zml::agent::detail {
QList<ToolSpec> versionTools(const InstanceTarget &, const DotMinecraft &,
                             const Instance &, const ModServices &,
                             const InstanceServices &, BindInstallChecks,
                             BindJavaCheck) {
  return {};
}
} // namespace zml::agent::detail
