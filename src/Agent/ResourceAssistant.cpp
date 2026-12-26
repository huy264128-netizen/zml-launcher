#include "Download/DownloadManager.hpp"
#include "File/ResourceZip.hpp"
#include "ModAssistant_p.hpp"
#include "ResourceAssistant_p.hpp"
#include <QJsonDocument>
#include <QRegularExpression>

namespace zml::agent::detail::resources {
namespace {
QString identity(const FileIdentity &id) {
  return QString::number(id[0]) + ':' + QString::number(id[1]) + ':' +
         QString::number(id[2]);
}

QString ref(const Folder &folder, QJsonArray parts) {
  if (!folder.valid())
    return {};
  parts.prepend(identity(*folder.id));
  return digest(QJsonDocument(parts).toJson(QJsonDocument::Compact)).left(24);
}
} // namespace

QString worldRef(const Folder &folder, const QString &world) {
  const QString relative = "saves/" + world;
  if (!ResourceZip::validName(world) || !folder.allows(relative + "/level.dat"))
    return {};
  const QDir dir(QDir(folder.path).filePath(relative));
  const auto id = directoryIdentity(QFileInfo(dir.path()).filesystemFilePath());
  const auto level =
      regularFileIdentity(QFileInfo(dir, "level.dat").filesystemFilePath());
  if (!id || !level)
    return {};
  const QFileInfo marker(dir, "level.dat");
  return ref(folder,
             {"world", world, identity(*id), identity(*level), marker.size(),
              marker.lastModified().toMSecsSinceEpoch()});
}

QString resourceRef(const Folder &folder, const InstalledResource &item) {
  if (item.cacheOnly() || !folder.valid())
    return {};
  const auto relative = QDir(folder.path).relativeFilePath(item.path);
  if (!folder.allows(relative, item.directory))
    return {};
  const auto path = QFileInfo(item.path).filesystemFilePath();
  const auto id =
      item.directory ? directoryIdentity(path) : regularFileIdentity(path);
  if (!id || (!item.directory && (!item.identity || *id != *item.identity)))
    return {};
  const auto &target = item.target;
  const auto world = target.kind == ResourceKind::DataPack
                         ? worldRef(folder, target.world)
                         : QString{};
  if (target.kind == ResourceKind::DataPack && world.isEmpty())
    return {};
  return ref(folder, {"resource", int(target.kind), world, item.name,
                      item.enabled, item.directory, identity(*id),
                      item.identity ? identity(*item.identity) : QString{},
                      item.size, item.modified, item.libraryEntry});
}

bool only(const QJsonObject &args, const QStringList &keys) {
  for (auto it = args.begin(); it != args.end(); ++it)
    if (!keys.contains(it.key()))
      return false;
  return true;
}

bool current(const Target &target, std::stop_token token) {
  return !token.stop_requested() && target.directoryId &&
         folderFor(target).valid() && ModUpdate::checkTarget(target) &&
         !token.stop_requested();
}

bool validName(const QString &name) {
  static const QRegularExpression safe(
      QStringLiteral(R"(\A[\p{L}\p{N}_\[\]-][\p{L}\p{N} ._+()\[\]-]{0,79}\z)"));
  return safe.match(name).hasMatch() && ResourceZip::validName(name) &&
         !sensitive(name);
}

Folder folderFor(const Target &target) {
  InstanceTarget instance;
  instance.directory = target.instance.absolutePath();
  instance.identity = target.directoryId;
  return Folder(instance);
}

std::optional<ResourceTarget> resolve(const Target &target,
                                      const QJsonObject &args) {
  const auto kind = args["kind"].toString();
  if (kind == "datapacks") {
    const auto key = args["worldRef"].toString();
    const auto folder = folderFor(target);
    if (key.size() != 24)
      return {};
    for (const auto &world : InstanceResources::worlds(target.instance))
      if (worldRef(folder, world) == key)
        return ResourceTarget{ResourceKind::DataPack, world};
    return {};
  }
  if (args.contains("worldRef"))
    return {};
  if (kind == "resources")
    return ResourceTarget{ResourceKind::ResourcePack, {}};
  if (kind == "shaders")
    return ResourceTarget{ResourceKind::ShaderPack, {}};
  if (kind == "worlds")
    return ResourceTarget{ResourceKind::World, {}};
  return {};
}

QList<ToolSpec> tools(Target target, const ModServices &services, Open open) {
  if (!target.directoryId || !target.index.isFor(target.instance))
    return {};
  const auto sources = mods::availableSources();
  const bool online = mods::validVersion(target.spec.minecraftVersion);
  const ToolField kind{
      "kind",
      QStringLiteral("沿用 list_resources 的类别，地图联网仅支持 curseforge"),
      ChoiceField{{"resources", "shaders", "datapacks", "worlds"}}, true};
  const ToolField source{"source",
                         QStringLiteral("默认 modrinth，须沿用查询来源"),
                         ChoiceField{sources}};
  const ToolField project{"projectId", QStringLiteral("来源项目 ID"),
                          TextField{32}};
  const ToolField release{"releaseId", QStringLiteral("精确发布 ID"),
                          TextField{32}};
  const ToolField world{
      "worldRef",
      QStringLiteral("list_resources(kind=worlds) 返回的启用世界标识"),
      TextField{24}};
  const ToolField name{"newName",
                       QStringLiteral("新实例名或新世界名，不能是路径"),
                       TextField{80}};
  const ToolField input{
      "archiveRef",
      QStringLiteral("archive_preview(action=inbox) 返回的本地归档标识"),
      TextField{24}};
  QList<ToolSpec> result;
  if (online)
    result.append(
        {"resource_catalog",
         QCoreApplication::translate("Agent", "在线查找资源"),
         QStringLiteral(
             "按当前 Minecraft 搜索公开资源。query 搜索项目，projectId 列发布，"
             "另给 releaseId 核对文件和直接依赖。地图仅支持 CurseForge。"
             "不传存档名、路径、日志或私密信息。不会下载安装。"),
         QCoreApplication::translate(
             "Agent", "按当前游戏版本查找资源包、光影或数据包，先核对依赖。"),
         {kind,
          source,
          {"query", QStringLiteral("公开资源名关键词，与 projectId 二选一"),
           TextField{48}},
          project,
          release,
          {"cursor", QStringLiteral("搜索或版本列表的 nextCursor"),
           TextField{6}},
          offsetField()},
         [target](const auto &args, auto token) {
           return catalog(target, args, token);
         }});

  result.append(
      {"archive_preview",
       QCoreApplication::translate("Agent", "预览整合包和存档范围"),
       QStringLiteral(
           "只读离线。inbox 列出用户放在本实例 zml/assistant-imports 的 ZIP 或 "
           "mrpack，可用 query 筛选。import_pack 离线检查 Modrinth 或 CurseForge "
           "整合包的新实例导入清单，不核实在线分发或兼容性。"
           "migration 预览 Modrinth 整合包迁移，必须显式指定 copySaves。"
           "import_instance 预览 ZML 或 Prism ZIP，import_world 预览世界 "
           "ZIP，只允许新名称。"
           "export_mrpack 离线核对，export_zml、export_prism "
           "不含世界，export_backup 含世界。"
           "export_world 或 world_history "
           "只检查指定世界。仅返回摘要，不导出或恢复文件。"),
       QCoreApplication::translate(
           "Agent", "预览导出整合包和备份存档的范围，告诉我哪些内容会被排除。"),
       {{"action", QStringLiteral("选择一项预览"),
         ChoiceField{{"inbox", "migration", "import_pack", "import_instance",
                      "import_world", "export_mrpack", "export_zml",
                      "export_prism", "export_backup", "export_world",
                      "world_history"}},
         true},
        input,
        name,
        world,
        {"query", QStringLiteral("仅 inbox，按归档名称筛选"), TextField{80}},
        {"copySaves", QStringLiteral("仅迁移，是否复制启用和禁用世界"),
         ChoiceField{{"yes", "no"}}},
        offsetField()},
       [target](const auto &args, auto token) {
         return preview(target, args, token);
       }});

  ToolField requiredWorld = world;
  requiredWorld.required = true;
  result.append(
      {"backup_world",
       QCoreApplication::translate("Agent", "创建单个世界快照"),
       QStringLiteral("单独调用。批准后仅创建当前实例一个启用世界的本地快照，"
                      "不包含其他世界、实例配置或截图。实例整体快照请用 "
                      "manage_instance。"),
       QCoreApplication::translate(
           "Agent", "帮我备份一个世界，先确认所选世界和本地快照范围。"),
       {requiredWorld},
       {},
       [target](const auto &args, auto token) {
         return backup(target, args, token);
       }});

  if (!open)
    return result;
  QStringList actions{"enable", "disable", "import"};
  const bool install = services.downloads && online;
  if (install)
    actions << "install";
  QList<ToolField> fields{
      {"action", QStringLiteral("单独执行一个操作"), ChoiceField{actions},
       true},
      kind,
      world,
      name,
      input,
      {"resourceRef",
       QStringLiteral("启停使用 list_resources 返回的 resourceRef"),
       TextField{24}}};
  if (install)
    fields.append(QList<ToolField>{
        source,
        project,
        release,
        {"fileRef", QStringLiteral("精确发布返回的 ZIP 标识，多个文件时必填"),
         TextField{24}}});
  result.append(
      {"manage_resource",
       QCoreApplication::translate("Agent", "安装与启停资源"),
       QStringLiteral(
           "单独调用。启停指定 resourceRef，import 使用本地 archiveRef，"
           "联网安装须给精确来源、项目和发布。数据包必须给 worldRef，"
           "安装或导入地图必须给 "
           "newName。只移动启停目录，不改游戏内选择，不删除存档。"
           "变更前须审批，涉及世界应先说明 backup_world 的范围。"),
       QCoreApplication::translate(
           "Agent", "先列出资源和世界，再确认需要安装或启停的项目。"),
       std::move(fields),
       {},
       [context = Context{std::move(target), std::move(open),
                          services.downloads, services.taskAdded,
                          services.protection}](const auto &args, auto token) {
         return manage(context, args, token);
       }});
  return result;
}
} // namespace zml::agent::detail::resources
