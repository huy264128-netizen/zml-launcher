#include "Update_p.hpp"
#include <QCoreApplication>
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

// 所选和未选的已安装项目都是固定根。缺失的前置共同选版，跨层新发现的固定
// 要求使这一轮从根重新展开，避免保留被替换候选的旧依赖边。
class Resolver {
public:
  Resolver(const Catalog &catalog, const Source &source)
      : catalog(catalog), source(source) {}

  void resolve(Details &plan, const QMap<QString, Node> &roots) {
    QMap<QString, QString> hints;
    for (int round = 0; round < 32; ++round) {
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
        if (!parent.version.dependencies) {
          errors << parent.path + QCoreApplication::translate("ModUpdate", " · 来源未提供依赖数据。");
          continue;
        }
        for (const auto &dep : *parent.version.dependencies) {
          if (dep.kind == Kind::Embedded || dep.kind == Kind::Optional)
            continue;
          if (dep.kind == Kind::Unknown || !dep.target ||
              dep.target->sourceId != source.id) {
            errors << parent.path + QCoreApplication::translate("ModUpdate", " · 无法确认依赖 · ") + dependencyLabel(dep);
            continue;
          }
          auto ref = *dep.target;
          if (ref.projectId.isEmpty()) {
            auto exact = get(ref);
            if (!exact) {
              errors << parent.path + " · " + exact.error();
              continue;
            }
            ref.projectId = exact->project.ref.projectId;
          }
          const auto key = ref.projectId;
          const auto path =
              parent.path + " → " + key +
              (ref.releaseId.isEmpty() ? QString{} : " @ " + ref.releaseId);
          if (dep.kind == Kind::Incompatible) {
            excludes.append({ref, path});
            continue;
          }
          if (!ref.releaseId.isEmpty()) {
            if (pins.contains(key) && pins.value(key) != ref.releaseId) {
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
          auto node = choose(ref, path);
          if (!node) {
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
            chosen.value(it.key()).version.releaseId != it.value())
          errors << pinnedBy.value(it.key()) + QCoreApplication::translate("ModUpdate", " · 与所选或保留版本冲突 · ") +
                        chosen.value(it.key()).path +
                        QCoreApplication::translate("ModUpdate", "。请调整勾选或目标版本。");
      }
      for (const auto &[ref, path] : excludes) {
        const auto other = chosen.constFind(ref.projectId);
        if (other != chosen.cend() &&
            (ref.releaseId.isEmpty() ||
             ref.releaseId == other->version.releaseId))
          errors << QCoreApplication::translate("ModUpdate", "%1 · 与 %2 不兼容。")
                        .arg(path, other->path);
        if (!untracked.isEmpty()) {
          auto info = get(ref, false);
          if (!info) {
            errors << path + QCoreApplication::translate("ModUpdate", " · 无法核对本地不兼容项 · ") + info.error();
            continue;
          }
          for (const auto &candidate : info->releases) {
            const auto file = localMatch(candidate);
            if (!file.isEmpty()) {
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
        install(plan, it.key(), *it);
      }
      plan.errors.append(errors);
      return;
    }
    plan.errors << QCoreApplication::translate("ModUpdate", "依赖约束无法稳定选版，已停止。");
  }

  void install(Details &plan, const QString &key, const Node &node) const {
    const auto *file = primary(node.version, false);
    if (!file) {
      plan.errors << node.title + QCoreApplication::translate("ModUpdate", " · 缺少可校验的 JAR。");
      return;
    }
    const auto path = "mods/" + file->fileName;
    if (plan.changes.value(path).after ||
        (file->fileName != node.existing &&
         occupied(plan.target.instance.filePath(path)))) {
      plan.errors << QCoreApplication::translate("ModUpdate", "文件名冲突 · ") + file->fileName;
      return;
    }
    plan.target.index.rememberRelease({source.id, key, node.version.releaseId}, node.version);
    plan.changes[path].after = Payload{*file,
                                       {source.id, key, node.version.releaseId},
                                       node.title,
                                       node.version.version};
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

  Result<Node> choose(const ModRef &ref, const QString &path) {
    auto info = get(ref);
    if (!info)
      return std::unexpected(info.error());
    const ModRelease *best = nullptr;
    QString match;
    for (const auto &release : info->releases) {
      if (!compatible(release, catalog.target, false))
        continue;
      match = localMatch(release);
      if (!match.isEmpty()) {
        best = &release;
        break;
      }
      if (!best && inChannel(release, catalog.channel) &&
          primary(release, false) && release.publishedAt.isValid())
        best = &release;
    }
    if (!best)
      return std::unexpected(
          QCoreApplication::translate("ModUpdate", "未找到符合版本、加载器和发布渠道的必需前置。"));
    if (match.isEmpty()) {
      const auto file = primary(*best, false);
      for (const auto &record : catalog.records) {
        if (record.enabled)
          continue;
        const auto disabled =
            instanceModDirectory(catalog.target.instance, false)
                .filePath(record.fileName);
        if ((record.sourceId == ref.sourceId &&
             record.projectId == ref.projectId) ||
            record.fileName == file->fileName ||
            (record.fileSize == file->size && fingerprint(disabled, file)))
          return std::unexpected(
              QCoreApplication::translate("ModUpdate", "前置已禁用，请先确认是否启用：") +
              record.fileName);
      }
    }
    return Node{*best, info->project.name, path, match};
  }

  const Catalog &catalog;
  const Source &source;
  QMap<QStringList, Result<ModInfo>> cache;
};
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
      out.errors << QCoreApplication::translate("ModUpdate", "当前索引不可用，请在首页「模组管理」中刷新。");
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
      const auto version =
          std::ranges::find(item.upgrades, chosen, &ModRelease::releaseId);
      if (version == item.upgrades.cend()) {
        plan->errors << QCoreApplication::translate("ModUpdate", "无效的发布选择 · ") + name;
        continue;
      }
      node.version = *version;
      node.path = item.title + " @ " + chosen;
      plan->notes << item.title + " · " + label(item.current) + " → " +
                         label(*version);
      dependencyDiff(*plan, item.title, item.current, *version);
      plan->changes[path].before = *old;
      resolver.install(*plan, key, node);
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
    resolver.install(*plan, ref.projectId, added);
  }
  if (!plan->errors.isEmpty())
    return plan;
  for (const auto &rec : catalog.records) {
    if (!rec.enabled || names.contains(rec.fileName))
      continue;
    const auto value =
        fingerprint(target.instance.filePath("mods/" + rec.fileName));
    if (!value) {
      plan->errors << value.error();
      continue;
    }
    resolver.untracked.insert(rec.fileName, *value);
  }
  resolver.resolve(*plan, roots);
  QSet<QString> targets;
  for (auto it = plan->changes.cbegin(); it != plan->changes.cend(); ++it) {
    if (targets.contains(it.key().toCaseFolded()))
      plan->errors << QCoreApplication::translate("ModUpdate", "路径仅大小写不同 · ") + it.key();
    targets.insert(it.key().toCaseFolded());
  }
  plan->errors.removeDuplicates();
  if (plan->errors.isEmpty() && plan->changes.isEmpty())
    plan->notes << QCoreApplication::translate("ModUpdate", "未发现缺少的必需前置或已声明的冲突。");
  return plan;
}
} // namespace ModUpdate
