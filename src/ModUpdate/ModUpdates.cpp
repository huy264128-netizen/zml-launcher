#include "../ModSource/ModConstraints_p.hpp"
#include "Download/DownloadManager.hpp"
#include "ModLibrary/ModProbe.hpp"
#include "Update_p.hpp"
#include <QCoreApplication>
#include <QNetworkAccessManager>
#include <algorithm>

namespace ModUpdate {
namespace {
using Channel = ModRelease::Channel;
using Kind = ModDependency::Kind;

QString dependencyLabel(const ModDependency &dep) {
  QString type;
  switch (dep.kind) {
  case Kind::Required:
    type = QCoreApplication::translate("ModUpdate", "必需");
    break;
  case Kind::Optional:
    type = QCoreApplication::translate("ModUpdate", "可选");
    break;
  case Kind::Embedded:
    type = QCoreApplication::translate("ModUpdate", "内嵌");
    break;
  case Kind::Incompatible:
    type = QCoreApplication::translate("ModUpdate", "不兼容");
    break;
  default:
    type = QCoreApplication::translate("ModUpdate", "未知");
  }
  if (!dep.target)
    return type + " · " + dep.fileName;
  const auto &ref = *dep.target;
  return type + " · " + ref.projectId +
         (ref.releaseId.isEmpty() ? QString{} : " @ " + ref.releaseId);
}

void dependencyDiff(Details &plan, const QString &title,
                    const ModRelease &before, const ModRelease &after) {
  auto labels = [](const ModRelease &version) {
    QStringList list;
    if (version.dependencies)
      for (const auto &dep : *version.dependencies)
        list.append(dependencyLabel(dep));
    return list;
  };
  const auto old = labels(before), now = labels(after);
  for (const auto &item : now)
    if (!old.contains(item))
      plan.notes.append(title + QCoreApplication::translate("ModUpdate", " · 新增关系 · ") + item);
  for (const auto &item : old)
    if (!now.contains(item))
      plan.notes.append(QCoreApplication::translate("ModUpdate", "%1 · 移除关系 · %2（保留已有文件）")
                            .arg(title, item));
}

struct Node {
  ModRelease version;
  QString title;
  QString path;
  QString existing;
};

using ModConstraints::Branch;

// 保留项目和手动选中的发布固定，自动升级及新增前置按发布顺序枚举。
// 每个分支都从根重建平台依赖图，跨层精确约束变化时丢弃上一轮的边。
class Resolver {
public:
  Resolver(const Catalog &catalog, const Source &source)
      : catalog(catalog), source(source) {}

  QString projectKey(const QString &id) const {
    return modProjectKey({source.id, id, {}});
  }

  void solveBranch(Details &plan, const QMap<QString, Node> &roots,
                   const QList<const Candidate *> &upgrades,
                   const QMap<QString, QString> &selection, Branch &branch) {
    auto active = roots;
    for (const auto *item : upgrades) {
      const auto key = item->project.projectId;
      const auto id = projectKey(key);
      const auto pin = selection.value(item->fileName);
      const auto desired = pin.isEmpty() ? branch.choices.value(id) : pin;
      auto version = item->upgrades.cbegin();
      if (!desired.isEmpty())
        version =
            std::ranges::find(item->upgrades, desired, &ModRelease::releaseId);
      if (version == item->upgrades.cend()) {
        plan.errors << QCoreApplication::translate("ModUpdate",
                                                   "无效的发布选择 · ") +
                           item->fileName;
        break;
      }
      if (pin.isEmpty())
        for (auto it = std::next(version); it != item->upgrades.cend(); ++it)
          if (const auto *file = primary(*it, false))
            branch.alternatives[id].append({it->releaseId, *file, {}});
      auto &node = active[key];
      node.version = *version;
      node.path = item->title + " @ " + version->releaseId;
      plan.notes << item->title + " · " + label(item->current) + " → " +
                        label(*version);
      dependencyDiff(plan, item->title, item->current, *version);
      install(plan, key, node, branch);
    }
    if (plan.errors.isEmpty())
      resolve(plan, active, branch);
  }

