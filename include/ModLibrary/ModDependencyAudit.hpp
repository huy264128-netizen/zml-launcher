#pragma once

#include "ModLibrary/ModDependencyEvidence.hpp"
#include <QCoreApplication>
#include <algorithm>

namespace ModDependencyAudit {
using Action = InstanceModManager::Action;

enum class Issue {
  Missing,
  Disabled,
  VersionMismatch,
  Conflict,
  Indirect,
  Unknown
};

struct Finding {
  Kind kind;
  Issue issue;
  QString fileName;
  QString target;
  QString constraint;
  QStringList chain; // 依赖方 → 前置；多条直接关系分别列出。
  QStringList alternatives;
};

struct Report {
  QList<InstalledModInfo> before;
  QList<Finding> changes;
  QList<Finding> existing;
  QList<Finding> resolved;
  qsizetype verifiedReleases = 0;

  // 由调用方在持有修改锁且已刷新索引时复核。列表的排序由实例索引固定。
  [[nodiscard]] bool stillCurrent(const QList<InstalledModInfo> &now) const {
    return std::ranges::equal(before, now, [](const auto &a, const auto &b) {
      return a.record == b.record && a.storage == b.storage &&
             a.absolutePath == b.absolutePath;
    });
  }
};

namespace detail {
using Key = QPair<QString, QString>;
inline Key key(const ModRef &ref) {
  if (!ref.projectId.isEmpty())
    return {ref.sourceId, ref.projectId};
  return {ref.sourceId + "@release", ref.releaseId};
}

enum class Presence { Absent, Mismatch, Unknown, Present };
struct Candidates {
  Presence before = Presence::Absent;
  Presence after = Presence::Absent;
  QList<qsizetype> remaining;
  QList<qsizetype> uncertain;
  QStringList removed;
  QStringList alternatives;
  bool disabled = false;
  bool added = false;
};

inline QString label(const ModRef &ref) {
  if (ref.sourceId.isEmpty())
    return ref.projectId;
  return ref.sourceId + " / " + ref.projectId +
         (ref.releaseId.isEmpty() ? QString{} : " @ " + ref.releaseId);
}

class Graph {
public:
  explicit Graph(const QList<File> &files)
      : files(files), reverse(files.size()) {
    for (qsizetype i = 0; i < files.size(); ++i) {
      const auto &file = files[i];
      for (const auto &id : file.provides)
        providers[{{}, id}].append(i);
      const auto &rec = file.record;
      if (rec.sourceId != "modrinth" && rec.sourceId != "curseforge")
        continue;
      if (!rec.projectId.isEmpty())
        providers[{rec.sourceId, rec.projectId}].append(i);
      if (!rec.releaseId.isEmpty())
        providers[{rec.sourceId + "@release", rec.releaseId}].append(i);
    }
  }

  void assess(Report &report, std::stop_token stop) {
    for (qsizetype i = 0; i < files.size(); ++i) {
      if (stop.stop_requested())
        return;
      const auto &file = files[i];
      for (const auto &note : file.unknown)
        report.changes.append({Kind::Unknown,
                               Issue::Unknown,
                               file.record.fileName,
                               note,
                               {},
                               {},
                               {}});
      if (!file.after)
        continue;
      for (const auto &relation : file.relations)
        inspectRelation(report, i, relation);
    }

    // 先传递明确的硬依赖影响，避免同一文件的未知条件掩盖已知缺失。
    propagate(report, definite, false, stop);
    propagate(report, tentative, true, stop);
  }

private:
  void propagate(Report &report, const QList<qsizetype> &queue, bool uncertain,
                 std::stop_token stop) {
    // 仍有可用提供者时不向外传播。每条边只消费一次。
    for (qsizetype cursor = 0; cursor < queue.size(); ++cursor) {
      if (stop.stop_requested())
        return;
      const auto provider = queue.at(cursor);
      const auto path = affected.value(provider);
      if (path.uncertain != uncertain)
        continue;
      for (const auto edgeIndex : std::as_const(reverse[provider])) {
        auto &edge = edges[edgeIndex];
        edge.uncertain |= path.uncertain;
        if (--edge.pending)
          continue;
        const auto &rel = *edge.relation;
        const auto name = files[edge.consumer].record.fileName;
        const auto issue = edge.uncertain ? Issue::Unknown : Issue::Indirect;
        for (const auto via : std::as_const(edge.providers)) {
          const auto previous = affected.value(via).chain;
          if (previous.contains(name))
            continue;
          QStringList chain{name};
          chain.append(previous);
          // 每一跳都有独立条目，限制极长链的重复文本。
          if (chain.size() > 12)
            chain = chain.mid(0, 11) + QStringList{QStringLiteral("…")};
          report.changes.append(
              {rel.kind, issue, name, label(rel.target), rel.range, chain, {}});
          if (rel.kind == Kind::Required)
            enqueue(edge.consumer, chain, edge.uncertain);
        }
      }
    }
  }

