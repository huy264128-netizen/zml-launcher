#include "CloudStorage/InstanceSync.hpp"
#include "GameInstance/InstanceLifecycle.hpp"
#include "InstanceTools_p.hpp"
#include "ModLibrary/InstanceResources.hpp"
#include <QCoreApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <algorithm>

namespace zml::agent::detail {
namespace {
using namespace zml::lifecycle;
QString reference(const QString &local) {
  return digest(local.toUtf8()).left(20);
}
QJsonObject counts(const ChangeCounts &changes) {
  return {{"added", changes.added},
          {"removed", changes.removed},
          {"modified", changes.modified}};
}

QJsonObject resources(const Folder &folder, const ModLibrary &library,
                      const QJsonObject &args, std::stop_token token) {
  const auto kind = args["kind"].toString("pack");
  const auto offset = args["offset"].toInt();
  if ((kind == "datapacks") != args.contains("worldRef"))
    return error(QStringLiteral("只有查询数据包时需要传入 worlds 返回的 worldRef。"));
  const QDir game(folder.path);
  if (kind == "pack") {
    const QString relative = "zml/modpack.json";
    if (!folder.allows(relative))
      return error(QCoreApplication::translate("Agent", "整合包来源不可用。"));
    QFile file(game.filePath(relative));
    if (!file.exists())
      return {{"originRecorded", false}};
    if (!file.open(QIODevice::ReadOnly) || file.size() > 16 * 1024 * 1024)
      return error(QCoreApplication::translate("Agent", "无法读取整合包来源。"));
    const auto pack =
        QJsonDocument::fromJson(file.read(16 * 1024 * 1024)).object();
    const auto source = pack["source"].toString();
    if (pack["schema"].toInt() != 1 ||
        (source != "modrinth" && source != "curseforge"))
      return error(QCoreApplication::translate("Agent", "整合包信息损坏或不支持。"));
    return {{"originRecorded", true},
            {"source", source},
            {"name", publicLabel(pack["name"].toString())},
            {"version", publicLabel(pack["version"].toString())},
            {"trackedFiles", pack["files"].toObject().size()}};
  }
  ResourceTarget target;
  if (kind == "datapacks") {
    target.kind = ResourceKind::DataPack;
    for (const auto &world : InstanceResources::worlds(game)) {
      if (reference(world) == args["worldRef"].toString())
        target.world = world;
    }
    if (target.world.isEmpty())
      return error(QCoreApplication::translate("Agent", "没有匹配的世界，请刷新地图列表。"));
  } else if (kind == "shaders")
    target.kind = ResourceKind::ShaderPack;
  else if (kind == "worlds")
    target.kind = ResourceKind::World;
  const auto values = InstanceResources(game, library).list(target);
  if (!values)
    return error(QCoreApplication::translate("Agent", "无法读取资源目录。请在首页选中该实例，打开对应的资源标签检查文件。"));
  QJsonArray items;
  for (const auto &row : values->mid(offset, 16)) {
    if (token.stop_requested())
      return error(QCoreApplication::translate("Agent", "已取消查询。"));
    QJsonObject item{{"name", publicLabel(row.name)},
                     {"enabled", row.enabled},
                     {"directory", row.directory}};
    if (target.kind == ResourceKind::World) {
      item["cacheOnly"] = row.cacheOnly();
      if (row.enabled && row.directory)
        item["worldRef"] = reference(row.name);
    }
    items.append(item);
  }
  QJsonObject result{
      {"kind", kind}, {"total", values->size()}, {"items", items}};
  if (offset + items.size() < values->size())
    result["nextOffset"] = offset + items.size();
  return result;
}

QJsonObject describe(const SnapshotChange &change) {
  QJsonObject value{{"change", change.kind == ChangeKind::Added ? "added"
                               : change.kind == ChangeKind::Removed
                                   ? "removed"
                                   : "modified"}};
  switch (change.area) {
  case ChangeArea::Version:
    value["area"] = "version";
    value["field"] = publicLabel(change.key);
    value["before"] = publicLabel(change.before.toString());
    value["after"] = publicLabel(change.after.toString());
    break;
  case ChangeArea::Runtime:
    value["area"] = "runtime";
    value["field"] = change.key == "selectedJvm" ? "java"
                     : change.key == "useGraalVM" ? "useGraalVM"
                                                  : "jvmArgs";
    break;
  case ChangeArea::Mod: {
    value["area"] = "mod";
    for (const auto &pair : {qMakePair(QString("before"), change.before),
                             qMakePair(QString("after"), change.after)}) {
      const auto mod = pair.second.toObject()["mod"].toObject();
      if (!mod.isEmpty())
        value[pair.first] = QJsonObject{
            {"name", publicLabel(mod["displayName"].toString())},
            {"id", publicLabel(mod["modIds"].toArray().at(0).toString())},
            {"version", publicLabel(mod["version"].toString())},
            {"enabled", mod["enabled"].toBool()}};
    }
    break;
  }
  case ChangeArea::File:
    value["area"] = "file"; // 不返回任意文件名、原文或本机路径。
    break;
  }
  return value;
}

QJsonObject history(const QDir &game, const QJsonObject &args,
                    std::stop_token token) {
  const auto action = args["action"].toString("versions");
  const auto offset = args["offset"].toInt();
  const auto from = args["from"].toString(), to = args["to"].toString();
  const bool listing = action == "versions" || action == "snapshots";
  if ((listing && args.contains("from")) || (!listing && from.isEmpty()) ||
      (args.contains("to") && (action != "compare" || to.isEmpty())))
    return error(QStringLiteral("列出历史时不要提供标识。比较或预览须用列表中的 "
                 "from，只有比较可指定 to。"));
  const bool full = action == "snapshots" || from.startsWith('s');
  auto stored = full ? snapshots(game) : configurationVersions(game);
  if (!stored)
    return error(QCoreApplication::translate("Agent", "无法读取此实例的历史。"));
  stored->removeIf([](const auto &item) { return !item.world.isEmpty(); });
  std::ranges::sort(*stored, [](const auto &a, const auto &b) {
    return a.sequence != b.sequence ? a.sequence > b.sequence
                                    : a.created > b.created;
  });
  const auto ref = [full](const Snapshot &value) {
    return historyRef(full, value.path);
  };
  QJsonArray rows;
  if (listing) {
    for (const auto &item : stored->mid(offset, 10)) {
      const auto source = item.source == SnapshotSource::Update ? "update"
                          : item.source == SnapshotSource::Sync ? "sync"
                          : item.source == SnapshotSource::BeforeRestore
                              ? "beforeRestore"
                              : "manual";
      rows.append(
          QJsonObject{{"ref", ref(item)},
                      {"created", item.created.toUTC().toString(Qt::ISODate)},
                      {"sequence", item.sequence},
                      {"baseline", item.baseline},
                      {"source", source},
                      {"available", item.error.isEmpty()},
                      {"files", item.files},
                      {"bytes", item.bytes},
                      {"changes", counts(item.changes)}});
    }
    QJsonObject result{{"total", stored->size()}, {"items", rows}};
    if (offset + rows.size() < stored->size())
      result["nextOffset"] = offset + rows.size();
    return result;
  }
  auto find = [&](const QString &key) {
    for (const auto &item : *stored)
      if (item.error.isEmpty() && ref(item) == key)
        return item.path;
    return QString{};
  };
  const auto a = find(from), b = find(to);
  if (a.isEmpty() || (!to.isEmpty() && b.isEmpty()) || token.stop_requested())
    return error(QCoreApplication::translate("Agent", "历史标识无效、类型不同或快照已失效。"));
  if (action == "restore_preview") {
    const auto preview = previewRestore(game, a);
    if (!preview)
      return error(QCoreApplication::translate("Agent", "无法预览恢复，请检查实例占用和快照完整性。"));
    return {{"previewOnly", true},
            {"configurationOnly", preview->configurationOnly()},
            {"add", preview->added().size()},
            {"change", preview->changed().size()},
            {"remove", preview->removed().size()},
            {"bytes", preview->bytes()},
            {"nextStep",
             QCoreApplication::translate("Agent", "请在确认卡片或「首页 → 复制、备份与存档」核对将要更改的文件。仅查看预览不会还原文件。")}};
  }
  const auto diff = compareSnapshots(game, a, b);
  if (!diff)
    return error(QCoreApplication::translate("Agent", "无法比较快照，请检查类型和历史完整性。"));
  for (const auto &change : diff->entries.mid(offset, 12))
    rows.append(describe(change));
  QJsonObject out{{"from", from},
                  {"to", to.isEmpty() ? "disk" : to},
                  {"counts", counts(diff->counts)},
                  {"changes", rows}};
  if (offset + rows.size() < diff->entries.size())
    out["nextOffset"] = offset + rows.size();
  return out;
}
} // namespace

QString historyRef(bool full, const QString &path) {
  return (full ? "s" : "v") + reference(path);
}

void attachInventory(InstanceTarget &instance, const ModLibrary &library) {
  const Folder folder(instance);
  instance.resources = [folder, library](const auto &args, auto token) {
    return resources(folder, library, args, token);
  };
  instance.history = [game = QDir(folder.path)](const auto &args, auto token) {
    return history(game, args, token);
  };
  instance.sync = [folder](const auto &, auto) -> QJsonObject {
    if (!folder.allows("zml/cloud-sync.json"))
      return error(QCoreApplication::translate("Agent", "同步配置不可用。"));
    const auto binding = storage::InstanceSync::binding(QDir(folder.path));
    if (!binding)
      return error(QCoreApplication::translate("Agent", "此实例的云同步设置无效。请在「首页 → 基本设置 → 云同步」重新选择存储账号和目录。"));
    QJsonObject result{{"bound", binding->has_value()},
                       {"remoteChecked", false}};
    if (*binding) {
      result["worlds"] = (**binding).worlds;
      result["mods"] = (**binding).mods;
      result["manifest"] = (**binding).manifest;
    }
    return result;
  };
}
} // namespace zml::agent::detail