  void resolve(Details &plan, const QMap<QString, Node> &roots,
               Branch &branch) {
    const auto initial = branch;
    QMap<QString, QString> hints;
    for (int round = 0; round < 32; ++round) {
      branch = initial;
      QMap<QString, Node> chosen = roots;
      QMap<QString, QString> pins;
      QMap<QString, QString> pinnedBy;
      QList<QPair<ModRef, QString>> excludes;
      QStringList queue = roots.keys();
      QStringList errors;
      for (qsizetype i = 0; i < queue.size(); ++i) {
        if (cancelled(source.cancelled)) {
          plan.errors << QCoreApplication::translate("ModUpdate", "已取消依赖检查。");
          return;
        }
        const auto parent = chosen.value(queue.at(i));
        const auto parentKey = projectKey(queue.at(i));
        if (!parent.version.dependencies) {
          branch.conflict(parentKey);
          errors << parent.path + QCoreApplication::translate("ModUpdate", " · 来源未提供依赖数据。");
          continue;
        }
        for (const auto &dep : *parent.version.dependencies) {
          if (dep.kind == Kind::Embedded || dep.kind == Kind::Optional)
            continue;
          if (dep.kind == Kind::Unknown || !dep.target ||
              dep.target->sourceId != source.id) {
            branch.conflict(parentKey);
            errors << parent.path +
                          QCoreApplication::translate("ModUpdate",
                                                      " · 无法确认依赖 · ") +
                          dependencyLabel(dep);
            continue;
          }
          auto ref = *dep.target;
          if (ref.projectId.isEmpty()) {
            auto exact = get(ref);
            if (!exact) {
              branch.conflict(parentKey);
              errors << parent.path + " · " + exact.error();
              continue;
            }
            ref.projectId = exact->project.ref.projectId;
          }
          const auto key = ref.projectId;
          const auto childKey = projectKey(key);
          branch.parents[childKey].append(parentKey);
          const auto path =
              parent.path + " → " + key +
              (ref.releaseId.isEmpty() ? QString{} : " @ " + ref.releaseId);
          if (dep.kind == Kind::Incompatible) {
            excludes.append({ref, path});
            continue;
          }
          if (!ref.releaseId.isEmpty()) {
            if (pins.contains(key) && pins.value(key) != ref.releaseId) {
              branch.conflict(childKey);
              errors << path + QCoreApplication::translate("ModUpdate", " · 与固定要求冲突 · ") + pinnedBy.value(key);
              continue;
            }
            pins[key] = ref.releaseId;
            pinnedBy[key] = path;
          }
          if (chosen.contains(key))
            continue;
          if (chosen.size() >= 1024) {
            plan.errors << QCoreApplication::translate("ModUpdate", "依赖图过大，已停止。");
            return;
          }
          ref.releaseId = pins.value(key, hints.value(key));
          auto node = choose(ref, path, branch);
          if (!node) {
            branch.conflict(childKey);
            errors << path + " · " + node.error();
            continue;
          }
          chosen.insert(key, *node);
          queue.append(key);
        }
      }
      if (hints != pins) {
        hints = pins;
        continue;
      }
      for (auto it = pins.cbegin(); it != pins.cend(); ++it) {
        if (chosen.contains(it.key()) &&
            chosen.value(it.key()).version.releaseId != it.value()) {
          branch.conflict(projectKey(it.key()));
          errors << pinnedBy.value(it.key()) + QCoreApplication::translate("ModUpdate", " · 与所选或保留版本冲突 · ") +
                        chosen.value(it.key()).path +
                        QCoreApplication::translate("ModUpdate", "。请调整勾选或目标版本。");
        }
      }
      for (const auto &[ref, path] : excludes) {
        const auto other = chosen.constFind(ref.projectId);
        if (other != chosen.cend() &&
            (ref.releaseId.isEmpty() ||
             ref.releaseId == other->version.releaseId)) {
          branch.conflict(projectKey(ref.projectId));
          errors << QCoreApplication::translate("ModUpdate", "%1 · 与 %2 不兼容。")
                        .arg(path, other->path);
        }
        if (!untracked.isEmpty()) {
          auto info = get(ref, false);
          if (!info) {
            errors << path + QCoreApplication::translate("ModUpdate", " · 无法核对本地不兼容项 · ") + info.error();
            continue;
          }
          for (const auto &candidate : info->releases) {
            const auto file = localMatch(candidate);
            if (!file.isEmpty()) {
              branch.conflict(projectKey(ref.projectId));
              errors << QCoreApplication::translate("ModUpdate", "%1 · 与本地文件 %2 不兼容。")
                            .arg(path, file);
              break;
            }
          }
        }
      }
      for (auto it = chosen.cbegin(); it != chosen.cend(); ++it) {
        if (roots.contains(it.key()))
          continue;
        if (!it->existing.isEmpty()) {
          plan.notes << it->path + QCoreApplication::translate("ModUpdate", " · 复用本地 ") + it->existing;
          plan.guards.insert("mods/" + it->existing,
                             untracked.value(it->existing));
          continue;
        }
        plan.notes << QCoreApplication::translate("ModUpdate", "新增必需前置 · ") + it->title + " · " +
                          label(it->version) + " · " + it->path;
        install(plan, it.key(), *it, branch);
      }
      plan.errors.append(errors);
      return;
    }
    plan.errors << QCoreApplication::translate("ModUpdate", "依赖约束无法稳定选版，已停止。");
  }

