#pragma once

#include <QJsonObject>
#include <QUuid>
#include <functional>
#include <optional>

namespace zml::agent {
// 仅在 GUI 线程从 RunSession 取得。前三项只用于本机匹配，不写入工具结果。
struct DiagnosticRun {
  QUuid id;
  qint64 processId = 0;
  qint64 startedMs = 0;
  QJsonObject status;
  // 由启动器确认实际执行的镜像。GraalVM 开关或采集模式不足以证明这一点。
  std::optional<bool> nativeImageExecuted;
};
using DiagnosticRunSource = std::function<DiagnosticRun()>;
} // namespace zml::agent