  struct Edge {
    qsizetype consumer;
    const Relation *relation;
    QList<qsizetype> providers;
    qsizetype pending;
    bool uncertain;
  };
  struct Path {
    QStringList chain;
    bool uncertain;
  };

  Candidates find(const Relation &rel) const {
    Candidates out;
    for (const auto i : providers.value(key(rel.target))) {
      const auto &file = files[i];
      const auto &rec = file.record;
      if (!rec.enabled && !file.after) {
        out.disabled = true;
        continue;
      }
      const auto match = matches(file, rel);
      const auto state = match == Match::Yes  ? Presence::Present
                         : match == Match::No ? Presence::Mismatch
                                              : Presence::Unknown;
      if (rec.enabled)
        out.before = std::max(out.before, state);
      if (!file.after) {
        if (match != Match::No)
          out.removed.append(rec.fileName);
        continue;
      }
      out.added |= !rec.enabled;
      out.after = std::max(out.after, state);
      if (match == Match::Yes)
        out.remaining.append(i);
      else if (match == Match::Unknown)
        out.uncertain.append(i);
      const auto version =
          rel.target.sourceId.isEmpty() ? file.version : rec.releaseId;
      out.alternatives.append(
          rec.fileName + (version.isEmpty() ? QString{} : " @ " + version));
    }
    return out;
  }

  void enqueue(qsizetype i, const QStringList &chain, bool uncertain) {
    auto previous = affected.constFind(i);
    if (previous != affected.cend() && (uncertain || !previous->uncertain))
      return;
    affected.insert(i, {chain, uncertain});
    (uncertain ? tentative : definite).append(i);
  }

  void inspectRelation(Report &report, qsizetype i, const Relation &rel) {
    const auto &rec = files[i].record;
    const auto candidates = find(rel);
    const auto before = candidates.before;
    const auto after = candidates.after;
    const bool dependency =
        rel.kind == Kind::Required || rel.kind == Kind::Optional;
    // 不能把版本未知的替代项当作肯定可用的提供者。
    const auto &providersAfter = candidates.remaining.isEmpty()
                                     ? candidates.uncertain
                                     : candidates.remaining;
    if (dependency && !providersAfter.isEmpty()) {
      const auto edge = edges.size();
      edges.append({i, &rel, providersAfter, providersAfter.size(),
                    !candidates.uncertain.isEmpty()});
      for (const auto provider : providersAfter)
        reverse[provider].append(edge);
    }

    Issue issue = Issue::Unknown;
    bool changed = !rec.enabled;
    if (dependency) {
      if (after == Presence::Present)
        return;
      if (rel.kind == Kind::Optional && after == Presence::Absent &&
          candidates.removed.isEmpty())
        return;
      if (after == Presence::Absent)
        issue = candidates.disabled ? Issue::Disabled : Issue::Missing;
      else if (after == Presence::Mismatch)
        issue = Issue::VersionMismatch;
      changed |=
          before == Presence::Present ||
          (before == Presence::Unknown && !candidates.removed.isEmpty()) ||
          (candidates.added && before != after);
    } else if (rel.kind == Kind::Incompatible) {
      if (after == Presence::Absent || after == Presence::Mismatch) {
        if (rec.enabled && before == Presence::Present)
          report.resolved.append(
              {rel.kind,
               Issue::Conflict,
               rec.fileName,
               label(rel.target),
               rel.range,
               {rec.fileName, candidates.removed.join(" / ")},
               {}});
        return;
      }
      if (after == Presence::Present)
        issue = Issue::Conflict;
      changed |= before < after;
    } else {
      changed |= candidates.added || !candidates.removed.isEmpty();
    }

    QStringList chain{rec.fileName};
    if (!candidates.removed.isEmpty())
      chain.append(candidates.removed.join(" / "));
    const auto target = label(rel.target);
    if (chain.size() == 1)
      chain.append(target);
    (changed ? report.changes : report.existing)
        .append({rel.kind, issue, rec.fileName, target, rel.range, chain,
                 candidates.alternatives});
    if (changed && rel.kind == Kind::Required)
      enqueue(i, chain, issue == Issue::Unknown);
  }