  void install(Details &plan, const QString &key, const Node &node,
               Branch &branch) {
    const auto *file = primary(node.version, false);
    if (!file) {
      branch.conflict(projectKey(key));
      plan.errors << node.title + QCoreApplication::translate("ModUpdate", " · 缺少可校验的 JAR。");
      return;
    }
    const auto path = "mods/" + file->fileName;
    const auto previous = plan.changes.value(path).after;
    if (previous || (file->fileName != node.existing &&
                     occupied(plan.target.instance.filePath(path)))) {
      branch.conflict(projectKey(key));
      if (previous)
        branch.conflict(modProjectKey(previous->ref));
      plan.errors << QCoreApplication::translate("ModUpdate", "文件名冲突 · ") + file->fileName;
      return;
    }
    releases.insert({key, node.version.releaseId}, node.version);
    plan.changes[path].after = Payload{*file,
                                       {source.id, key, node.version.releaseId},
                                       node.title,
                                       node.version.version};
  }

  void remember(const Details &plan) const {
    for (const auto &change : plan.changes) {
      if (!change.after)
        continue;
      const auto &ref = change.after->ref;
      const auto version = releases.constFind({ref.projectId, ref.releaseId});
      if (version != releases.cend())
        plan.target.index.rememberRelease(ref, *version);
    }
  }

  QMap<QString, ModFile> untracked;

private:
  Result<ModInfo> get(const ModRef &ref, bool filtered = true) {
    const auto key =
        QStringList{ref.projectId, ref.releaseId, filtered ? "1" : "0"};
    if (const auto it = cache.constFind(key); it != cache.cend())
      return *it;
    ModFilter filter;
    if (filtered && ref.releaseId.isEmpty())
      filter = {catalog.target.spec.minecraftVersion, catalog.target.loader};
    auto result = fetch(source, ref, filter);
    cache.insert(key, result);
    return result;
  }

  QString localMatch(const ModRelease &version) const {
    for (const auto &file : version.files) {
      const auto hash = file.hashes.value("sha512").toLower();
      if (hash.isEmpty())
        continue;
      for (auto it = untracked.cbegin(); it != untracked.cend(); ++it)
        if (it->hashes.value("sha512") == hash &&
            (file.size < 0 || it->size == file.size))
          return it.key();
    }
    return {};
  }

  Result<Node> choose(const ModRef &ref, const QString &path, Branch &branch) {
    auto info = get(ref);
    if (!info)
      return std::unexpected(info.error());
    const ModRelease *best = nullptr;
    const auto key = projectKey(ref.projectId);
    const auto requested =
        ref.releaseId.isEmpty() ? branch.choices.value(key) : ref.releaseId;
    for (const auto &release : info->releases) {
      if (!compatible(release, catalog.target, false))
        continue;
      // 未跟踪但已启用的本地 JAR 是固定的，不能为消除冲突另装一份。
      const auto match = localMatch(release);
      if (!match.isEmpty()) {
        branch.alternatives.remove(key);
        return Node{release, info->project.name, path, match};
      }
      const auto *file = primary(release, false);
      if (!file || !inChannel(release, catalog.channel) ||
          !release.publishedAt.isValid())
        continue;
      if (!best) {
        if (requested.isEmpty() || requested == release.releaseId)
          best = &release;
      } else {
        branch.alternatives[key].append({release.releaseId, *file, {}});
      }
    }
    if (!best)
      return std::unexpected(
          QCoreApplication::translate("ModUpdate", "未找到符合版本、加载器和发布渠道的必需前置。"));
    const auto file = primary(*best, false);
    for (const auto &record : catalog.records) {
      if (record.enabled)
        continue;
      const auto disabled = instanceModDirectory(catalog.target.instance, false)
                                .filePath(record.fileName);
      if ((record.sourceId == ref.sourceId &&
           record.projectId == ref.projectId) ||
          record.fileName == file->fileName ||
          (record.fileSize == file->size && fingerprint(disabled, file)))
        return std::unexpected(
            QCoreApplication::translate(
                "ModUpdate", "依赖的模组已被禁用，请先确认是否要启用：%1")
                .arg(record.fileName));
    }
    return Node{*best, info->project.name, path, {}};
  }

