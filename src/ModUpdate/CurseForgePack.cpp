#include "CurseForge_p.hpp"
#include "InstallVersion/Modpack.hpp"

#include <QCoreApplication>
#include <QJsonDocument>
#include <algorithm>

namespace ModUpdate {
namespace {
using Kind = ModDependency::Kind;

struct Selection {
  QList<ModRef> refs;
  QMap<QString, QString> retained; // 清单之外的启用项目 ID → 本地文件名
  QMultiMap<qint64, QString> untracked;
  QSet<QString> selected;
};

Result<Selection> choose(const cf::Archive &input, const QJsonObject &old,
                         Details &plan, bool associate,
                         OptionalFiles optional) {
  Selection result;
  QSet<QString> previous, listed, installed;
  for (const auto &entry : old)
    if (const auto id = entry.toObject()["projectId"].toString(); !id.isEmpty())
      previous.insert(id);
  for (const auto &record : plan.records)
    if (record.enabled && record.sourceId == cf::id &&
        !record.projectId.isEmpty()) {
      if (installed.contains(record.projectId))
        return std::unexpected(QCoreApplication::translate("ModUpdate", "模组项目重复 · ") +
                               record.projectId);
      installed.insert(record.projectId);
    }

  bool warned = false;
  for (const auto &entry : input.files) {
    const auto object = entry.toObject();
    const auto project = QString::number(object["projectID"].toInt());
    const auto file = QString::number(object["fileID"].toInt());
    if (listed.contains(project))
      return std::unexpected(QCoreApplication::translate("ModUpdate", "清单包含重复项目 · ") + project);
    listed.insert(project);
    if (!object["required"].toBool(true) &&
        optional == OptionalFiles::KeepInstalled &&
        !(associate ? installed : previous).contains(project)) {
      plan.notes << QCoreApplication::translate("ModUpdate", "跳过未选择的可选项目 · ") + project;
      if (associate && !warned) {
        plan.notes << QCoreApplication::translate("ModUpdate", "首次关联只能从模组索引识别已安装的可选项。原包若安装了可"
                      "选资源包或光影，请选择包含全部可选项后重新预览。");
        warned = true;
      }
      continue;
    }
    result.selected.insert(project);
    result.refs << ModRef{cf::id, project, file};
  }
  if (result.selected.isEmpty())
    return std::unexpected(
        QCoreApplication::translate("ModUpdate", "没有可核对的固定项目，请检查清单或可选项。"));
  if (!associate && !previous.intersects(result.selected))
    return std::unexpected(
        QCoreApplication::translate("ModUpdate", "新旧清单没有共同项目，无法核对来源，请导入新实例。"));

  for (const auto &record : plan.records) {
    const auto path = "mods/" + record.fileName;
    const auto entry = old.value(path).toObject();
    if (record.enabled && entry.contains("projectId")) {
      if (!record.sourceId.isEmpty() &&
          (record.sourceId != cf::id ||
           record.projectId != entry["projectId"].toString() ||
           record.releaseId != entry["releaseId"].toString()))
        return std::unexpected(
            QCoreApplication::translate("ModUpdate", "已安装的模组与原清单来源不符 · ") + path);
      continue;
    }
    if (record.enabled &&
        (record.sourceId != cf::id || record.projectId.isEmpty() ||
         record.releaseId.isEmpty()))
      result.untracked.insert(record.fileSize, path);
    if (record.sourceId != cf::id || record.projectId.isEmpty())
      continue;
    if (result.selected.contains(record.projectId)) {
      if (!record.enabled)
        return std::unexpected(
            QCoreApplication::translate("ModUpdate", "整合包需要已禁用的项目，请先核对 · ") +
            record.fileName);
      if (!associate)
        return std::unexpected(QCoreApplication::translate("ModUpdate", "项目已由包外文件占用 · ") +
                               path);
      continue;
    }
    if (!record.enabled || record.releaseId.isEmpty())
      continue;
    if (result.retained.contains(record.projectId))
      return std::unexpected(QCoreApplication::translate("ModUpdate", "包外模组项目重复 · ") +
                             record.projectId);
    result.retained.insert(record.projectId, record.fileName);
    result.refs << ModRef{cf::id, record.projectId, record.releaseId};
  }
  return result;
}

// 只查询已授权发布明确声明的不兼容项目。摘要比对在本机进行，
// 不识别或登记未知文件的来源，也不使用返回的任何下载地址。
Result<void> checkLocalExclusions(Details &plan, const Selection &selection,
                                  const QSet<QString> &excluded,
                                  const Cancellation &cancel) {
  if (selection.untracked.isEmpty() || excluded.isEmpty())
    return {};
  const auto &game = plan.target.instance;
  for (const auto &path : selection.untracked) {
    if (cancelled(cancel))
      return std::unexpected(QCoreApplication::translate("ModUpdate", "已取消核对包外模组。"));
    if (!safeParents(game, path))
      return std::unexpected(QCoreApplication::translate("ModUpdate", "包外模组路径无效 · ") + path);
    const auto digest = fingerprint(game.filePath(path));
    if (!digest)
      return std::unexpected(digest.error());
    plan.guards.insert(path, *digest);
  }
  const auto source = curseForge(cancel);
  for (const auto &id : excluded) {
    const auto candidates = fetch(source, {cf::id, id, {}});
    if (!candidates)
      return std::unexpected(
          QCoreApplication::translate("ModUpdate", "无法核对包外模组与项目 %1 的冲突 · ").arg(id) +
          candidates.error());
    for (const auto &release : candidates->releases)
      for (const auto &file : release.files)
        for (const auto &path : selection.untracked.values(file.size)) {
          if (cancelled(cancel))
            return std::unexpected(QCoreApplication::translate("ModUpdate", "已取消核对包外模组。"));
          if (!file.hashes.contains("sha1"))
            return std::unexpected(
                QCoreApplication::translate("ModUpdate", "缺少排除本地冲突所需的 SHA-1 · ") + path);
          if (fingerprint(game.filePath(path), &file))
            return std::unexpected(
                QCoreApplication::translate("ModUpdate", "声明不兼容的项目 %1 与本地文件一致 · ")
                    .arg(id) +
                path);
        }
  }
  return {};
}

// 清单是整合包唯一的选版依据。缺失的必需前置不能擅自改成当前最新发布。
void checkRelations(Details &plan, const cf::Pins &pins,
                    const Selection &selection, const Cancellation &cancel) {
  QSet<QString> projects, excluded;
  for (const auto &pin : pins)
    projects.insert(pin.ref.projectId);
  for (const auto &pin : pins) {
    const auto &project = pin.ref.projectId;
    if (selection.retained.contains(project)) {
      const auto path = "mods/" + selection.retained.value(project);
      if (pin.kind != ResourceKind::Mod ||
          !safeParents(plan.target.instance, path)) {
        plan.errors << QCoreApplication::translate("ModUpdate", "无法核对包外模组 · ") + path;
        continue;
      }
      const auto digest = fingerprint(plan.target.instance.filePath(path),
                                      &pin.release.files.first());
      if (!digest)
        plan.errors << QCoreApplication::translate("ModUpdate", "包外模组与已记录发布不符 · ") + path;
      else
        plan.guards.insert(path, *digest);
    }
    if (!pin.release.dependencies) {
      plan.errors << QCoreApplication::translate("ModUpdate", "未提供依赖信息 · ") + project;
      continue;
    }
    for (const auto &dep : *pin.release.dependencies) {
      if (dep.kind == Kind::Optional || dep.kind == Kind::Embedded)
        continue;
      if (!dep.target || dep.target->sourceId != cf::id ||
          dep.kind == Kind::Unknown) {
        plan.errors << QCoreApplication::translate("ModUpdate", "无法核对依赖 · ") + project;
        continue;
      }
      const auto &id = dep.target->projectId;
      if (dep.kind == Kind::Required && !projects.contains(id))
        plan.errors << project + " → " + id +
                           QCoreApplication::translate("ModUpdate", " · 缺少必需前置，请核对清单、可选项或禁用状态。");
      else if (dep.kind == Kind::Required)
        plan.notes << project + " → " + id +
                          (selection.retained.contains(id) ? QCoreApplication::translate("ModUpdate", " · 保留包外前置")
                                                           : QCoreApplication::translate("ModUpdate", " · 清单固定前置"));
      if (dep.kind == Kind::Incompatible && projects.contains(id))
        plan.errors << QCoreApplication::translate("ModUpdate", "%1 与 %2 不兼容。").arg(project, id);
      else if (dep.kind == Kind::Incompatible)
        excluded.insert(id);
    }
  }
  if (plan.errors.isEmpty()) {
    const auto valid = checkLocalExclusions(plan, selection, excluded, cancel);
    if (!valid)
      plan.errors << valid.error();
  }
}

struct Contents {
  QJsonObject files;
  QMap<QString, Payload> remote;
};

Result<Contents> contents(Details &plan, const cf::Archive &input,
                          const QJsonObject &previous, const cf::Pins &pins,
                          const Selection &selection) {
  Contents result{input.overrides};
  QMap<QString, QString> oldIds, oldPaths;
  for (auto it = previous.begin(); it != previous.end(); ++it) {
    const auto old = it.value().toObject();
    if (!old.contains("projectId")) {
      if (input.jsonOnly)
        result.files.insert(it.key(), old);
      continue;
    }
    const auto project = old["projectId"].toString();
    oldIds.insert(project, old["releaseId"].toString());
    oldPaths.insert(old["releaseId"].toString(), it.key());
    if (!selection.selected.contains(project))
      plan.notes << QCoreApplication::translate("ModUpdate", "不再包含项目 %1 · 文件 %2")
                        .arg(project, old["releaseId"].toString());
  }
  for (const auto &pin : pins) {
    const auto &project = pin.ref.projectId;
    if (!selection.selected.contains(project))
      continue;
    const auto path = cf::destination(plan.target, pin.kind, pin.release);
    if (!path)
      return std::unexpected(path.error());
    if (result.files.contains(*path))
      return std::unexpected(QCoreApplication::translate("ModUpdate", "清单文件路径重复 · ") + *path);
    const auto &file = pin.release.files.first();
    const auto &id = pin.ref.releaseId;
    if (oldPaths.contains(id)) {
      const auto before = previous.value(oldPaths.value(id)).toObject();
      if (oldPaths.value(id) != *path || before["projectId"] != project ||
          before["sha1"].toString().toLower() != file.hashes.value("sha1") ||
          before["size"].toInteger() != file.size)
        return std::unexpected(
            QCoreApplication::translate("ModUpdate", "同一文件 ID 的路径或摘要已改变 · ") + id);
    }
    result.files.insert(*path,
                        QJsonObject{{"projectId", project},
                                    {"releaseId", id},
                                    {"size", file.size},
                                    {"sha1", file.hashes.value("sha1")}});
    result.remote.insert(
        *path, Payload{file, pin.ref, pin.title, pin.release.version});
    if (oldIds.value(project) != id) {
      const auto from =
          oldIds.contains(project) ? oldIds.value(project) + " → " : QString{};
      plan.notes << QCoreApplication::translate("ModUpdate", "%1 · 项目 %2 · 文件 %3 · %4")
                        .arg(pin.title, project, from + id, pin.release.version);
    }
  }
  if (auto valid = cf::validateFiles(result.files); !valid)
    return std::unexpected(valid.error());
  return result;
}

// 外部项目的旧文件必须逐字节吻合。覆盖文件则只替换仍等于原始内容的路径。
void diff(Details &plan, const QJsonObject &previous, const Contents &now,
          bool associate, const Cancellation &cancel) {
  const auto &game = plan.target.instance;
  auto paths = previous.keys() + now.files.keys();
  paths.removeDuplicates();
  paths.sort();
  QSet<QString> seen;
  for (const auto &path : std::as_const(paths)) {
    if (cancelled(cancel)) {
      plan.errors << QCoreApplication::translate("ModUpdate", "已取消核对文件。");
      return;
    }
    const auto key =
        path.normalized(QString::NormalizationForm_C).toCaseFolded();
    const auto old = previous.value(path).toObject();
    const auto next = now.files.value(path).toObject();
    const bool external =
        old.contains("projectId") || next.contains("projectId");
    if (!external && !cf::overlay(path)) {
      plan.notes << QCoreApplication::translate("ModUpdate", "保留更新范围外的路径 · ") + path;
      continue;
    }
    if (seen.contains(key) || !safeParents(game, path)) {
      plan.errors << QCoreApplication::translate("ModUpdate", "路径重名、存在链接或无法访问 · ") + path;
      continue;
    }
    seen.insert(key);
    if (external && !old.isEmpty() && !next.isEmpty() &&
        old["projectId"] != next["projectId"]) {
      plan.errors << QCoreApplication::translate("ModUpdate", "文件路径的所属项目改变 · ") + path;
      continue;
    }
    if (external && !next.isEmpty() && cf::disabledConflict(game, path)) {
      plan.errors << QCoreApplication::translate("ModUpdate", "禁用目录存在同名文件或路径异常 · ") + path;
      continue;
    }
    const auto dest = game.filePath(path);
    if (associate || !old.isEmpty()) {
      const auto &source = associate ? next : old;
      const auto expected = readDescription(source);
      if (!expected) {
        plan.errors << expected.error();
        continue;
      }
      const auto actual = fingerprint(dest, &*expected);
      if (!actual) {
        if (external)
          plan.errors << QCoreApplication::translate("ModUpdate", "固定文件缺失、禁用或与原包内容不符 · ") + path;
        else
          plan.notes << QCoreApplication::translate("ModUpdate", "保留本地修改或删除 · ") + path;
        continue;
      }
      if (associate && modJar(path) &&
          std::ranges::none_of(
              plan.records, [&](const InstalledModRecord &record) {
                return record.enabled && "mods/" + record.fileName == path &&
                       record.sourceId == cf::id &&
                       record.projectId == next["projectId"].toString() &&
                       record.releaseId == next["releaseId"].toString();
              })) {
        plan.errors << QCoreApplication::translate("ModUpdate", "未记录与原包一致的 CurseForge 模组来源 · ") + path;
        continue;
      }
      if (associate || old == next ||
          (external && old["releaseId"] == next["releaseId"])) {
        plan.guards.insert(path, *actual);
        continue;
      }
      plan.changes[path].before = *actual;
    } else if (occupied(dest)) {
      plan.errors << QCoreApplication::translate("ModUpdate", "新增路径已被本地文件占用 · ") + path;
      continue;
    }
    if (next.isEmpty())
      continue;
    if (external)
      plan.changes[path].after = now.remote.value(path);
    else {
      Payload item;
      item.file = *readDescription(next);
      item.localPath = plan.workspace->game.filePath(path);
      plan.changes[path].after = std::move(item);
    }
  }
}

SourcePlan buildPack(const Target &target, const QString &path,
                     OptionalFiles optional, bool associate,
                     const Cancellation &cancel) {
  auto plan = std::make_shared<Details>();
  plan->target = target;
  // 清单的 JAR 有真正的来源 ID，使用模组事务同步写入 mods.json。
  // Modrinth 的 Pack 事务针对未提供项目 ID 的外链，会有意清空这些字段。
  plan->kind = associate ? Details::Kind::Associate : Details::Kind::Mods;
  auto fail = [&](const QString &reason) {
    plan->errors << reason;
    return SourcePlan(plan);
  };
  if (cancelled(cancel))
    return fail(QCoreApplication::translate("ModUpdate", "已取消预览。"));
  if (auto valid = cf::captureTarget(plan->target); !valid)
    return fail(valid.error());
  if (target.versionAsInstance)
    return fail(QCoreApplication::translate("ModUpdate", "整合包更新仅支持独立实例。"));

  QJsonObject old;
  {
    auto lock = InstanceModLock::acquire(target.instance);
    if (!lock)
      return fail(lock.error());
    const auto origin = cf::origin(target);
    if (!origin)
      return fail(origin.error());
    if (associate && origin->digest)
      return fail(QCoreApplication::translate("ModUpdate", "该实例已有整合包记录，不能覆盖关联。"));
    if (!associate && origin->pack.isEmpty())
      return fail(QCoreApplication::translate("ModUpdate", "请先选择原版 CurseForge 整合包核对并关联来源。"));
    if (origin->digest)
      plan->guards.insert(manifestPath, *origin->digest);
    plan->records = target.index.records(ModScope::All);
    old = origin->pack;
  }
  const auto input = cf::readArchive(target, path, cancel);
  if (!input)
    return fail(input.error());
  plan->workspace = input->pack;
  auto record = input->pack->updateManifest;
  if (!associate && record["name"] != old["name"])
    return fail(QCoreApplication::translate("ModUpdate", "整合包名称与原记录不同，请确认来源或导入新实例。"));
  if (associate)
    plan->notes << QCoreApplication::translate("ModUpdate", "关联 CurseForge 原整合包 · ") + record["name"].toString() +
                       " · " + record["version"].toString() +
                       QCoreApplication::translate("ModUpdate", "（只写来源记录）");
  else
    plan->notes
        << QCoreApplication::translate("ModUpdate", "CurseForge 整合包 · ") + record["name"].toString() + " · " +
               old["version"].toString() + " → " + record["version"].toString()
        << QCoreApplication::translate("ModUpdate", "按本地清单固定版本。请核对来源和版本顺序，确认前不会下载文件。");
  const auto runtime = cf::dependencies(target.spec);
  QStringList versions;
  for (auto it = runtime.begin(); it != runtime.end(); ++it)
    versions << it.key() + " " + it.value().toString();
  plan->notes << QCoreApplication::translate("ModUpdate", "运行环境 · ") + versions.join(" · ")
              << QCoreApplication::translate("ModUpdate", "所选文件 SHA-512 前 12 位 · ") + input->sha512.left(12);
  if (input->jsonOnly)
    plan->notes << QCoreApplication::translate("ModUpdate", "仅核对 manifest.json，保留原有覆盖文件。");
  for (const auto &item : input->skipped)
    plan->notes << QCoreApplication::translate("ModUpdate", "跳过更新范围外的覆盖文件 · ") + item;
  const auto previous = old["files"].toObject();
  const auto selection = choose(*input, previous, *plan, associate, optional);
  if (!selection)
    return fail(selection.error());
  auto pins = cf::resolve(target, selection->refs, cancel);
  if (!pins)
    return fail(pins.error());
  checkRelations(*plan, *pins, *selection, cancel);
  const auto now = contents(*plan, *input, previous, *pins, *selection);
  if (!now)
    return fail(now.error());
  diff(*plan, previous, *now, associate, cancel);
  if (cancelled(cancel))
    return fail(QCoreApplication::translate("ModUpdate", "已取消预览。"));
  if (!plan->errors.isEmpty())
    return SourcePlanData::wrap(plan, {});
  if (!associate && plan->changes.isEmpty() &&
      old["archiveSha512"] == input->sha512)
    return fail(QCoreApplication::translate("ModUpdate", "当前已是该整合包版本。"));
  record.insert("dependencies", runtime);
  record.insert("archiveSha512", input->sha512);
  record.insert("files", now->files);
  Payload metadata;
  metadata.contents = QJsonDocument(record).toJson(QJsonDocument::Compact);
  metadata.file = fingerprint(metadata.contents);
  auto &change = plan->changes[manifestPath];
  if (!associate)
    change.before = plan->guards.value(manifestPath);
  change.after = std::move(metadata);
  return SourcePlanData::wrap(plan, std::move(*pins));
}
} // namespace

SourcePlan associateCurseForgePack(const Target &target, const QString &path,
                                   OptionalFiles optional,
                                   Cancellation cancel) {
  return buildPack(target, path, optional, true, cancel);
}

SourcePlan planCurseForgePack(const Target &target, const QString &path,
                              OptionalFiles optional, Cancellation cancel) {
  return buildPack(target, path, optional, false, cancel);
}
} // namespace ModUpdate
