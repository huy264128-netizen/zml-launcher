#include "ModAssistant_p.hpp"
#include "ModSource/CurseForgeSource.hpp"

#include <QDateTime>
#include <QRegularExpression>

namespace zml::agent::detail::mods {
bool singleLine(const QString &value) {
  static const QRegularExpression control(
      QStringLiteral(R"([\p{Cc}\p{Cf}\x{2028}\x{2029}])"));
  return value.size() <= 256 && !value.contains(control);
}

bool validId(const QString &source, const QString &value) {
  if (source == "curseforge") {
    const auto id = value.toInt();
    return id > 0 && QString::number(id) == value;
  }
  static const QRegularExpression pattern(R"(\A[A-Za-z0-9_-]{1,32}\z)");
  return source == "modrinth" && pattern.match(value).hasMatch() &&
         !sensitive(value);
}

bool validVersion(const QString &value) {
  static const QRegularExpression pattern(
      R"(\A[A-Za-z0-9][A-Za-z0-9._+-]{0,63}\z)");
  return pattern.match(value).hasMatch() && !sensitive(value);
}

QString channelName(ModRelease::Channel channel) {
  using enum ModRelease::Channel;
  return channel == Stable  ? "stable"
         : channel == Beta  ? "beta"
         : channel == Alpha ? "alpha"
                            : "unknown";
}
QString relationName(ModDependency::Kind kind) {
  using enum ModDependency::Kind;
  return kind == Required       ? "required"
         : kind == Optional     ? "optional"
         : kind == Embedded     ? "embedded"
         : kind == Incompatible ? "incompatible"
                                : "unknown";
}

bool indexMatches(const Target &target,
                  const QList<InstalledModRecord> &records) {
  if (!ModUpdate::checkTarget(target) || !target.index.error().isEmpty() ||
      records != target.index.records(ModScope::All))
    return false;
  for (bool enabled : {true, false}) {
    const auto dir = instanceModDirectory(target.instance, enabled);
    QMap<QString, const InstalledModRecord *> expected;
    for (const auto &record : records)
      if (record.enabled == enabled)
        expected.insert(record.fileName, &record);
    for (const auto &entry :
         dir.entryInfoList(QDir::Files | QDir::Hidden | QDir::System |
                           QDir::NoDotAndDotDot)) {
      if (!entry.fileName().endsWith(".jar", Qt::CaseInsensitive))
        continue;
      const auto *record = expected.take(entry.fileName());
      if (!record || !record->identity || entry.isSymLink() ||
          entry.isJunction() || !entry.isFile() ||
          entry.size() != record->fileSize ||
          entry.lastModified().toMSecsSinceEpoch() != record->lastModifiedMs ||
          regularFileIdentity(entry.filesystemFilePath()) != *record->identity)
        return false;
    }
    if (!expected.isEmpty())
      return false;
  }
  return true;
}

QStringList availableSources() {
  QStringList sources{"modrinth"};
  if (CurseForgeSource::available())
    sources << "curseforge";
  return sources;
}

QList<ToolSpec> attach(InstanceTarget &instance, Target target,
                       const ModServices &services, Planner plan,
                       CheckJars check) {
  QList<ToolSpec> tools;
  QStringList actions{"dependents", "enable", "disable", "uninstall",
                      "undo_preview"};
  if (check)
    actions << "compatibility";
  tools.append(
      {"mod_impact",
       QCoreApplication::translate("Agent", "检查模组依赖和影响"),
       QStringLiteral("只读。用唯一 modId 查 dependents 直接依赖方，或模拟 "
                      "enable、disable、uninstall，"
                      "核对反向依赖、间接影响、未确认和既有问题。undo_preview "
                      "核对上次纯模组事务。"
                      "支持 compatibility "
                      "时按目标环境核对当前启用项的顶层清单，不执行迁移。"),
       QCoreApplication::translate(
           "Agent", "禁用这个模组会影响哪些模组？请先列出直接和间接依赖。"),
       {{"action", QStringLiteral("本地模拟操作"), ChoiceField{actions}, true},
        {"modId", QStringLiteral("启停或卸载时使用准确模组 ID"), TextField{96}},
        {"minecraft", QStringLiteral("仅兼容性检查，默认当前版本"),
         TextField{64}},
        {"loader", QStringLiteral("与 loaderVersion 同时给出，默认当前加载器"),
         ChoiceField{{"fabric", "quilt", "forge", "neoforge"}}},
        {"loaderVersion", QStringLiteral("目标加载器版本"), TextField{64}},
        offsetField()},
       [target, check](const auto &args, auto token) {
         return impact(target, check, args, token);
       }});

  const auto manager = QPointer<DownloadManager>(services.downloads);
  if (manager)
    tools.append(
        {"undo_mod_update",
         QCoreApplication::translate("Agent", "撤销模组更新"),
         QStringLiteral(
             "单独调用。仅本机撤销上一次纯模组安装或更新。先用 mod_impact 的 "
             "undo_preview 核对并传入 undoRef。须用户审批，成功后不能重做。"),
         QCoreApplication::translate("Agent",
                                     "先帮我核对上次模组更新还能否撤销。"),
         {{"undoRef", QStringLiteral("本实例撤销预览的标识"), TextField{24},
           true}},
         {},
         [target, services, manager](const auto &args, auto token) {
           return review(target, services, manager, nullptr, args, token);
         }});

  if (target.loader.isEmpty() || !validVersion(target.spec.minecraftVersion))
    return tools;

  instance.catalog = [target](const auto &args, auto token) {
    return catalog(target, args, token);
  };
  instance.canDownloadMods = manager && plan;
  if (!plan)
    return tools;
  target.allowMetadataRanges = manager && manager->supportsMetadataRanges();
  tools.append(
      {"mod_updates",
       QCoreApplication::translate("Agent", "检查模组更新"),
       QStringLiteral(
           "只读联网。check 列出已核验且可更新的项目和精确候选。preview 用 "
           "selection 预览同源批量更新。install_preview 预览一个精确发布。"
           "dependencies 只分析已启用项目的必需前置。预览可分段读取并缓存 JAR 清单，不修改实例。"),
       QCoreApplication::translate(
           "Agent", "检查哪些模组有稳定更新，预览要更换的版本和新增前置。"),
       {{"source", QStringLiteral("默认 modrinth，必须沿用查询时的来源"),
         ChoiceField{availableSources()}},
        {"action", QStringLiteral("默认 check"),
         ChoiceField{{"check", "preview", "install_preview", "dependencies"}}},
        {"channel",
         QStringLiteral(
             "只用于 check，默认 stable，beta 和 alpha 包含更稳定渠道"),
         ChoiceField{{"stable", "beta", "alpha"}}},
        {"selection",
         QStringLiteral("仅 preview，同源精确 projectId@releaseId 列表"),
         StringListField{1, 32, 65}},
        {"projectId", QStringLiteral("仅 install_preview"), TextField{32}},
        {"releaseId", QStringLiteral("仅 install_preview"), TextField{32}},
        offsetField()},
       [target, plan](const auto &args, auto token) {
         return updates(target, plan, args, token);
       }});

  if (instance.canDownloadMods)
    instance.changeMod =
        [target, services, manager, plan, local = instance.changeMod](
            const QJsonObject &args, std::stop_token token) -> Preview {
      const auto action = args["action"].toString();
      if (action == "install" || action == "update" ||
          action == "repair_dependencies")
        return review(target, services, manager, plan, args, token);
      return local(args, token);
    };
  return tools;
}
} // namespace zml::agent::detail::mods
