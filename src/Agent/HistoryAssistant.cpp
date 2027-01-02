#include "../GameInstance/InstanceLifecycle_p.hpp"
#include "HistoryAssistant_p.hpp"
#include <QCoreApplication>
#include <QJsonArray>
#include <QRegularExpression>

namespace zml::agent::detail::maintenance {
namespace lc = zml::lifecycle;
namespace fs = zml::lifecycle::detail;

namespace {
// 文件差异只向模型提供类别和计数。相对路径、配置原文和启动参数留在本机。
QString group(const QString &path, bool world = false) {
  if (world || path.startsWith("saves/") ||
      path.startsWith("zml/disabled-resources/saves/"))
    return "worlds";
  if (path.startsWith("screenshots/"))
    return "screenshots";
  if (path.startsWith("mods/") || path.startsWith("zml/disabled-mods/") ||
      path == "zml/mods.json")
    return "mods";
  if (path == fs::configName || path == fs::jvmName)
    return "launch";
  if (path.startsWith("config/") || path.startsWith("defaultconfigs/") ||
      path.startsWith("kubejs/config/") || path == "options.txt" ||
      path == "optionsof.txt" || path == "optionsshaders.txt")
    return "settings";
  if (path.startsWith("scripts/") || path.startsWith("kubejs/") ||
      path.startsWith("datapacks/"))
    return "scripts";
  if (path.startsWith("resourcepacks/") || path.startsWith("shaderpacks/") ||
      path.startsWith("texturepacks/") ||
      path.startsWith("zml/disabled-resources/"))
    return "resources";
  if (path.startsWith("zml/map-archives/"))
    return "mapArchives";
  if (path == "zml/modpack.json")
    return "pack";
  return "other";
}

using Counts = QMap<QString, lc::ChangeCounts>;
void count(Counts &groups, const QString &key, lc::ChangeKind kind) {
  auto &entry = groups[key];
  switch (kind) {
  case lc::ChangeKind::Added:
    ++entry.added;
    break;
  case lc::ChangeKind::Modified:
    ++entry.modified;
    break;
  case lc::ChangeKind::Removed:
    ++entry.removed;
    break;
  }
}

QJsonObject breakdown(const Counts &groups) {
  QJsonObject result;
  for (auto it = groups.cbegin(); it != groups.cend(); ++it)
    result[it.key()] = QJsonObject{{"added", it->added},
                                   {"modified", it->modified},
                                   {"removed", it->removed}};
  return result;
}

QJsonObject versions(const QJsonObject &spec) {
  QJsonObject result;
  for (auto it = spec.constBegin(); it != spec.constEnd(); ++it)
    if (it.value().isString())
      result[publicLabel(it.key())] = publicLabel(it.value().toString());
  return result;
}

QJsonObject unavailable() {
  return error(QCoreApplication::translate(
      "Agent",
      "无法核对历史范围。请检查实例占用、快照完整性和目标名称，再重新预览。"));
}

QString scopeOf(const lc::RestorePreview &preview) {
  if (!preview.world().isEmpty())
    return "oneWorld";
  return preview.configurationOnly() ? "configuration" : "instance";
}
} // namespace

static bool safeMetadata(const QString &path) {
  const QFileInfo metadata(path);
  return metadata.isFile() && !fs::link(metadata) &&
         metadata.absoluteFilePath() == metadata.canonicalFilePath() &&
         hardLinkCount(metadata.filesystemFilePath()) == 1u;
}

bool Metadata::valid() const {
  return safeMetadata(path) &&
         regularFileIdentity(QFileInfo(path).filesystemFilePath()) == identity;
}

bool safeBindingFile(const QDir &game, bool required) {
  const QFileInfo parent(game, "zml");
  if (fs::link(parent) || (parent.exists() && !parent.isDir()))
    return false;
  const QFileInfo file(game, "zml/cloud-sync.json");
  if (fs::link(file))
    return false;
  if (!file.exists())
    return !required;
  return safeMetadata(file.absoluteFilePath());
}

QString worldRef(const QString &path) {
  // 08 的 backup_world 与 archive_preview(world_history) 已采用此标识。
  return "w" + digest(path.toUtf8()).left(23);
}

QJsonObject describeFile(const lc::SnapshotChange &entry, bool world) {
  QJsonObject result{{"area", "file"}, {"group", group(entry.key, world)}};
  if (!entry.lines.isEmpty()) {
    qsizetype added = 0, removed = 0;
    for (const auto &line : entry.lines) {
      added += line.kind == lc::ChangeKind::Added;
      removed += line.kind == lc::ChangeKind::Removed;
    }
    result["addedLines"] = added;
    result["removedLines"] = removed;
  }
  return result;
}

QJsonObject explain(const lc::SnapshotDiff &diff, bool world,
                    std::stop_token token) {
  Counts groups;
  bool game = false, loader = false;
  for (const auto &entry : diff.entries) {
    if (token.stop_requested())
      return unavailable();
    switch (entry.area) {
    case lc::ChangeArea::Version:
      game |= entry.key == "minecraftVersion";
      loader |= entry.key != "minecraftVersion";
      count(groups, "version", entry.kind);
      break;
    case lc::ChangeArea::Runtime:
      count(groups, "runtime", entry.kind);
      break;
    case lc::ChangeArea::Mod:
      count(groups, "mods", entry.kind);
      break;
    case lc::ChangeArea::File:
      count(groups, group(entry.key, world), entry.kind);
      break;
    }
  }
  QJsonArray notes;
  if (game || loader)
    notes.append(QCoreApplication::translate(
        "Agent", "版本或加载器要求发生变化。需另行校验依赖，不能据此确定模组或"
                 "世界兼容。"));
  if (groups.contains("runtime"))
    notes.append(QCoreApplication::translate(
        "Agent",
        "Java 选择、原生镜像开关或 JVM 参数发生变化，可能影响下次启动。"));
  if (groups.contains("mods"))
    notes.append(QCoreApplication::translate(
        "Agent", "模组启停或移动可能同时计作移除和新增。请结合模组 "
                 "ID、版本和启用状态判断。"));
  if (groups.contains("worlds"))
    notes.append(QCoreApplication::translate(
        "Agent", "世界文件发生变化。文件差异无法判定哪个进度更新，也不代表能安"
                 "全合并。"));
  if (groups.contains("scripts"))
    notes.append(QCoreApplication::translate(
        "Agent", "脚本或数据包发生变化，运行游戏时可能执行其中的内容。"));
  if (groups.isEmpty())
    notes.append(
        QCoreApplication::translate("Agent", "比较范围内没有发现差异。"));
  return {{"byGroup", breakdown(groups)},  {"minecraftChanged", game},
          {"loaderChanged", loader},       {"notes", notes},
          {"direction", "from_to_target"}, {"total", diff.entries.size()}};
}

std::expected<Restore, QJsonObject> restore(const QDir &game,
                                            const QJsonObject &args,
                                            std::stop_token token,
                                            lc::Reservation reservation) {
  const auto ref = args.value("from").toString();
  const auto world = ref.startsWith('w');
  const auto full = ref.startsWith('s');
  const bool rename = args.contains("newName");
  if (token.stop_requested() || (rename && !world) ||
      args.size() != (rename ? 3 : 2) ||
      (!world && !full && !ref.startsWith('v')) ||
      ref.size() != (world ? 24 : 21))
    return Problem(unavailable());

  // 没有任意路径入口。即使名称相似，也只由当前实例的有效清单反查。
  const auto history =
      world || full ? lc::snapshots(game) : lc::configurationVersions(game);
  if (!history)
    return Problem(unavailable());
  for (const auto &item : *history) {
    if (token.stop_requested())
      break;
    if (!item.error.isEmpty() || world != !item.world.isEmpty() ||
        (world ? worldRef(item.path) : historyRef(full, item.path)) != ref)
      continue;
    const QFileInfo source(item.path);
    const QFileInfo metadata(QDir(item.path), fs::manifestName);
    if (!source.isDir() || fs::link(source) ||
        !safeMetadata(metadata.absoluteFilePath()))
      break;
    const auto identity = regularFileIdentity(metadata.filesystemFilePath());
    if (!identity)
      break;
    const Metadata approved{metadata.absoluteFilePath(), *identity};
    const auto target = rename ? args["newName"].toString() : item.world;
    static const QRegularExpression name(QStringLiteral(
        R"(\A[\p{L}\p{N}_\[\]-][\p{L}\p{N} ._+()\[\]-]{0,79}\z)"));
    if (world &&
        (!fs::safeName(item.world) || sensitive(item.world) ||
         (rename && (!name.match(target).hasMatch() || sensitive(target)))))
      break;

    auto preview =
        world ? lc::previewWorldRestore(game, target, item.path, reservation)
              : lc::previewRestore(game, item.path, reservation);
    if (!preview || token.stop_requested() || !approved.valid() ||
        preview->instance() != game.dirName() || preview->world() != target ||
        preview->configurationOnly() != ref.startsWith('v') ||
        (!world && preview->createsTarget()) ||
        (rename && !preview->createsTarget()))
      break;
    return Restore{std::move(*preview), item.created, item.world, approved};
  }
  return Problem(unavailable());
}

QJsonObject impact(const lc::RestorePreview &preview) {
  const bool world = !preview.world().isEmpty();
  Counts changes;
  const auto add = preview.added(), replace = preview.changed(),
             remove = preview.removed();
  for (const auto &path : add)
    count(changes, group(path, world), lc::ChangeKind::Added);
  for (const auto &path : replace)
    count(changes, group(path, world), lc::ChangeKind::Modified);
  for (const auto &path : remove)
    count(changes, group(path, world), lc::ChangeKind::Removed);
  const bool changed = !changes.isEmpty();
  QJsonObject out{
      {"scope", scopeOf(preview)},
      {"createsTarget", preview.createsTarget()},
      {"configurationOnly", preview.configurationOnly()},
      {"add", add.size()},
      {"change", replace.size()},
      {"remove", remove.size()},
      {"bytes", preview.bytes()},
      {"byGroup", breakdown(changes)},
      {"wouldChange", changed},
      {"savesCurrentFirst", changed && !preview.createsTarget()},
      {"otherWorldsPreserved", world || preview.configurationOnly()},
      {"syncBindingPreserved", true},
      {"selectIndividualFiles", false}};
  if (!world)
    out["targetVersions"] = versions(preview.versions());
  return out;
}

QString restoreDetails(const Restore &restore, const QString &ref) {
  const auto &p = restore.plan;
  auto text =
      QCoreApplication::translate(
          "Agent", "恢复来源　%1　%2\n新增 %3，替换 %4，移除 %5。")
          .arg(restore.created.toLocalTime().toString("yyyy-MM-dd HH:mm:ss"),
               ref)
          .arg(p.added().size())
          .arg(p.changed().size())
          .arg(p.removed().size());
  if (!p.world().isEmpty()) {
    text +=
        QCoreApplication::translate(
            "Agent",
            "\n仅恢复世界「%1」到「%"
            "2」，包含该世界的数据包。保留其他世界、实例配置和地图安装包缓存。"
            "同名不代表同一世界，请核对来源和时间。")
            .arg(restore.sourceWorld, p.world());
    text += p.createsTarget()
                ? QCoreApplication::translate(
                      "Agent", "\n将新建世界目录，保留现有存档。")
                : QCoreApplication::translate(
                      "Agent",
                      "\n将覆盖同名世界，恢复前会自动保存该世界的当前快照。");
  } else {
    text += p.configurationOnly()
                ? QCoreApplication::translate(
                      "Agent", "\n仅回滚配置修订版。保留当前世界与截图。")
                : QCoreApplication::translate(
                      "Agent",
                      "\n会替换或移除当前世界、截图及其他纳入快照的文件。");
    const auto version = p.versions();
    if (!version.isEmpty()) {
      QStringList list;
      for (auto it = version.constBegin(); it != version.constEnd(); ++it)
        list << it.key() + " " + (it.key() == "mmcPatchHash" ? it.value().toString().left(12) : it.value().toString());
      text += QCoreApplication::translate("Agent", "\n目标版本　%1")
                  .arg(list.join(" · "));
    }
    text += QCoreApplication::translate(
        "Agent",
        "\n恢复前会自动保存当前状态。可能还原模组、脚本、Java 和 JVM 设置，"
        "不安装依赖，不修改云同步绑定。");
  }
  return text +
         QCoreApplication::translate(
             "Agent",
             "\n请只恢复可信快照。可在「首页 → 复制、备份与存档」核对历史。");
}

struct Backup {
  fs::Tree tree;
  QJsonObject report;
};

std::expected<BackupPtr, QJsonObject>
prepareBackup(const QDir &game, bool full, std::stop_token token,
              lc::Reservation reservation) {
  if (token.stop_requested())
    return Problem(unavailable());
  auto checked = fs::run([&] {
    const auto lock = fs::reserve(game, reservation);
    return fs::capture(fs::locate(game), {}, false,
                       full ? fs::fullKind : fs::versionKind);
  });
  if (!checked || token.stop_requested())
    return Problem(unavailable());
  QJsonObject categories;
  for (auto it = checked->files.cbegin(); it != checked->files.cend(); ++it) {
    const auto key = group(it.key());
    categories[key] = categories.value(key).toInteger() + 1;
  }
  QJsonObject report{{"scope", full ? "instance" : "configuration"},
                     {"files", checked->files.size()},
                     {"bytes", checked->bytes},
                     {"filesByGroup", categories},
                     {"versions", versions(checked->versions)},
                     {"hasExclusions", checked->excluded},
                     {"includesRuntime", true},
                     {"includesWorlds", full},
                     {"includesScreenshots", full},
                     {"includesSyncBinding", false},
                     {"uploaded", false}};
  return std::make_shared<Backup>(std::move(*checked), std::move(report));
}

QJsonObject summary(const BackupPtr &backup) { return backup->report; }

QString backupDetails(const BackupPtr &backup) {
  return QCoreApplication::translate(
             "Agent",
             "\n本次纳入 %1 个数据文件，共 %2 字节，另含版本和运行设置。"
             "实际新增占用取决于已有快照内容。")
      .arg(backup->tree.files.size())
      .arg(backup->tree.bytes);
}

QJsonObject save(const QDir &game, const BackupPtr &backup,
                 const lc::Reservation &lock, std::stop_token token) {
  const auto &tree = backup->tree;
  const bool full = tree.kind == fs::fullKind;
  // 持有与 createSnapshot / createConfigurationVersion
  // 相同的锁后再核对审批范围。
  // 交给原有发布器的是批准时的树。发布器在提交前还会复核磁盘并校验共享对象。
  const auto path = fs::run([&] {
    const auto held = fs::reserve(game, lock);
    const auto location = fs::locate(game);
    const auto publishing = fs::publicationLock(location);
    const auto now = fs::capture(location, {}, false, tree.kind);
    fs::require(!token.stop_requested() && tree.matches(now) &&
                    tree.excluded == now.excluded,
                {});
    const auto label =
        full ? QCoreApplication::translate("Agent", "助手 · 实例快照")
             : QCoreApplication::translate("Agent", "助手 · 配置修订版");
    return fs::saveSnapshot(location, tree, label, lc::SnapshotSource::Manual);
  });
  if (!path)
    return {{"status", token.stop_requested() ? "canceled" : "failed"},
            {"changed", false},
            {"error", QCoreApplication::translate(
                          "Agent", "未能按预览保存历史。请检查文件变化、实例占"
                                   "用和磁盘空间，再重新预览。")}};
  auto result = summary(backup);
  result["status"] = "applied";
  result["changed"] = true;
  result["kind"] = "instance";
  result["action"] = full ? "snapshot" : "configuration";
  result["ref"] = historyRef(full, *path);
  return result;
}
} // namespace zml::agent::detail::maintenance
