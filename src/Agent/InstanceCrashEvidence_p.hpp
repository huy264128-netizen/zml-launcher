#pragma once

#include "Agent/DiagnosticRun.hpp"
#include "InstanceLogs_p.hpp"
#include <QSet>

namespace zml::agent::detail {
// 证据只含预定义标签与数值。日志提到的 ID 必须在当前索引中核对后才可展示。
struct CrashEvidence {
  QJsonObject sources, observed, findings, sequence;
  QSet<QString> mentionedMods;

  void note(const QString &code, const QString &source, const QString &advice,
            qsizetype line = 0, bool causedBy = false);
};

void collectCrashEvidence(CrashEvidence &out, const Folder &folder,
                          const DiagnosticRun &run, std::stop_token token);
} // namespace zml::agent::detail
