#include "ModAssistant_p.hpp"
#include "ModLibrary/ModDependencyAudit.hpp"

#include <QJsonArray>
#include <QRegularExpression>

namespace zml::agent::detail::mods {
namespace {
namespace evidence = ModDependencyAudit::detail;

QString issueName(ModDependencyAudit::Issue issue) {
  using enum ModDependencyAudit::Issue;
  return issue == Missing           ? "missing"
         : issue == Disabled        ? "disabled"
         : issue == VersionMismatch ? "versionMismatch"
         : issue == Conflict        ? "conflict"
         : issue == Indirect        ? "indirect"
                                    : "unknown";
}

QString modLabel(const InstalledModRecord &record) {
  if (!record.modIds.isEmpty())
    return publicLabel(record.modIds.first(), 64);
  if (validId(record.sourceId, record.projectId))
    return record.sourceId + ":" + record.projectId;
  return QStringLiteral("[未识别]");
}

QJsonObject reportEffects(const ModDependencyAudit::Report &report,
                          const InstalledModRecord &subject, int offset) {
  // 审计报告的链以文件名标识节点。仅映射回已核对的模组 ID，不回传原文。
  QMap<QString, QString> names;
  for (const auto &item : report.before)
    if (item.record.enabled || item.record == subject)
      names.insert(item.record.fileName, modLabel(item.record));

  Page page{offset, 10};
  const auto append = [&](const auto &findings, const QString &group) {
    for (const auto &finding : findings) {
      QJsonArray chain;
      for (const auto &part : finding.chain)
        if (names.contains(part))
          chain.append(names.value(part));
      QJsonObject row{{"group", group},
                      {"issue", issueName(finding.issue)},
                      {"kind", relationName(finding.kind)},
                      {"consumer", names.value(finding.fileName)},
                      {"chain", chain},
                      {"alternatives", finding.alternatives.size()}};
      if (!finding.constraint.isEmpty())
        row["constraint"] = publicLabel(finding.constraint);
      if (!finding.target.isEmpty()) {
        // 平台关系在 Report 中是 "source / project @ release"。
        const auto parts = finding.target.split(" / ");
        if (parts.size() == 2 &&
            (parts[0] == "modrinth" || parts[0] == "curseforge")) {
          const auto ref = parts[1].split(" @ ");
          row["source"] = parts[0];
          if (validId(parts[0], ref.value(0)))
            row["projectId"] = ref[0];
          if (validId(parts[0], ref.value(1)))
            row["releaseId"] = ref[1];
        } else {
          row["target"] = publicLabel(finding.target);
        }
      }
      page.add(row);
    }
  };
  append(report.changes, "impact");
  append(report.resolved, "resolved");
  append(report.existing, "existing");
  return page.finish({{"impact", report.changes.size()},
                      {"resolved", report.resolved.size()},
                      {"existing", report.existing.size()},
                      {"verifiedReleases", report.verifiedReleases}});
}

QJsonObject dependents(const QList<InstalledModInfo> &list,
                       const InstalledModInfo &selected,
                       const QList<ModInfo> &trusted, int offset,
                       std::stop_token token) {
  // 有替代提供者时禁用不会产生缺失，但它仍然是直接依赖。沿用审计的
  // 清单、平台摘要和版本证据，不能把无影响推断为没有依赖方。
  Page page{offset, 10};
  evidence::File provider;
  provider.record = selected.record;
  provider.provides = selected.record.modIds;
  evidence::readManifest(provider, selected);
  int unknown = 0, verified = 0;
  for (const auto &item : list) {
    if (token.stop_requested())
      return error(QStringLiteral("检查已取消。"));
    if (!item.record.enabled || item.record == selected.record)
      continue;
    if (item.storage == ModStorage::Unknown) {
      ++unknown;
      continue;
    }
    evidence::File file;
    file.record = item.record;
    evidence::readManifest(file, item);
    if (evidence::addPlatform(file, item, trusted, token))
      ++verified;
    if (!file.unknown.isEmpty())
      ++unknown;
    for (const auto &rel : file.relations) {
      const auto &ref = rel.target;
      if (ref.sourceId.isEmpty()) {
        if (!provider.provides.contains(ref.projectId))
          continue;
      } else if (ref.sourceId != selected.record.sourceId ||
                 (ref.projectId.isEmpty()
                      ? ref.releaseId != selected.record.releaseId
                      : ref.projectId != selected.record.projectId)) {
        continue;
      }
      const auto match = evidence::matches(provider, rel);
      QJsonObject row{
          {"consumer", modLabel(item.record)},
          {"kind", relationName(rel.kind)},
          {"evidence", ref.sourceId.isEmpty() ? "manifest" : "verifiedRelease"},
          {"match", match == evidence::Match::Yes  ? "yes"
                    : match == evidence::Match::No ? "no"
                                                   : "unknown"}};
      if (ref.sourceId.isEmpty()) {
        row["modId"] = publicLabel(ref.projectId, 64);
        row["constraint"] = publicLabel(rel.range);
      } else {
        row["source"] = ref.sourceId;
        if (validId(ref.sourceId, ref.projectId))
          row["projectId"] = ref.projectId;
        if (validId(ref.sourceId, ref.releaseId))
          row["releaseId"] = ref.releaseId;
      }
      page.add(row);
    }
  }
  return page.finish({{"unverifiedManifests", unknown},
                      {"verifiedReleases", verified},
                      {"scope", "enabledDirectDeclarations"}});
}

QJsonObject compatibility(const Target &target, CheckJars check,
                          const QList<InstalledModInfo> &list,
                          const QJsonObject &args, std::stop_token token) {
  const auto minecraft =
      args["minecraft"].toString(target.spec.minecraftVersion);
  const auto loader = args["loader"].toString(target.loader);
  const auto version = args["loaderVersion"].toString();
  if (!check || !validVersion(minecraft) || args.contains("modId") ||
      args.contains("loader") != args.contains("loaderVersion") ||
      (args.contains("loader") && !validVersion(version)))
    return error(QStringLiteral(
        "请指定有效游戏版本。更换加载器时须同时指定类型和版本。"));
  auto spec = target.spec;
  if (args.contains("loader")) {
    spec = {};
    if (loader == "fabric")
      spec.fabricVersion = version;
    else if (loader == "quilt")
      spec.quiltVersion = version;
    else if (loader == "forge")
      spec.forgeVersion = version;
    else if (loader == "neoforge")
      spec.neoforgeVersion = version;
    else
      return error(QStringLiteral("不支持的加载器。"));
  }
  spec.minecraftVersion = minecraft;
  QMap<QString, QString> jars;
  for (const auto &item : list) {
    if (!item.record.enabled)
      continue;
    if (item.storage == ModStorage::Unknown)
      return error(
          QStringLiteral("部分启用模组的文件身份无法核对，请刷新后重试。"));
    // 唯一编号避免重复 ID 被 QMap 覆盖，不向迁移诊断传入原始文件名作标签。
    jars.insert(QString::number(jars.size() + 1) + " " + modLabel(item.record),
                item.absolutePath);
  }
  QStringList blockers, warnings;
  Cancel cancel(token);
  try {
    check(spec, jars, blockers, warnings, cancel.flag);
  } catch (...) {
    return error(QStringLiteral("检查被取消或无法读取模组清单。"));
  }
  Page page{args["offset"].toInt(), 10};
  for (const auto &value : blockers)
    page.add({{"severity", "blocker"}, {"detail", publicLabel(value, 180)}});
  for (const auto &value : warnings)
    page.add({{"severity", "warning"}, {"detail", publicLabel(value, 180)}});
  return page.finish(
      {{"minecraft", minecraft},
       {"loader", loader},
       {"enabled", jars.size()},
       {"blockers", blockers.size()},
       {"warnings", warnings.size()},
       {"scope", QStringLiteral(
                     "仅检查已启用 JAR "
                     "的顶层清单，无法保证实际运行兼容。未创建或修改实例。")}});
}
} // namespace

QJsonObject impact(const Target &target, CheckJars check,
                   const QJsonObject &args, std::stop_token token) {
  const auto action = args["action"].toString();
  const int offset = args["offset"].toInt();
  if (action == "undo_preview") {
    if (args.size() != 1 + args.contains("offset"))
      return error(QStringLiteral("撤销预览仅接受分页参数。"));
    return undoPreview(target, offset, token);
  }
  const auto id = args["modId"].toString().toLower();
  static const QRegularExpression pattern(R"(\A[a-z0-9_.-]{1,96}\z)");
  if (action != "compatibility" &&
      (args.size() != 2 + args.contains("offset") || sensitive(id) ||
       !pattern.match(id).hasMatch()))
    return error(QStringLiteral("请指定唯一的本地 modId。"));

  const auto held = InstanceModLock::acquire(target.instance);
  InstanceModManager manager(target.instance, target.library(), target.index,
                             target.loader);
  if (token.stop_requested() || !held || !manager.reserve(*held))
    return error(QStringLiteral("操作已取消或实例正在使用。"));
  const auto records = target.index.records(ModScope::All);
  if (!indexMatches(target, records))
    return error(QStringLiteral("实例或索引已变化，请在模组管理中刷新。"));
  const auto list = manager.list();
  QJsonObject result;
  if (action == "compatibility") {
    result = compatibility(target, check, list, args, token);
  } else {
    QList<InstalledModInfo> matches;
    for (const auto &item : list)
      if (item.record.modIds.contains(id, Qt::CaseInsensitive))
        matches.append(item);
    if (matches.size() != 1 || matches.first().storage == ModStorage::Unknown)
      return error(QStringLiteral("未找到唯一且文件身份可核对的模组。"));
    const auto &selected = matches.first();
    const auto trusted = target.index.trustedReleases();
    if (action == "dependents") {
      result = dependents(list, selected, trusted, offset, token);
    } else {
      using Action = InstanceModManager::Action;
      const auto op = action == "enable"    ? Action::Enable
                      : action == "disable" ? Action::Disable
                                            : Action::Uninstall;
      if (op != Action::Uninstall &&
          selected.record.enabled == (op == Action::Enable))
        return {{"previewOnly", true}, {"status", "unchanged"}, {"modId", id}};
      const auto report = ModDependencyAudit::inspect(manager, op, matches,
                                                      trusted, token, *held);
      if (!report || !report->stillCurrent(manager.list()))
        return error(QStringLiteral("无法核对模组依赖，请刷新后重试。"));
      result = reportEffects(*report, selected.record, offset);
    }
    result["modId"] = id;
    result["enabled"] = selected.record.enabled;
    result["sharedLibrary"] = selected.storage == ModStorage::LibraryLinked;
    result["evidence"] =
        QStringLiteral("本地顶层清单和摘要匹配的已缓存发布，未访问网络。");
  }
  if (token.stop_requested() || !indexMatches(target, records))
    return error(QStringLiteral("检查已取消或实例状态已改变。"));
  result["action"] = action;
  return result;
}
} // namespace zml::agent::detail::mods