  const Catalog &catalog;
  const Source &source;
  QMap<QStringList, Result<ModInfo>> cache;
  QMap<QPair<QString, QString>, ModRelease> releases;
};

// 将事务中的最终文件交给安装和更新共用的清单校验器。旧文件已从 retained
// 中剔除。
void checkManifests(Details &plan, Branch &branch,
                    const ModConstraints::Metadata &retained,
                    ModConstraints::Manifests &manifests, bool checkRetained) {
  QSet<QString> targets;
  ModInstallPlan constraints;
  for (auto it = plan.changes.cbegin(); it != plan.changes.cend(); ++it) {
    const auto path = it.key().toCaseFolded();
    if (targets.contains(path))
      plan.errors << QCoreApplication::translate("ModUpdate",
                                                 "路径仅大小写不同 · ") +
                         it.key();
    targets.insert(path);
    if (it->after) {
      const auto &payload = *it->after;
      constraints.files.append(PlannedMod{payload.ref, payload.title,
                                          payload.file, payload.version});
    }
  }
  if (plan.errors.isEmpty()) {
    ModConstraints::validate(branch, constraints, retained, manifests,
                             checkRetained);
    plan.notes.append(constraints.unverified);
    plan.errors.append(constraints.unresolved);
    for (const auto &file : constraints.files)
      plan.changes["mods/" + file.file.fileName].after->preview = file.preview;
  }
}

} // namespace

Catalog checkMods(const Target &target, const Source &source, Channel channel,
                  IndexMode mode) {
  Catalog out{target};
  out.channel = channel;
  if (const auto valid = checkTarget(target); !valid) {
    out.errors << valid.error();
    return out;
  }
  if (target.spec.minecraftVersion.isEmpty() || target.loader.isEmpty()) {
    out.errors << QCoreApplication::translate("ModUpdate", "实例未配置可用的 Minecraft 版本和模组加载器。");
    return out;
  }
  {
    InstanceModManager manager(target.instance, target.library(), target.index,
                               target.loader);
    if (auto locked = manager.reserve(); !locked) {
      out.errors << locked.error();
      return out;
    }
    if (mode == IndexMode::Refresh) {
      if (auto scan = manager.refresh(); !scan) {
        out.errors << scan.error();
        return out;
      }
    } else if (!target.index.error().isEmpty()) {
      out.errors << QCoreApplication::translate("ModUpdate", "当前索引不可用，请在「资源管理 → 模组管理」中刷新。");
      return out;
    }
    out.records = target.index.records(ModScope::All);
  }
  QSet<QString> projects;
  QJsonObject managed;
  if (occupied(target.instance.filePath(manifestPath))) {
    const auto digest = fingerprint(target.instance.filePath(manifestPath));
    if (!digest) {
      out.errors << digest.error();
      return out;
    }
    out.manifest = *digest;
    const auto origin = readObject(target.instance.filePath(manifestPath));
    if (!origin) {
      out.errors << origin.error();
      return out;
    }
    if (origin->value("source") == source.id) {
      const auto pack = readManifest(target);
      if (!pack) {
        out.errors << pack.error();
        return out;
      }
      managed = (*pack)["files"].toObject();
    }
  }
  for (const auto &record : std::as_const(out.records)) {
    if (cancelled(source.cancelled)) {
      out.errors << QCoreApplication::translate("ModUpdate", "已取消检查。");
      break;
    }
    const auto name = record.fileName;
    if (!record.enabled) {
      out.notes << QCoreApplication::translate("ModUpdate", "保留已禁用文件 · ") + name;
      continue;
    }
    if (managed.contains("mods/" + name)) {
      out.notes << QCoreApplication::translate("ModUpdate", "由整合包管理 · ") + name;
      continue;
    }
    if (record.sourceId != source.id || record.projectId.isEmpty() ||
        record.releaseId.isEmpty()) {
      out.notes << QCoreApplication::translate("ModUpdate", "跳过未记录此来源或发布 ID 的文件 · ") + name;
      continue;
    }
    if (projects.contains(record.projectId)) {
      out.errors << QCoreApplication::translate("ModUpdate", "同一项目有多个启用文件，请先处理重复项 · ") +
                        record.projectId;
      continue;
    }
    projects.insert(record.projectId);
    auto item = candidates(target, source,
                           {source.id, record.projectId, record.releaseId},
                           channel, false);
    if (!item) {
      out.errors << name + " · " + item.error();
      continue;
    }
    const auto filePath = target.instance.filePath("mods/" + name);
    const auto found =
        std::ranges::find_if(item->current.files, [&](const ModFile &file) {
          return file.fileName.endsWith(".jar", Qt::CaseInsensitive) &&
                 file.size == record.fileSize &&
                 fingerprint(filePath, &file).has_value();
        });
    if (found == item->current.files.end()) {
      out.errors << name + QCoreApplication::translate("ModUpdate", " · 本地内容与已记录发布不符，请刷新或重新安装。");
      continue;
    }
    item->fileName = name;
    out.projects.append(std::move(*item));
  }
  return out;
}

Plan planMods(const Catalog &catalog, const QMap<QString, QString> &selection,
              const Source &source, std::optional<ModRef> install) {
  auto plan = std::make_shared<Details>();
  plan->target = catalog.target;
  plan->records = catalog.records;
  plan->errors = catalog.errors;
  if (catalog.manifest)
    plan->guards.insert(manifestPath, *catalog.manifest);
  if (!catalog.notes.isEmpty())
    plan->notes << QCoreApplication::translate("ModUpdate", "保留本地、禁用或整合包文件 %1 个。")
                       .arg(catalog.notes.size());
  if (!plan->errors.isEmpty())
    return plan;
  const auto &target = plan->target;
  if (const auto valid = checkTarget(target); !valid) {
    plan->errors << valid.error();
    return plan;
  }
  if (catalog.records != target.index.records(ModScope::All)) {
    plan->errors << QCoreApplication::translate("ModUpdate", "模组列表已变化，请重新检查。");
    return plan;
  }
  if (selection.isEmpty() && !install)
    plan->notes << QCoreApplication::translate("ModUpdate", "仅检查已安装版本的依赖，保留所有已有文件。");
  Resolver resolver(catalog, source);
  QMap<QString, Node> roots;
  QSet<QString> names;
  QList<const Candidate *> upgrades;
  auto pending = selection;
  for (const auto &item : catalog.projects) {
    const auto name = item.fileName;
    const auto key = item.project.projectId;
    const auto path = "mods/" + name;
    const auto absolute = target.instance.filePath(path);
    names.insert(name);
    const auto old =
        std::ranges::find_if(item.current.files, [&](const ModFile &file) {
          return file.fileName.endsWith(".jar", Qt::CaseInsensitive) &&
                 fingerprint(absolute, &file).has_value();
        });
    if (old == item.current.files.end() || item.project.sourceId != source.id) {
      plan->errors << QCoreApplication::translate("ModUpdate", "文件或来源已变化，请重新检查 · ") + name;
      continue;
    }
    Node node{item.current, item.title,
              item.title + " @ " + item.current.releaseId, name};
    if (pending.contains(name)) {
      const auto chosen = pending.take(name);
      if (item.upgrades.isEmpty() ||
          (!chosen.isEmpty() &&
           std::ranges::find(item.upgrades, chosen, &ModRelease::releaseId) ==
               item.upgrades.cend())) {
        plan->errors << QCoreApplication::translate("ModUpdate", "无效的发布选择 · ") + name;
        continue;
      }
      upgrades.append(&item);
      plan->changes[path].before = *old;
    } else {
      plan->guards.insert(path, *old);
      if (!compatible(item.current, target, false))
        plan->errors << name + QCoreApplication::translate("ModUpdate", " · 保留版本与当前实例不兼容。");
    }
    roots.insert(key, node);
  }
  if (!pending.isEmpty())
    plan->errors << QCoreApplication::translate("ModUpdate", "选中的文件不属于本次检查。");
  // 新安装也走更新事务。确切发布和已安装版本共同作为固定根，
  // 下载后的真实 ID 冲突只能使事务失败，不能在确认后追加移除项。
  if (install && plan->errors.isEmpty()) {
    const auto &ref = *install;
    if (!selection.isEmpty() || ref.projectId.isEmpty() ||
        ref.releaseId.isEmpty() ||
        std::ranges::any_of(catalog.records, [&](const auto &record) {
          return record.sourceId == ref.sourceId &&
                 record.projectId == ref.projectId;
        })) {
      plan->errors << QCoreApplication::translate("ModUpdate", "请选择一个尚未安装的项目和准确的发布版本。");
      return plan;
    }
    const auto info = fetch(source, ref);
    if (!info || info->project.kind != ResourceKind::Mod ||
        info->releases.size() != 1 ||
        !compatible(info->releases.first(), target, false)) {
      plan->errors << QCoreApplication::translate("ModUpdate", "无法确认安装版本、加载器和游戏版本兼容。");
      return plan;
    }
    const auto &release = info->releases.first();
    Node added{
        release, info->project.name, ref.projectId + " @ " + ref.releaseId, {}};
    roots.insert(ref.projectId, added);
    plan->notes << added.title + QCoreApplication::translate("ModUpdate", " · 安装 ") + label(release);
    Branch fixed;
    resolver.install(*plan, ref.projectId, added, fixed);
  }
  if (!plan->errors.isEmpty())
    return plan;
  ModConstraints::Metadata retained;
  for (const auto &rec : catalog.records) {
    if (!rec.enabled || selection.contains(rec.fileName))
      continue;
    const auto path = "mods/" + rec.fileName;
    const auto absolute = target.instance.filePath(path);
    if (auto meta = readModMetadata(absolute))
      retained.insert(rec.fileName, *meta);
    if (names.contains(rec.fileName))
      continue;
    const auto value = fingerprint(absolute);
    if (!value) {
      plan->errors << value.error();
      continue;
    }
    resolver.untracked.insert(rec.fileName, *value);
    if (retained.contains(rec.fileName))
      plan->guards.insert(path, *value);
  }
  if (!plan->errors.isEmpty())
    return plan;

  // 分段请求和清单解析都在当前预览工作线程中运行。只在首次未命中时创建网络对象。
  std::optional<QNetworkAccessManager> network;
  RangeLookup ranges;
  if (source.ranges || target.allowMetadataRanges)
    ranges = [&](const QUrl &url, qint64 first,
                 qint64 last) -> std::expected<DownloadRange, QString> {
      if (cancelled(source.cancelled))
        return std::unexpected(
            QCoreApplication::translate("ModUpdate", "已取消依赖检查。"));
      if (source.ranges)
        return source.ranges(url, first, last);
      if (!network)
        network.emplace();
      return DownloadManager::readRange(*network, url, first, last);
    };
  ModConstraints::Manifests manifests(
      [&](const ModFile &file, bool allowRemote) -> std::optional<ModMetadata> {
        if (cancelled(source.cancelled))
          return {};
        auto result =
            probeMod(file, target.hashes, allowRemote ? ranges : RangeLookup{});
        if (!result)
          return {};
        return std::move(result->metadata);
      });

  ModConstraints::Search search;
  search.push({});
  std::shared_ptr<Details> first;
  while (!search.pending.isEmpty()) {
    if (cancelled(source.cancelled)) {
      plan->errors << QCoreApplication::translate("ModUpdate",
                                                  "已取消依赖检查。");
      return plan;
    }
    auto attempt = std::make_shared<Details>(*plan);
    Branch branch;
    branch.choices = search.pending.dequeue();
    branch.requireMetadata = bool(ranges);
    resolver.solveBranch(*attempt, roots, upgrades, selection, branch);
    if (attempt->errors.isEmpty())
      checkManifests(*attempt, branch, retained, manifests,
                     selection.isEmpty() && !install);
    if (cancelled(source.cancelled))
      attempt->errors << QCoreApplication::translate("ModUpdate",
                                                     "已取消依赖检查。");
    if (attempt->errors.isEmpty()) {
      if (attempt->changes.isEmpty())
        attempt->notes << QCoreApplication::translate(
            "ModUpdate", "未发现缺少的必需前置或已声明的冲突。");
      resolver.remember(*attempt);
      return attempt;
    }
    attempt->errors.removeDuplicates();
    if (!first)
      first = attempt;
    search.expand(branch);
  }
  if (search.exhausted)
    first->errors.prepend(QCoreApplication::translate(
        "ModUpdate", "已达到选版搜索上限，尚未确认可行组合。"));
  return first;
}
} // namespace ModUpdate
