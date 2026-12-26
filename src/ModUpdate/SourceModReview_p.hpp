#pragma once

#include "ModUpdate/CurseForgeUpdates.hpp"
#include "Update_p.hpp"
#include <QRegularExpression>
#include <limits>

namespace ModUpdate {
// 预览只传出已选发布及文件计数。调用方不能把需要分发复核的计划
// 解包传给 apply(Plan)，也不需要解析本地化后的说明或获取下载地址。
struct ModPlanSummary {
  struct Item {
    ModRef ref;
    QString version;
  };
  QList<Item> incoming, outgoing;
  qsizetype added = 0, replaced = 0, removed = 0;
  qint64 downloadBytes = 0;
  bool blocked = true;

  static ModPlanSummary from(const Plan &plan) {
    ModPlanSummary out;
    static const QRegularExpression unsafe(
        QStringLiteral(R"([\p{Cc}\p{Cf}\p{Zl}\p{Zp}])"));
    if (!plan || !plan->errors.isEmpty() ||
        plan->target.instance.dirName().contains(unsafe))
      return out;
    for (const auto &line : plan->notes)
      if (line.contains(unsafe))
        return out;
    out.blocked = false;
    QMap<QString, Item> previous;
    for (const auto &record : plan->records)
      if (record.enabled)
        previous.insert("mods/" + record.fileName,
                        {{record.sourceId, record.projectId, record.releaseId},
                         record.version});
    for (auto it = plan->changes.cbegin(); it != plan->changes.cend(); ++it) {
      if (!modJar(it.key()) || it.key().contains(unsafe))
        return {};
      if (it->before)
        out.outgoing.append(previous.value(it.key()));
      if (it->after) {
        const auto &next = *it->after;
        out.incoming.append({next.ref, next.version});
        if (next.localPath.isEmpty() && next.file.size > 0) {
          if (next.file.size >
              std::numeric_limits<qint64>::max() - out.downloadBytes)
            return {};
          out.downloadBytes += next.file.size;
        }
      }
      if (!it->before)
        ++out.added;
      else if (!it->after)
        ++out.removed;
      else
        ++out.replaced;
    }
    return out;
  }
};

// 与原有三参数更新入口共享解算、固定版本和确认后的分发复核。
// install 是一个尚未安装的精确根项目，不可与更新选择混用。
[[nodiscard]] SourcePlan reviewSourceMods(
    const Catalog &catalog, const QMap<QString, QString> &selection,
    const Source &source, std::optional<ModRef> install,
    ModRelease::Channel dependencyChannel, ModPlanSummary *summary);
} // namespace ModUpdate
