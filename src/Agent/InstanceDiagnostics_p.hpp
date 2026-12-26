#pragma once

#include "Agent/DiagnosticRun.hpp"
#include "Agent/InstanceTools.hpp"

namespace zml::agent::detail {
// 在已组装当前实例的 jni_metrics 后、统一安装审批和目录检查前调用。
void addCrashDiagnostics(QList<ToolSpec> &tools, const InstanceTarget &target,
                         DiagnosticRunSource current = {});
} // namespace zml::agent::detail
