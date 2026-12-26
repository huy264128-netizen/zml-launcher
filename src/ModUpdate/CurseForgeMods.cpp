#include "CurseForge_p.hpp"
#include "SourceModReview_p.hpp"
#include <QCoreApplication>
#include <algorithm>

namespace ModUpdate {
namespace {
using Channel = ModRelease::Channel;
using Code = ModSourceError::Code;

bool known(const InstalledModRecord &rec) {
  return rec.sourceId == cf::id && !rec.projectId.isEmpty() &&
         !rec.releaseId.isEmpty();
}

// 列表与精确查询都先核对类型、兼容性及分发信息。不能把受限文件当成
// 本地命中，也不能让其他资源分类参与 JAR 依赖解算。
Source modFiles(const Source &source, const Target &target,
                QStringList *notes = nullptr, cf::Pins *seen = nullptr,
                const QMultiMap<qint64, QString> &locals = {}) {
  Source result = source;
  result.lookup =
      [lookup = source.lookup, target, notes, seen,
       locals](ModInfoQuery query) -> std::expected<ModInfo, ModSourceError> {
    auto response = lookup(query);
    if (!response)
      return response;
    if (response->project.kind != ResourceKind::Mod)
      return std::unexpected(
          ModSourceError{Code::InvalidData, QCoreApplication::translate("ModUpdate", "CurseForge 项目不是模组。")});
    auto &releases = response->releases;
    const auto project = response->project.ref.projectId;
    // 没有筛选的项目查询来自不兼容项检查，也要识别已安装的其他游戏版本。
    const bool exclusion = query.ref.releaseId.isEmpty() &&
                           query.filter.minecraftVersion.isEmpty();
    for (auto it = releases.begin(); it != releases.end();) {
      const auto path = cf::destination(target, ResourceKind::Mod, *it);
      if (!path && !exclusion) {
        if (!query.ref.releaseId.isEmpty())
          return std::unexpected(
              ModSourceError{Code::InvalidData, path.error()});
        if (notes)
          notes->append(QCoreApplication::translate("ModUpdate", "跳过项目 %1 的文件 %2 · %3")
                            .arg(project, it->releaseId, path.error()));
        it = releases.erase(it);
        continue;
      }
      if (seen && it->files.size() == 1) {
        auto &file = it->files.first();
        // 共用解算器用 SHA-512 识别未知本地文件。只有本地字节通过来源的
        // SHA-1 和大小检查时才补齐本机计算值，不把任何摘要传给 API。
        if (file.hashes.contains("sha1")) {
          for (const auto &local : locals.values(file.size)) {
            const auto match = fingerprint(local, &file);
            if (match) {
              file.hashes.insert("sha512", match->hashes.value("sha512"));
              break;
            }
          }
        }
        if (path) {
          const ModRef ref{cf::id, project, it->releaseId};
          const auto prev = seen->constFind(it->releaseId);
          if (prev != seen->cend() && (prev->ref.projectId != project ||
                                       !cf::sameRelease(prev->release, *it)))
            return std::unexpected(ModSourceError{
                Code::InvalidData, QCoreApplication::translate("ModUpdate", "CurseForge 返回了冲突的文件信息。")});
          seen->insert(it->releaseId,
                       {ref, ResourceKind::Mod, response->project.name, *it});
        }
      }
      ++it;
    }
    return response;
  };
  return result;
}

Result<QList<InstalledModRecord>> scan(Target &target, IndexMode mode) {
  if (const auto valid = cf::captureTarget(target); !valid)
    return std::unexpected(valid.error());
  if (!cf::matchesLoader(target))
    return std::unexpected(
        QCoreApplication::translate("ModUpdate", "请核对 Minecraft 版本及模组加载器。"));
  InstanceModManager manager(target.instance, target.library(), target.index,
                             target.loader);
  if (auto lock = manager.reserve(); !lock)
    return std::unexpected(lock.error());
  if (mode == IndexMode::Refresh)
    if (auto refreshed = manager.refresh(); !refreshed)
      return std::unexpected(refreshed.error());
  return target.index.records(ModScope::All);
}
} // namespace

Catalog checkSourceMods(const Target &target, const Source &source,
                        Channel channel, IndexMode mode) {
  if (source.id == "modrinth")
    return checkMods(target, source, channel, mode);
  Catalog out{target};
  out.channel = channel;
  if (source.id != cf::id || !source.lookup || channel == Channel::Unknown) {
    out.errors << QCoreApplication::translate("ModUpdate", "更新来源或发布渠道无效。");
    return out;
  }
  if (cancelled(source.cancelled)) {
    out.errors << QCoreApplication::translate("ModUpdate", "已取消检查。");
    return out;
  }
  const auto records = scan(out.target, mode);
  if (!records) {
    out.errors << records.error();
    return out;
  }
  out.records = *records;
  const auto origin = cf::origin(target);
  if (!origin) {
    out.errors << origin.error();
    return out;
  }
  out.manifest = origin->digest;
  QSet<QString> projects;
  const auto filtered = modFiles(source, target, &out.notes);
  for (const auto &rec : std::as_const(out.records)) {
    if (cancelled(source.cancelled)) {
      out.errors << QCoreApplication::translate("ModUpdate", "已取消检查。");
      break;
    }
    const auto name = rec.fileName;
    if (!rec.enabled) {
      out.notes << QCoreApplication::translate("ModUpdate", "保留已禁用文件 · ") + name;
      continue;
    }
    if (origin->managed.contains("mods/" + name)) {
      out.notes << QCoreApplication::translate("ModUpdate", "由整合包清单固定 · ") + name;
      continue;
    }
    if (!known(rec)) {
      out.notes << QCoreApplication::translate("ModUpdate", "保留其他来源或未记录项目及文件 ID 的模组 · ") + name;
      continue;
    }
    if (origin->fixedProjects.contains(rec.projectId)) {
      out.errors << QCoreApplication::translate("ModUpdate", "整合包固定项目的路径已改变 · ") + name;
      continue;
    }
    if (!cf::validId(rec.projectId) || !cf::validId(rec.releaseId) ||
        projects.contains(rec.projectId)) {
      out.errors << QCoreApplication::translate("ModUpdate", "CurseForge 项目或文件 ID 无效，或项目重复 · ") + name;
      continue;
    }
    projects.insert(rec.projectId);
    const ModRef current{cf::id, rec.projectId, rec.releaseId};
    auto item = candidates(target, filtered, current, channel, false);
    if (!item) {
      out.errors << name + " · " + item.error();
      continue;
    }
    const auto &file = item->current.files.first();
    const auto path = "mods/" + name;
    if (!safeParents(target.instance, path) || file.size != rec.fileSize ||
        !fingerprint(target.instance.filePath(path), &file)) {
      out.errors << QCoreApplication::translate("ModUpdate", "本地文件与 CurseForge 已记录发布不符 · ") + name;
      continue;
    }
    item->fileName = name;
    out.projects << std::move(*item);
  }
  return out;
}

SourcePlan planSourceMods(const Catalog &catalog,
                          const QMap<QString, QString> &selection,
                          const Source &source) {
  return reviewSourceMods(catalog, selection, source, {}, catalog.channel, nullptr);
}

SourcePlan reviewSourceMods(const Catalog &catalog,
                            const QMap<QString, QString> &selection,
                            const Source &source, std::optional<ModRef> install,
                            ModRelease::Channel dependencyChannel,
                            ModPlanSummary *summary) {
  if (summary)
    *summary = {};
  Catalog verified = catalog;
  if (source.id == "modrinth") {
    verified.channel = dependencyChannel;
    const auto plan = planMods(verified, selection, source, install);
    if (summary)
      *summary = ModPlanSummary::from(plan);
    return plan;
  }
  const auto &target = verified.target;
  auto fail = [&](const QString &reason) {
    auto plan = std::make_shared<Details>();
    plan->target = target;
    plan->errors << reason;
    return SourcePlan(plan);
  };
  if (source.id != cf::id || !source.lookup ||
      catalog.channel == Channel::Unknown)
    return fail(QCoreApplication::translate("ModUpdate", "更新来源或发布渠道无效。"));
  if (cancelled(source.cancelled))
    return fail(QCoreApplication::translate("ModUpdate", "已取消预览。"));
  if (!catalog.errors.isEmpty())
    return fail(catalog.errors.join('\n'));
  auto records = scan(verified.target, IndexMode::Snapshot);
  if (!records || *records != catalog.records)
    return fail(records ? QCoreApplication::translate("ModUpdate", "模组列表已变化，请重新检查。")
                        : records.error());
  const auto origin = cf::origin(target);
  if (!origin)
    return fail(origin.error());
  if (install && (!selection.isEmpty() || install->sourceId != cf::id ||
                  !cf::validId(install->projectId) ||
                  !cf::validId(install->releaseId) ||
                  origin->fixedProjects.contains(install->projectId)))
    return fail(QCoreApplication::translate("ModUpdate", "请选择一个非整合包固定的精确模组发布。"));
  if (catalog.manifest.has_value() != origin->digest.has_value() ||
      (catalog.manifest && catalog.manifest->hashes != origin->digest->hashes))
    return fail(QCoreApplication::translate("ModUpdate", "整合包来源已变化，请重新检查。"));

  // 从索引重建根集合。包内版本也必须满足其他根的要求，且不可单独更新。
  const auto managed = origin->pack.value("files").toObject();
  auto pending = selection;
  QMap<QString, ModRef> roots;
  QSet<QString> projects;
  QList<ModRef> refs;
  QMultiMap<qint64, QString> locals;
  for (const auto &rec : catalog.records) {
    if (!rec.enabled)
      continue;
    const auto name = rec.fileName;
    const auto path = "mods/" + name;
    if (!safeParents(target.instance, path))
      return fail(QCoreApplication::translate("ModUpdate", "模组路径已改变 · ") + name);
    const auto item = managed.value(path).toObject();
    ModRef ref{cf::id, rec.projectId, rec.releaseId};
    if (item.contains("projectId")) {
      ref = {cf::id, item["projectId"].toString(),
             item["releaseId"].toString()};
      if (pending.contains(name) ||
          (!rec.sourceId.isEmpty() &&
           (rec.sourceId != cf::id || rec.projectId != ref.projectId ||
            rec.releaseId != ref.releaseId)))
        return fail(QCoreApplication::translate("ModUpdate", "整合包固定项不能独立替换或来源不符 · ") + name);
    } else if (!known(rec) || origin->managed.contains(path)) {
      locals.insert(rec.fileSize, target.instance.filePath(path));
      continue;
    }
    if (projects.contains(ref.projectId))
      return fail(QCoreApplication::translate("ModUpdate", "重复的已启用 CurseForge 项目 · ") + ref.projectId);
    projects.insert(ref.projectId);
    roots.insert(name, ref);
    refs << ref;
    if (pending.contains(name)) {
      ref.releaseId = pending.take(name);
      const auto row =
          std::ranges::find(catalog.projects, name, &Candidate::fileName);
      if (row == catalog.projects.cend() || row->project.sourceId != cf::id ||
          row->project.projectId != ref.projectId || row->upgrades.isEmpty() ||
          (!ref.releaseId.isEmpty() &&
           std::ranges::find(row->upgrades, ref.releaseId,
                             &ModRelease::releaseId) == row->upgrades.cend()))
        return fail(QCoreApplication::translate("ModUpdate", "无效的发布选择 · ") + name);
      if (!ref.releaseId.isEmpty())
        refs << ref;
    }
  }
  if (!pending.isEmpty())
    return fail(QCoreApplication::translate("ModUpdate", "选择了不在本次检查范围内的文件。"));
  auto pins = cf::resolve(target, refs, source.cancelled);
  if (!pins)
    return fail(pins.error());

  cf::Pins seen;
  const auto resolver = modFiles(source, target, nullptr, &seen, locals);
  verified.projects.clear();
  for (auto it = roots.cbegin(); it != roots.cend(); ++it) {
    const auto name = it.key();
    const auto path = "mods/" + name;
    const auto &ref = it.value();
    const auto &old = *pins->constFind(ref.releaseId);
    if (old.kind != ResourceKind::Mod)
      return fail(QCoreApplication::translate("ModUpdate", "已记录项目不是模组 · ") + name);
    Candidate current;
    current.fileName = name;
    current.project = {cf::id, ref.projectId, {}};
    current.title = old.title;
    current.current = old.release;
    if (managed.contains(path)) {
      const auto item = managed.value(path).toObject();
      const auto &file = old.release.files.first();
      if (file.fileName != name || item["size"].toInteger() != file.size ||
          item["sha1"].toString().toLower() != file.hashes.value("sha1"))
        return fail(QCoreApplication::translate("ModUpdate", "整合包固定文件与来源不一致 · ") + name);
    } else {
      const auto row =
          std::ranges::find(catalog.projects, name, &Candidate::fileName);
      if (row == catalog.projects.cend() || row->project.sourceId != cf::id ||
          row->project.projectId != ref.projectId ||
          !cf::sameRelease(row->current, old.release))
        return fail(QCoreApplication::translate("ModUpdate", "检查后项目或已安装发布已变化 · ") + name);
      if (selection.contains(name) && selection.value(name).isEmpty()) {
        // 用本次授权重新获取候选及直链。仅允许检查时可见且仍未变化的升级，
        // 最终选中的发布与新增前置一同进入确认后的精确文件复核。
        const auto fresh =
            candidates(target, resolver, ref, catalog.channel, false);
        if (!fresh)
          return fail(fresh.error());
        if (!cf::sameRelease(fresh->current, old.release))
          return fail(QCoreApplication::translate(
                          "ModUpdate", "已安装发布已变化，请重新检查 · ") +
                      name);
        for (const auto &release : fresh->upgrades) {
          const auto match = std::ranges::find(row->upgrades, release.releaseId,
                                               &ModRelease::releaseId);
          if (match != row->upgrades.cend() && cf::sameRelease(*match, release))
            current.upgrades.append(release);
        }
        if (current.upgrades.isEmpty())
          return fail(QCoreApplication::translate(
                          "ModUpdate", "升级候选已变化，请重新检查 · ") +
                      name);
      } else if (selection.contains(name)) {
        const auto chosen = selection.value(name);
        const auto &next = *pins->constFind(chosen);
        const auto match =
            std::ranges::find(row->upgrades, chosen, &ModRelease::releaseId);
        if (match == row->upgrades.cend() || next.kind != ResourceKind::Mod ||
            !cf::sameRelease(*match, next.release) ||
            !inChannel(next.release, catalog.channel) ||
            !next.release.publishedAt.isValid() ||
            !old.release.publishedAt.isValid() ||
            next.release.publishedAt <= old.release.publishedAt)
          return fail(QCoreApplication::translate("ModUpdate", "目标文件、发布时间或渠道已变化，请重新检查 · ") + name);
        current.upgrades << next.release;
      }
    }
    verified.projects << std::move(current);
  }

  verified.channel = dependencyChannel;
  const auto result = planMods(verified, selection, resolver, install);
  if (!executable(result)) {
    if (summary)
      *summary = ModPlanSummary::from(result);
    return SourcePlanData::wrap(result, {});
  }
  // 递归解算得到的必需前置也进入确认前的许可复核，忽略未选版本。
  for (auto it = result->changes.cbegin(); it != result->changes.cend(); ++it) {
    if (!it->after)
      continue;
    const auto &ref = it->after->ref;
    if (origin->fixedProjects.contains(ref.projectId) ||
        origin->managed.contains(it.key()))
      return fail(QCoreApplication::translate("ModUpdate", "不能自动替换或补装整合包固定项目 · ") + ref.projectId);
    if (cf::disabledConflict(target.instance, it.key()))
      return fail(QCoreApplication::translate("ModUpdate", "禁用目录存在同名文件或路径异常 · ") + it.key());
    if (!pins->contains(ref.releaseId) && seen.contains(ref.releaseId))
      pins->insert(ref.releaseId, seen.value(ref.releaseId));
    const auto pin = pins->constFind(ref.releaseId);
    if (pin == pins->cend() || pin->ref.projectId != ref.projectId ||
        pin->release.files.first().hashes.value("sha1") !=
            it->after->file.hashes.value("sha1"))
      return fail(QCoreApplication::translate("ModUpdate", "前置来源记录缺失或冲突。"));
  }
  // 已确认复用的本地前置不产生下载项，同样要复核其发布许可及依赖。
  QSet<QString> reused;
  for (const auto &guard : result->guards)
    reused.insert(guard.hashes.value("sha512"));
  for (const auto &pin : std::as_const(seen)) {
    const auto hash = pin.release.files.first().hashes.value("sha512");
    if (!hash.isEmpty() && reused.contains(hash))
      pins->insert(pin.ref.releaseId, pin);
  }
  if (summary)
    *summary = ModPlanSummary::from(result);
  return SourcePlanData::wrap(result, std::move(*pins));
}
} // namespace ModUpdate
