#pragma once
#include "ModLibrary/ModVersions.hpp"
#include "ModSource/ModResolver.hpp"
#include <QCoreApplication>
#include <QMap>
#include <QQueue>
#include <map>
#include <set>

namespace ModConstraints {
using Choices = QMap<QString, QString>;
using Metadata = QHash<QString, ModMetadata>;

// 一轮求解内共享本地命中和远程结果。探测失败只在本轮记忆。
class Manifests {
public:
  using Lookup =
      std::function<std::optional<ModMetadata>(const ModFile &, bool)>;
  explicit Manifests(Lookup lookup) : lookup(std::move(lookup)) {}
  QSet<QString> conflicted;

  std::optional<ModMetadata> get(const ModFile &file, bool allowRemote) {
    const auto digest = file.hashes.value(
        "sha512", file.hashes.value("sha256", file.hashes.value("sha1")));
    const auto key = digest + ':' + QString::number(file.size);
    if (auto it = probes.constFind(key); it != probes.cend())
      return *it;
    auto value = lookup(file, allowRemote);
    if (!digest.isEmpty() && (value || allowRemote))
      probes.insert(key, value);
    return value;
  }

private:
  Lookup lookup;
  QHash<QString, std::optional<ModMetadata>> probes;
};

struct Candidate {
  QString release;
  ModFile file;
  std::optional<ModMetadata> meta;
};

// 一个分支只固定发生过冲突的选择。改选会改变依赖图，不能保留上一分支的边。
struct Branch {
  Choices choices;
  bool requireMetadata = false;
  QHash<QString, QStringList> parents;
  QHash<QString, QList<Candidate>> alternatives;
  Choices suggested;
  QHash<QString, QString> pins;
  QStringList conflicts;

