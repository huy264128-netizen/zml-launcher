#include "../GameInstance/InstanceLifecycle_p.hpp"
#include "../PackMigration/Migration_p.hpp"
#include "File/ResourceZip.hpp"
#include "InstallVersion/PackExport.hpp"
#include "InstallVersion/PackImport.hpp"
#include "ModAssistant_p.hpp"
#include "PackMigration/PackMigration.hpp"
#include "ResourceAssistant_p.hpp"
#include <QDirListing>
#include <QtConcurrentRun>
#include <algorithm>

namespace zml::agent::detail::resources {
namespace {
namespace lc = zml::lifecycle;
namespace fs = lc::detail;
const QString inbox = QStringLiteral("zml/assistant-imports");

QJsonObject unavailable() {
  return error(QCoreApplication::translate(
      "Agent",
      "无法核对来源、版本或存档。请检查文件、实例占用和新名称后重新预览。"));
}

std::optional<QList<Archive>> files(const Target &target) {
  const auto folder = folderFor(target);
  if (!folder.allows(inbox, true))
    return {};
  const QDir dir(target.instance.filePath(inbox));
  QList<Archive> found;
  if (!dir.exists())
    return found;
  if (!dir.isReadable())
    return {};
  int count = 0;
  for (const auto &entry : QDirListing(dir.path())) {
    if (++count > 512)
      return {};
    const auto file = entry.fileInfo();
    const auto name = file.fileName();
    if (!file.isFile() || file.isSymLink() || file.isJunction() ||
        !ResourceZip::validName(name) || !mods::singleLine(name) ||
        sensitive(name) ||
        (!name.endsWith(".zip", Qt::CaseInsensitive) &&
         !name.endsWith(".mrpack", Qt::CaseInsensitive)) ||
        !folder.allows(inbox + "/" + name) || file.size() <= 0 ||
        file.size() > fs::maxBytes ||
        hardLinkCount(file.filesystemFilePath()) != 1u)
      continue;
    const auto id = regularFileIdentity(file.filesystemFilePath());
    if (!id)
      continue;
    const QJsonArray stamp{target.instance.absolutePath(),
                           QString::number((*folder.id)[0]),
                           QString::number((*folder.id)[1]),
                           QString::number((*folder.id)[2]),
                           name,
                           file.size(),
                           file.lastModified().toMSecsSinceEpoch(),
                           QString::number((*id)[0]),
                           QString::number((*id)[1]),
                           QString::number((*id)[2])};
    found.append(
        {digest(QJsonDocument(stamp).toJson(QJsonDocument::Compact)).left(24),
         file.absoluteFilePath(), file.size()});
  }
  std::ranges::sort(found, {}, &Archive::path);
  return found;
}

QString snapshotRef(const QString &path) {
  return "w" + digest(path.toUtf8()).left(23);
}

QString worldName(const Target &target, const QJsonObject &args) {
  const auto row =
      resolve(target, {{"kind", "datapacks"}, {"worldRef", args["worldRef"]}});
  if (!row || !mods::singleLine(row->world) || sensitive(row->world))
    return {};
  return row->world;
}

QJsonObject safeVersions(const QJsonObject &input) {
  QJsonObject out;
  for (auto it = input.begin(); it != input.end(); ++it)
    if (mods::validVersion(it.key()) &&
        mods::validVersion(it.value().toString()))
      out.insert(it.key(), it.value());
  return out;
}

QJsonObject scope(bool worlds, bool disabled, bool screenshots,
                  bool gameOptions) {
  return {{"enabledWorlds", worlds},    {"disabledWorlds", disabled},
          {"screenshots", screenshots}, {"gameOptions", gameOptions},
          {"accounts", false},          {"cloudBinding", false},
          {"jvmSettings", false},       {"encrypted", false}};
}

// 和生命周期写出使用相同的扫描与隐私过滤。统计的只是用户数据，不含新生成的清单。
QJsonObject exportSummary(const Target &target, const QString &action,
                          const QString &world) {
  const auto lock = InstanceModLock::acquire(target.instance);
  if (!lock)
    return unavailable();
  const bool all = action == "export_backup", prism = action == "export_prism";
  const auto payload = fs::run([&] {
    const auto tree = fs::capture(fs::locate(target.instance), world,
                                  !all && world.isEmpty());
    if (prism)
      (void)fs::prismManifest(tree.versions);
    fs::Tree data;
    for (auto it = tree.files.cbegin(); it != tree.files.cend(); ++it) {
      auto path = it.key();
      if (world.isEmpty() && fs::localMetadata(path))
        continue;
      if (prism && path.startsWith("zml/")) {
        if (path.section('/', 0, -2) != "zml/disabled-mods" ||
            !path.endsWith(".jar", Qt::CaseInsensitive))
          continue;
        path = "mods/" + path.section('/', -1) + ".disabled";
      }
      data.add(path, it.value());
    }
    auto out = scope(all, all, all, all);
    out["singleWorld"] = !world.isEmpty();
    out["files"] = data.files.size();
    out["bytes"] = data.bytes;
    out["hasExclusions"] = tree.excluded;
    out["disabledResources"] = !prism && world.isEmpty();
    out["localMapArchives"] = false;
    out["versions"] = safeVersions(tree.versions);
    return out;
  });
  return payload ? *payload : unavailable();
}

QJsonObject migration(const Target &target, const Archive &file,
                      const QString &name, bool copySaves,
                      std::stop_token token) {
  mods::Cancel cancel(token);
  const auto plan = PackMigration::planModrinth(
      {target.root, target.instance, target.spec, name, copySaves}, file.path,
      cancel.flag);
  if (!plan)
    return unavailable();
  const auto view = PackMigration::preview(*plan);
  QJsonArray dependencies;
  for (const auto &dep : view.dependencies)
    dependencies.append(QJsonObject{{"component", publicLabel(dep.item)},
                                    {"from", publicLabel(dep.before)},
                                    {"to", publicLabel(dep.after)}});
  QJsonObject changes;
  for (const auto &change : view.files) {
    using enum PackMigration::Kind;
    const QString key = change.kind == Added      ? "added"
                        : change.kind == Removed  ? "removed"
                        : change.kind == Replaced ? "replaced"
                        : change.kind == Kept     ? "kept"
                                                  : "omitted";
    changes[key] = changes.value(key).toInt() + 1;
  }
  return {{"source", view.source},
          {"pack", publicLabel(view.packName)},
          {"newInstance", name},
          {"originalUnchanged", true},
          {"dependencies", dependencies},
          {"changesInCopy", changes},
          {"versionChanged", view.request.current.minecraftVersion !=
                                 view.target.minecraftVersion},
          {"wouldCopySaves", copySaves},
          {"includesDisabledWorlds", copySaves},
          {"saveFiles", view.saveFiles},
          {"copyBytes", view.copyBytes},
          {"packDownloadBytes", view.downloadBytes},
          {"screenshots", true},
          {"warnings", view.warnings.size()},
          {"blockers", view.blockers.size()},
          {"executable", PackMigration::executable(*plan)},
          {"createsSaveBackup", false},
          {"worldCompatibilityVerified", false}};
}

// 与安装界面共用解析器，只展开到临时工作区。这里不调用 prepare、linkFiles、
// 来源 API 或安装任务，CurseForge 的分发状态必须留到实际安装时核实。
QJsonObject inspectPack(const Target &target, const Archive &file,
                        const QString &name, std::stop_token token) {
  auto lock = InstanceModLock::acquire(target.instance);
  if (!lock || !fs::run([&] { fs::newLocation(target.root, name); }))
    return unavailable();
  const auto opened = PackImport::open(file.path, QDir::temp());
  if (!opened || !opened->pack || token.stop_requested())
    return unavailable();
  const auto &pack = *opened->pack;
  const auto versions = PackMigration::config(pack.spec);
  if (safeVersions(versions) != versions ||
      !mods::validVersion(pack.spec.minecraftVersion))
    return unavailable();
  int overrides = 0, saves = 0, jars = 0;
  qint64 bytes = 0;
  const auto count = [&](const QString &path) {
    if (path.startsWith("saves/", Qt::CaseInsensitive))
      ++saves;
    if (path.endsWith(".jar", Qt::CaseInsensitive))
      ++jars;
  };
  using Flag = QDirListing::IteratorFlag;
  for (const auto &entry :
       QDirListing(pack.game.path(), Flag::Recursive | Flag::IncludeHidden)) {
    const auto info = entry.fileInfo();
    if (token.stop_requested() || fs::link(info))
      return unavailable();
    if (info.isDir())
      continue;
    if (!info.isFile() || ++overrides > fs::maxEntries ||
        info.size() > fs::maxBytes - bytes)
      return unavailable();
    bytes += info.size();
    count(pack.game.relativeFilePath(info.absoluteFilePath()));
  }
  qint64 downloads = 0;
  for (const auto &part : pack.files) {
    if (token.stop_requested() || part.size < 0 ||
        part.size > fs::maxBytes - downloads)
      return unavailable();
    downloads += part.size;
    count(pack.game.relativeFilePath(part.path));
  }
  QJsonObject result{
      {"source", opened->isCurseForge() ? "curseforge" : "modrinth"},
      {"pack", publicLabel(pack.name)},
      {"release", publicLabel(pack.updateManifest["version"].toString())},
      {"versions", versions},
      {"versionChanged",
       pack.spec.minecraftVersion != target.spec.minecraftVersion},
      {"newInstance", name},
      {"originalUnchanged", true},
      {"wouldCopySaves", false},
      {"createsSaveBackup", false},
      {"packSaveFiles", saves},
      {"packJarFiles", jars},
      {"overrideFiles", overrides},
      {"overrideBytes", bytes},
      {"distributionVerified", false},
      {"compatibilityVerified", false},
      {"manifestOnly", true}};
  if (opened->isCurseForge()) {
    result["optionalFiles"] = opened->optionalCount();
    result["requiredLookups"] = opened->needsApi(false);
    result["unresolvedFiles"] = opened->needsApi(true);
  } else {
    result["declaredDownloads"] = pack.files.size();
    result["declaredBytes"] = downloads;
  }
  return result;
}

QJsonObject describeImport(const Target &target, const Archive &file,
                           const QString &name, bool world) {
  auto lock = InstanceModLock::acquire(target.instance);
  if (!lock)
    return unavailable();
  if (world && !fs::run([&] {
        fs::verifyWorldName(fs::locate(target.instance), name, false);
      }))
    return unavailable();
  const auto change =
      world ? lc::previewWorldRestore(target.instance, name, file.path, *lock)
            : lc::previewImport(target.root, file.path, name);
  if (!change || !change->createsTarget() || !change->removed().isEmpty() ||
      !change->changed().isEmpty())
    return unavailable();
  int saves = 0, disabled = 0, screenshots = 0;
  const auto additions = change->added();
  for (const auto &path : additions) {
    if (world || path.startsWith("saves/"))
      ++saves;
    else if (path.startsWith("zml/disabled-resources/saves/"))
      ++disabled;
    else if (path.startsWith("screenshots/"))
      ++screenshots;
  }
  // 新实例的运行配置由生命周期服务生成，不是归档内的用户文件。
  const bool generatesConfig = !world && additions.contains(fs::configName);
  return {{"format", change->format()},
          {"versions", safeVersions(change->versions())},
          {"newName", name},
          {"createsTarget", true},
          {"added", additions.size()},
          {"files", additions.size() - int(generatesConfig)},
          {"generatesInstanceConfig", generatesConfig},
          {"removed", 0},
          {"replaced", 0},
          {"bytes", change->bytes()},
          {"saveFiles", saves},
          {"disabledSaveFiles", disabled},
          {"screenshots", screenshots},
          {"worldCompatibilityVerified", false}};
}
} // namespace

std::optional<Archive> archive(const Target &target, const QString &ref) {
  if (ref.size() != 24)
    return {};
  const auto inputs = files(target);
  if (!inputs)
    return {};
  std::optional<Archive> match;
  for (const auto &entry : *inputs) {
    if (entry.ref != ref)
      continue;
    if (match)
      return {};
    match = entry;
  }
  return match;
}

QJsonObject preview(const Target &target, const QJsonObject &args,
                    std::stop_token token) {
  if (!current(target, token))
    return unavailable();
  const auto action = args["action"].toString();
  const int offset = args["offset"].toInt();
  QJsonObject out;
  if (action == "inbox" && only(args, {"action", "query", "offset"})) {
    const auto query = args["query"].toString().trimmed();
    const auto inputs = files(target);
    if (!inputs)
      return unavailable();
    mods::Page page{offset, 16};
    for (const auto &entry : *inputs) {
      const auto name = publicLabel(QFileInfo(entry.path).fileName());
      if (!name.contains(query, Qt::CaseInsensitive))
        continue;
      page.add(
          {{"name", name}, {"archiveRef", entry.ref}, {"bytes", entry.bytes}});
    }
    out = page.finish({});
  } else if (action == "world_history" &&
             only(args, {"action", "worldRef", "offset"})) {
    const auto world = worldName(target, args);
    if (world.isEmpty())
      return unavailable();
    const auto history = lc::snapshots(target.instance);
    if (!history)
      return unavailable();
    mods::Page page{offset, 12};
    for (const auto &entry : *history)
      if (entry.world == world && entry.error.isEmpty())
        page.add({{"ref", snapshotRef(entry.path)},
                  {"files", entry.files},
                  {"bytes", entry.bytes},
                  {"created", entry.created.toUTC().toString(Qt::ISODate)}});
    out =
        page.finish({{"scope", "oneWorld"}, {"matchBy", "worldDirectoryName"}});
  } else if (action == "export_mrpack" && args.size() == 1) {
    const auto plan = PackExport::preview(target.instance,
                                          PackExport::Lookup::Offline, token);
    if (!plan)
      return unavailable();
    out = scope(false, false, false, false);
    out["dependencies"] = safeVersions(plan->dependencies());
    out["verifiedDownloads"] = plan->files().size();
    out["unresolved"] = plan->unresolved().size();
    out["excluded"] = plan->excluded().size();
    out["optionalConfigurations"] = plan->candidates().size();
    out["selectedConfigurations"] = 0;
    out["includesModBinaries"] = false;
    out["distributionVerified"] = false;
  } else if (action == "export_world" && only(args, {"action", "worldRef"})) {
    const auto world = worldName(target, args);
    if (world.isEmpty())
      return unavailable();
    out = exportSummary(target, action, world);
  } else if ((action == "export_zml" || action == "export_prism" ||
              action == "export_backup") &&
             args.size() == 1) {
    out = exportSummary(target, action, {});
  } else if (action == "migration" || action == "import_pack" ||
             action == "import_instance" || action == "import_world") {
    const auto name = args["newName"].toString();
    if (!only(args, {"action", "newName", "archiveRef", "copySaves"}) ||
        !validName(name) ||
        args.contains("copySaves") != (action == "migration"))
      return error(QCoreApplication::translate(
          "Agent",
          "请使用 archiveRef 和新名称。仅 migration 需要 copySaves。"));
    const auto file = archive(target, args["archiveRef"].toString());
    if (!file)
      return unavailable();
    if (action == "migration")
      out = migration(target, *file, name, args["copySaves"] == "yes", token);
    else if (action == "import_pack")
      out = inspectPack(target, *file, name, token);
    else if (file->path.endsWith(".zip", Qt::CaseInsensitive))
      out = describeImport(target, *file, name, action == "import_world");
    else
      return unavailable();
    if (!archive(target, file->ref))
      return unavailable();
  } else {
    return error(QCoreApplication::translate(
        "Agent", "请只提供该预览所需的参数，不要传入路径。"));
  }
  if (!current(target, token))
    return unavailable();
  if (out.contains("error"))
    return out;
  out["action"] = action;
  out["previewOnly"] = true;
  out["online"] = false;
  out["changed"] = false;
  return out;
}

Review backup(const Target &target, const QJsonObject &args,
              std::stop_token token) {
  if (!current(target, token))
    return std::unexpected(unavailable());
  const auto lock = InstanceModLock::acquire(target.instance);
  if (!lock)
    return std::unexpected(unavailable());
  const auto world = worldName(target, args);
  if (world.isEmpty())
    return std::unexpected(unavailable());
  const auto tree =
      fs::run([&] { return fs::capture(fs::locate(target.instance), world); });
  if (!tree || !current(target, token))
    return std::unexpected(unavailable());
  auto details =
      QCoreApplication::translate(
          "Agent",
          "世界　%1\n仅保存此世界的 %2 个文件，共 %3 字节，含该世界的数据包。\n"
          "不含其他世界、截图、实例设置、地图安装包缓存或账号。\n"
          "快照保存在本机，未加密，不上传、不移出或覆盖存档。")
          .arg(world, QString::number(tree->files.size()),
               QString::number(tree->bytes));
  if (tree->excluded)
    details += QCoreApplication::translate(
        "Agent", "\n已略过部分不在备份范围内的文件。");
  return ToolReview{
      QCoreApplication::translate("Agent", "创建单个世界快照"), details,
      QCoreApplication::translate("Agent", "确认备份此世界"),
      [target, args, world, before = *tree](
          QObject *owner, std::stop_token token, ToolCompletion done) {
        (void)QtConcurrent::run([target, args, world, before,
                                 token]() -> QJsonObject {
          auto failed = unavailable();
          failed["status"] = "failed";
          if (!current(target, token))
            return failed;
          auto held = InstanceModLock::acquire(target.instance);
          if (!held || worldName(target, args) != world)
            return failed;
          const auto after = fs::run(
              [&] { return fs::capture(fs::locate(target.instance), world); });
          if (!after || !before.matches(*after) ||
              before.excluded != after->excluded || !current(target, token) ||
              worldName(target, args) != world)
            return failed;
          const auto saved = lc::createWorldSnapshot(
              target.instance, world,
              QCoreApplication::translate("Agent", "助手 · 世界快照"), *held);
          if (!saved)
            return failed;
          return {{"status", "applied"},
                  {"action", "backup"},
                  {"kind", "worldSnapshot"},
                  {"worldRef", args["worldRef"]},
                  {"ref", snapshotRef(*saved)},
                  {"scope", "oneWorld"},
                  {"files", before.files.size()},
                  {"bytes", before.bytes},
                  {"hasExclusions", before.excluded},
                  {"changed", true},
                  {"worldChanged", false}};
        }).then(owner, std::move(done));
      }};
}
} // namespace zml::agent::detail::resources