  const QList<File> &files;
  QHash<Key, QList<qsizetype>> providers;
  QList<QList<qsizetype>> reverse;
  QList<Edge> edges;
  QList<qsizetype> definite, tentative;
  QHash<qsizetype, Path> affected;
};
} // namespace detail

// 同步只读预览，须在后台调用。只接受 manager.list() 产生的记录。
// 审计不刷新、不保存索引，也不更改传给原操作的选择集合。
[[nodiscard]] inline std::expected<Report, QString>
inspect(InstanceModManager manager, Action action,
        const QList<InstalledModInfo> &selection,
        const QList<ModInfo> &trusted = {}, std::stop_token stop = {},
        InstanceModLock::Ptr reservation = {}) {
  if (selection.isEmpty() || action == Action::Import || action == Action::Scan)
    return std::unexpected(QCoreApplication::translate("ModLibrary", "请选择要检查的模组。"));
  if (auto held = manager.reserve(std::move(reservation)); !held)
    return std::unexpected(held.error());

  Report report;
  report.before = manager.list();
  QHash<QPair<QString, bool>, InstalledModRecord> selected;
  for (const auto &row : selection)
    selected.insert({row.record.fileName, row.record.enabled}, row.record);
  const auto stale = QCoreApplication::translate("ModLibrary", "模组文件或索引已变化，请刷新后重新检查。");
  const auto cancelled = QCoreApplication::translate("ModLibrary", "已取消依赖检查。");
  QList<detail::File> files;
  bool activeChange = false;
  for (const auto &item : std::as_const(report.before)) {
    if (stop.stop_requested())
      return std::unexpected(cancelled);
    const auto &rec = item.record;
    const auto it = selected.constFind({rec.fileName, rec.enabled});
    const bool chosen = it != selected.cend();
    if (chosen) {
      if (rec != it.value() || item.storage == ModStorage::Unknown)
        return std::unexpected(stale);
      selected.erase(it);
    }
    const bool after = chosen ? action == Action::Enable ||
                                    (action == Action::Toggle && !rec.enabled)
                              : rec.enabled;
    activeChange |= after != rec.enabled;
    if (!rec.enabled && chosen && action == Action::Uninstall)
      continue;
    detail::File file;
    file.record = rec;
    file.after = after;
    file.provides = rec.modIds;
    if (rec.enabled || after) {
      if (item.storage == ModStorage::Unknown) {
        file.unknown << QCoreApplication::translate("ModLibrary", "无法确认文件是否已更改");
        file.provides.clear();
        file.record.sourceId.clear();
      } else {
        detail::readManifest(file, item);
        if (after && detail::addPlatform(file, item, trusted, stop))
          ++report.verifiedReleases;
        if (!manager.verify(rec))
          return std::unexpected(stale);
      }
    }
    file.unknown.removeDuplicates();
    files.append(std::move(file));
  }
  if (!selected.isEmpty())
    return std::unexpected(stale);
  if (activeChange)
    detail::Graph(files).assess(report, stop);
  if (stop.stop_requested())
    return std::unexpected(cancelled);
  return report;
}
} // namespace ModDependencyAudit