  void conflict(const QString &key) {
    if (!key.isEmpty() && !conflicts.contains(key))
      conflicts.append(key);
  }
};

// 当前依赖图上的双向边界传播。候选按复用/发布偏好排列，并不假设
// 发布时间与语义版本单调。只剔除在另一端整个域中找不到支持的端点。
// 一旦选择改变，原边可能消失，收窄结果只作为下一轮优先尝试的分支。
inline void propagate(Branch &branch, const QMap<QString, ModMetadata> &active,
                      const QHash<QString, QStringList> &neighbors,
                      const ModMetadataLookup &lookup,
                      const ModMetadataLookup &known) {
  struct Domain {
    QList<Candidate> values;
    qsizetype lo = 0, hi = 0;
  };
  QMap<QString, Domain> domains;
  for (auto it = active.cbegin(); it != active.cend(); ++it) {
    if (!neighbors.contains(it.key()))
      continue;
    auto &d = domains[it.key()];
    d.values.append(Candidate{{}, {}, it.value()});
    d.values.append(branch.alternatives.value(it.key()));
    d.hi = d.values.size() - 1;
    for (qsizetype i = 1; i <= d.hi; ++i)
      d.values[i].meta = known(d.values[i].file);
  }
  auto accepts = [](const ModMetadata &a, const ModMetadata &b) {
    for (const auto &r : a.relations) {
      if (r.warningOnly || (r.kind != "required" && r.kind != "incompatible") ||
          normalizeModId(r.id) != b.modIds.value(0))
        continue;
      const auto result = ModVersions::versionMatch(b.version, r.versionRange);
      if (result != ModVersions::Match::Unknown &&
          (result == ModVersions::Match::Yes) != (r.kind == "required"))
        return false;
    }
    return true;
  };
  // 单轮仅向前探测有限个新候选，剩余的交给外层分支处理。
  int probesLeft = 8;
  auto queue = branch.conflicts;
  QSet<QString> pending(queue.begin(), queue.end());
  while (!queue.isEmpty()) {
    const auto key = queue.takeFirst();
    pending.remove(key);
    if (!domains.contains(key))
      continue;
    auto &d = domains[key];
    const auto previousLo = d.lo, previousHi = d.hi;
    for (const auto &other : neighbors.value(key)) {
      const auto &peer = domains.constFind(other).value();
      auto supported = [&](const Candidate &candidate) {
        if (!candidate.meta)
          return true;
        for (auto j = peer.lo; j <= peer.hi; ++j) {
          const auto &value = peer.values[j].meta;
          if (!value || (accepts(*candidate.meta, *value) &&
                         accepts(*value, *candidate.meta)))
            return true;
        }
        return false;
      };
      while (d.lo <= d.hi && !supported(d.values[d.lo])) {
        ++d.lo;
        if (d.lo <= d.hi && !d.values[d.lo].meta) {
          if (probesLeft-- <= 0)
            return;
          auto &next = d.values[d.lo];
          next.meta = lookup(next.file);
          // 无法证明下一个候选的范围，不据此继续排除上游。
          if (!next.meta)
            break;
        }
      }
      while (d.lo <= d.hi && !supported(d.values[d.hi]))
        --d.hi;
      if (d.lo > d.hi)
        return;
    }
    if (previousLo == d.lo && previousHi == d.hi)
      continue;
    for (const auto &adj : neighbors.value(key))
      if (!pending.contains(adj)) {
        pending.insert(adj);
        queue.append(adj);
      }
  }
  for (auto it = domains.cbegin(); it != domains.cend(); ++it)
    if (it->lo > 0 && it->values[it->lo].meta)
      branch.suggested.insert(it.key(), it->values[it->lo].release);
}

// 只比较清单中确实存在的运行时 ID。多 ID 的别名不借用首项版本。
// 两侧都有候选时保留两条搜索路径，以免仅降低前置版本漏掉可行上游。
inline void validate(Branch &branch, ModInstallPlan &plan,
                     const Metadata &installed, Manifests &manifests,
                     bool checkRetained = false) {
  const auto lookup = [&](const ModFile &file) {
    return manifests.get(file, true);
  };
  const auto known = [&](const ModFile &file) {
    return manifests.get(file, false);
  };
  using namespace ModVersions;
  QMap<QString, ModMetadata> active;
  QSet<QString> removed;
  for (const auto &removal : plan.removals)
    removed.insert(removal.fileName);
  QHash<QString, QString> reused;
  for (const auto &skipped : plan.skipped)
    reused.insert(skipped.existingFileName, modProjectKey(skipped.ref));
  for (auto it = installed.cbegin(); it != installed.cend(); ++it)
    if (!removed.contains(it.key()))
      active.insert(reused.value(it.key(), "local:" + it.key()), it.value());

  QSet<QString> changed;
  for (auto &file : plan.files) {
    const auto key = modProjectKey(file.ref);
    changed.insert(key);
    file.preview = lookup(file.file);
    if (file.preview)
      active.insert(key, *file.preview);
    else if (branch.choices.contains(key) &&
             (branch.requireMetadata || manifests.conflicted.contains(key))) {
      // 冲突后不能把无法验明的新版本当作已修复。
      branch.conflict(key);
      plan.unresolved << QCoreApplication::translate(
                             "ModSource", "无法复核改选版本 %1 的清单。")
                             .arg(file.title);
    } else
      plan.unverified << QCoreApplication::translate(
                             "ModSource",
                             "无法读取 %1 的清单，仅核对平台依赖。")
                             .arg(file.title);
  }
  QHash<QString, QStringList> providers, neighbors;
  for (auto it = active.cbegin(); it != active.cend(); ++it)
    for (const auto &id : it->modIds)
      providers[id].append(it.key());
  for (auto it = active.cbegin(); it != active.cend(); ++it) {
    for (const auto &rel : it->relations) {
      if (rel.warningOnly ||
          (rel.kind != "required" && rel.kind != "incompatible"))
        continue;
      const auto id = normalizeModId(rel.id);
      if (id.isEmpty())
        continue;
      const auto owners = providers.value(id);
      if (owners.size() != 1) {
        if (changed.contains(it.key()) && rel.kind == "required")
          plan.unverified << QCoreApplication::translate(
                                 "ModSource",
                                 "%1 的前置 %2 未能匹配到唯一的顶层清单。")
                                 .arg(it->modIds.value(0), id);
        continue;
      }
      const auto &other = owners.front();
      if (!checkRetained && !changed.contains(other) &&
          !changed.contains(it.key()))
        continue;
      if (it.key() != other) {
        neighbors[it.key()].append(other);
        neighbors[other].append(it.key());
      }
      const auto &provider = active.constFind(other).value();
      auto version =
          provider.modIds.value(0) == id ? provider.version : QString{};
      const auto match = versionMatch(version, rel.versionRange);
      if (match == Match::Unknown) {
        plan.unverified << QCoreApplication::translate(
                               "ModSource", "无法核对 %1 对 %2 的版本要求 %3。")
                               .arg(it->modIds.value(0), id, rel.versionRange);
        continue;
      }
      if ((match == Match::Yes) == (rel.kind == "required"))
        continue;
      branch.conflict(other);
      branch.conflict(it.key());
      manifests.conflicted.insert(other);
      manifests.conflicted.insert(it.key());
      plan.unresolved
          << QCoreApplication::translate("ModSource",
                                         "%1 %2 %3 %4 %5，当前选择 %6。")
                 .arg(it->modIds.value(0), it->version,
                      rel.kind == "required"
                          ? QCoreApplication::translate("ModSource", "需要")
                          : QCoreApplication::translate("ModSource", "不兼容"),
                      id, rel.versionRange, version);
    }
  }
  plan.unverified.removeDuplicates();
  if (!branch.conflicts.isEmpty())
    propagate(branch, active, neighbors, lookup, known);
}

class Search {
public:
  static constexpr int maxPlans = 256;
  bool push(Choices choices) {
    if (seen.size() >= maxPlans) {
      exhausted = true;
      return false;
    }
    if (!seen.insert(choices.toStdMap()).second)
      return false;
    pending.enqueue(std::move(choices));
    return true;
  }

  void expand(const Branch &branch) {
    // 先收紧前置，再沿反向边寻找可改选的上游。每次只推进一个候选，
    // 尚未读取的 JAR 不作单调性假设，允许约束中有空洞。
    if (!branch.suggested.isEmpty()) {
      auto revised = branch.choices;
      revised.insert(branch.suggested);
      push(revised);
    }
    auto queue = branch.conflicts;
    QSet<QString> visited;
    while (!queue.isEmpty()) {
      const auto key = queue.takeFirst();
      if (visited.contains(key))
        continue;
      visited.insert(key);
      const auto versions = branch.alternatives.value(key);
      auto next = branch.choices;
      if (branch.pins.contains(key)) {
        next[key] = branch.pins.value(key);
        push(next);
      } else if (!versions.isEmpty()) {
        next[key] = versions.first().release;
        push(next);
      }
      queue.append(branch.parents.value(key));
    }
  }
  QQueue<Choices> pending;
  bool exhausted = false;

private:
  std::set<std::map<QString, QString>> seen;
};
} // namespace ModConstraints
