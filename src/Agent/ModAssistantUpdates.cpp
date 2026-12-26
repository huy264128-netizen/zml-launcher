#include "../ModUpdate/CurseForge_p.hpp"
#include "../ModUpdate/Transaction_p.hpp"
#include "ModAssistant_p.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QThread>
#include <algorithm>

namespace zml::agent::detail::mods {
namespace {
using Channel = ModRelease::Channel;
using Summary = ModUpdate::ModPlanSummary;
template <typename T> using Result = std::expected<T, QJsonObject>;

struct Request {
  QString source;
  QString action;
  Channel channel = Channel::Stable;
  QMap<QString, QString> selected; // projectId → releaseId，绝不接收路径
  std::optional<ModRef> install;
};

Result<Request> parse(const QJsonObject &args, bool change) {
  const auto invalid = std::unexpected(error(
      QStringLiteral("请按操作提供同一来源的准确项目和发布 ID，或批量选择 "
                     "projectId@releaseId。不能混用或重复项目。")));
  Request req;
  req.source = args["source"].toString("modrinth");
  req.action = args["action"].toString("check");
  if ((req.source != "modrinth" && req.source != "curseforge") ||
      args.contains("modId"))
    return invalid;
  const auto project = args["projectId"].toString();
  const auto release = args["releaseId"].toString();
  const bool single = args.contains("projectId") || args.contains("releaseId");
  const bool batch = args.contains("selection");
  if (req.action == "check" && !change) {
    if (single || batch)
      return invalid;
    const auto channel = args["channel"].toString("stable");
    req.channel = channel == "beta"    ? Channel::Beta
                  : channel == "alpha" ? Channel::Alpha
                                       : Channel::Stable;
    return req;
  }
  if (args.contains("channel"))
    return invalid;
  if (req.action == (change ? "repair_dependencies" : "dependencies")) {
    if (single || batch)
      return invalid;
    return req;
  }

  if (single &&
      (!validId(req.source, project) || !validId(req.source, release)))
    return invalid;
  if (req.action == (change ? "install" : "install_preview")) {
    if (!single || batch)
      return invalid;
    req.install = ModRef{req.source, project, release};
  } else if (req.action == (change ? "update" : "preview")) {
    if (single == batch || (single && !change))
      return invalid;
    // 可明确选择预发布版本，自动补装的未固定前置仍只选稳定版。
    req.channel = Channel::Alpha;
    if (single)
      req.selected.insert(project, release);
    for (const auto &value : args["selection"].toArray()) {
      const auto pair = value.toString().split('@');
      if (pair.size() != 2 || !validId(req.source, pair[0]) ||
          !validId(req.source, pair[1]) || req.selected.contains(pair[0]))
        return invalid;
      req.selected.insert(pair[0], pair[1]);
    }
    if (req.selected.isEmpty() || req.selected.size() > 32)
      return invalid;
  } else {
    return invalid;
  }
  return req;
}

void describeRef(QJsonObject &row, const ModRef &ref) {
  if (ref.sourceId != "modrinth" && ref.sourceId != "curseforge")
    return;
  row["source"] = ref.sourceId;
  if (validId(ref.sourceId, ref.projectId))
    row["projectId"] = ref.projectId;
  if (validId(ref.sourceId, ref.releaseId))
    row["releaseId"] = ref.releaseId;
}

QJsonObject candidates(const ModUpdate::Catalog &catalog,
                       const Request &request, const QSet<QString> &managed,
                       int offset) {
  Page page{offset, 16};
  int available = 0;
  int disabled = 0, fixed = 0, other = 0, unknown = 0;
  for (const auto &record : catalog.records) {
    if (!record.enabled)
      ++disabled;
    else if (managed.contains("mods/" + record.fileName))
      ++fixed;
    else if (record.sourceId.isEmpty() || record.projectId.isEmpty() ||
             record.releaseId.isEmpty())
      ++unknown;
    else if (record.sourceId != request.source)
      ++other;
  }
  for (const auto &item : catalog.projects) {
    if (!item.upgrades.isEmpty())
      ++available;
    for (const auto &next : item.upgrades) {
      const auto &id = item.project.projectId;
      page.add({{"name", publicLabel(item.title)},
                {"projectId", id},
                {"currentReleaseId", item.current.releaseId},
                {"currentVersion", publicLabel(item.current.version)},
                {"version", publicLabel(next.version)},
                {"releaseId", next.releaseId},
                {"channel", channelName(next.channel)},
                {"selection", id + "@" + next.releaseId}});
    }
  }
  return page.finish(
      {{"source", request.source},
       {"channel", channelName(request.channel)},
       {"checkedProjects", catalog.projects.size()},
       {"updatableProjects", available},
       {"otherRecords", catalog.records.size() - catalog.projects.size()},
       {"retained", QJsonObject{{"disabled", disabled},
                                {"packManaged", fixed},
                                {"otherSource", other},
                                {"untracked", unknown}}},
       {"scope", QStringLiteral("仅列已启用、来源及内容匹配且可单独升级的记录。"
                                "保留禁用、包管理和未登记项。")}});
}

void appendEffects(Page &page, const Summary &summary) {
  const auto append = [&](const auto &items, const QString &type) {
    for (const auto &item : items) {
      QJsonObject row{{"type", type}, {"version", publicLabel(item.version)}};
      describeRef(row, item.ref);
      page.add(std::move(row));
    }
  };
  append(summary.outgoing, "outgoing");
  append(summary.incoming, "incoming");
}

QJsonObject counts(const Summary &summary) {
  return {{"addedFiles", summary.added},
          {"removedFiles", summary.removed},
          {"replacedFiles", summary.replaced},
          {"maxDownloadBytes", summary.downloadBytes}};
}

// 关系仅用来解释选定版本的变化。是否可执行由 ModUpdate 解算全部固定根后决定。
void appendRelations(Page &page, const ModUpdate::Catalog &catalog,
                     const Request &request) {
  auto relations = [](const ModRelease &release) {
    QList<QJsonObject> result;
    if (release.dependencies)
      for (const auto &dep : *release.dependencies) {
        QJsonObject row{{"kind", relationName(dep.kind)}};
        if (dep.target)
          describeRef(row, *dep.target);
        else
          row["unresolved"] = true;
        result.append(row);
      }
    return result;
  };
  for (const auto &item : catalog.projects) {
    const auto id = item.project.projectId;
    const auto chosen = request.selected.value(id);
    if (chosen.isEmpty()) {
      for (auto row : relations(item.current)) {
        const auto target = row["projectId"].toString();
        if (!request.selected.contains(target))
          continue;
        row["type"] = "retainedReverse";
        row["consumer"] = id;
        row["proposedReleaseId"] = request.selected.value(target);
        page.add(std::move(row));
      }
      continue;
    }
    const auto next =
        std::ranges::find(item.upgrades, chosen, &ModRelease::releaseId);
    if (next == item.upgrades.cend())
      continue;
    if (!item.current.dependencies || !next->dependencies) {
      page.add({{"type", "unknownRelations"}, {"consumer", id}});
      continue;
    }
    const auto previous = relations(item.current);
    const auto now = relations(*next);
    const auto diff = [&](const auto &first, const auto &second,
                          const QString &kind) {
      QSet<QByteArray> known;
      for (const auto &row : second)
        known.insert(QJsonDocument(row).toJson(QJsonDocument::Compact));
      for (auto row : first) {
        if (known.contains(QJsonDocument(row).toJson(QJsonDocument::Compact)))
          continue;
        row["type"] = kind;
        row["consumer"] = id;
        page.add(std::move(row));
      }
    };
    diff(now, previous, "relationAdded");
    diff(previous, now, "relationRemoved");
  }
}

struct Prepared {
  ModUpdate::SourcePlan plan{ModUpdate::Plan{}};
  Summary effects;
  QJsonObject preview;
};

Result<Prepared> prepare(const Target &target, Planner planner,
                         const Request &request, int offset,
                         std::stop_token token) {
  const auto stale = std::unexpected(
      error(QStringLiteral("已取消，或实例、索引、模组文件或整合包来源已变化。"
                           "请在模组管理中刷新后重试。")));
  const auto snapshot = target.index.records(ModScope::All);
  if (!planner || token.stop_requested() || !indexMatches(target, snapshot))
    return stale;
  const auto origin = ModUpdate::cf::origin(target);
  if (!origin)
    return stale;
  for (const auto &record : snapshot) {
    if (!singleLine(record.fileName))
      return stale;
    if (record.enabled && record.sourceId == request.source &&
        !record.projectId.isEmpty() && !record.releaseId.isEmpty() &&
        (!validId(request.source, record.projectId) ||
         !validId(request.source, record.releaseId)))
      return stale;
  }
  Cancel cancel(token);
  const auto source = sourceFor(request.source, token, cancel.flag);
  if (!source.lookup)
    return std::unexpected(sourceError(ModSourceError::Code::AccessDenied));
  const auto checked = ModUpdate::checkSourceMods(
      target, source, request.channel, ModUpdate::IndexMode::Snapshot);
  if (token.stop_requested() || !indexMatches(target, snapshot))
    return stale;
  if (!checked.errors.isEmpty())
    return std::unexpected(QJsonObject{
        {"error", QStringLiteral("无法核对所有同源项目。请检查实例占用、已安装"
                                 "版本、完整性和来源授权。")},
        {"code", "checkFailed"},
        {"issues", checked.errors.size()}});
  if (checked.records != snapshot ||
      checked.manifest.has_value() != origin->digest.has_value() ||
      (checked.manifest && checked.manifest->hashes != origin->digest->hashes))
    return stale;
  for (const auto &item : checked.projects)
    if (origin->managed.contains("mods/" + item.fileName))
      return stale;
  Prepared result;
  if (request.action == "check") {
    result.preview = candidates(checked, request, origin->managed, offset);
    return result;
  }
  QMap<QString, QString> files;
  for (const auto &candidate : checked.projects) {
    const auto project = candidate.project.projectId;
    if (!request.selected.contains(project))
      continue;
    const auto chosen = request.selected.value(project);
    if (candidate.project.sourceId != request.source ||
        std::ranges::find(candidate.upgrades, chosen, &ModRelease::releaseId) ==
            candidate.upgrades.cend())
      return std::unexpected(error(
          QStringLiteral("所选发布不是这个项目的兼容升级。请重新检查更新。")));
    files.insert(candidate.fileName, chosen);
  }
  if (files.size() != request.selected.size())
    return std::unexpected(error(QStringLiteral(
        "部分项目未启用、由整合包固定或不属于此来源。未选择其他项目替代。")));

  result.plan = planner(checked, files, source, request.install,
                        Channel::Stable, &result.effects);
  if (token.stop_requested() || !indexMatches(target, snapshot))
    return stale;
  Page page{offset, 16};
  appendEffects(page, result.effects);
  appendRelations(page, checked, request);
  auto output = counts(result.effects);
  output["source"] = request.source;
  output["relationScope"] =
      QStringLiteral("关系变化按同源发布声明计算。未登记或其他来源的本地依赖请"
                     "另用 mod_impact 核对。");
  output["selected"] =
      request.selected.size() + int(request.install.has_value());
  output["executable"] = result.plan.executable() && !result.effects.blocked;
  output["blocked"] = result.effects.blocked;
  if (result.effects.blocked)
    output["reason"] =
        request.install
            ? QCoreApplication::translate(
                  "Agent",
                  "无法准备安装。请检查所选版本是否兼容或已安装，是否有新版本，"
                  "以及依赖是否冲突。")
            : QStringLiteral("来源许可、精确版本、文件或依赖约束未通过。保留未"
                             "选版本及禁用项，不会下载或自动卸载。");
  else if (!result.plan.executable())
    output["status"] = "unchanged";
  result.preview = page.finish(std::move(output));
  return result;
}

QString undoRef(const Target &target) {
  if (!ModUpdate::checkTarget(target))
    return {};
  const auto receipt = ModUpdate::readHistory(target);
  if (!receipt || receipt->id.isEmpty())
    return {};
  // 同一历史槽也会保存整合包、配置和脚本。整批拒绝，不能只恢复其中一部分。
  for (auto it = receipt->files.constBegin(); it != receipt->files.constEnd(); ++it)
    if (!ModUpdate::modJar(it.key()) || !ModUpdate::safeRelative(it.key()))
      return {};
  const QJsonArray value{target.instance.absolutePath(), receipt->id,
                         receipt->runtime, receipt->inventory, receipt->files};
  return digest(QJsonDocument(value).toJson(QJsonDocument::Compact)).left(24);
}

Result<Prepared> undo(const Target &target, int offset, std::stop_token token) {
  const auto records = target.index.records(ModScope::All);
  const auto unavailable = std::unexpected(
      error(QStringLiteral("无可撤销的纯模组事务，或实例、备份已变化。整合包更"
                           "新请在模组管理的更新窗口核对。")));
  if (token.stop_requested() || !indexMatches(target, records))
    return unavailable;
  const auto ref = undoRef(target);
  if (ref.isEmpty())
    return unavailable;
  const auto plan = ModUpdate::planUndo(target);
  const auto summary = Summary::from(plan);
  if (token.stop_requested() || summary.blocked ||
      !ModUpdate::executable(plan) || undoRef(target) != ref ||
      !indexMatches(target, records))
    return unavailable;
  Page page{offset, 16};
  appendEffects(page, summary);
  auto output = counts(summary);
  output["undoRef"] = ref;
  output["canRedo"] = false;
  return Prepared{ModUpdate::SourcePlan(plan), summary, page.finish(output)};
}

QJsonObject failed(const QJsonObject &receipt) {
  if (receipt["action"] == "undo_update")
    return {{"status", "failed"},
            {"error", QCoreApplication::translate(
                          "Agent", "未能撤销上次模组更改。请关闭正在运行的游戏"
                                   "，重新核对实例和备份。")}};
  return {
      {"status", "failed"},
      {"error", QCoreApplication::translate(
                    "Agent", "模组下载、校验或安装失败。请关闭正在运行的游戏，"
                             "刷新模组列表并核对文件。")}};
}
} // namespace

QJsonObject updates(const Target &target, Planner planner,
                    const QJsonObject &args, std::stop_token token) {
  const auto req = parse(args, false);
  if (!req)
    return req.error();
  const auto result =
      prepare(target, planner, *req, args["offset"].toInt(), token);
  return result ? result->preview : result.error();
}

QJsonObject undoPreview(const Target &target, int offset,
                        std::stop_token token) {
  const auto result = undo(target, offset, token);
  return result ? result->preview : result.error();
}

Preview review(const Target &target, const ModServices &services,
               QPointer<DownloadManager> manager, Planner planner,
               const QJsonObject &args, std::stop_token token) {
  if (token.stop_requested() || !services.downloads)
    return std::unexpected(error(QStringLiteral("已取消或事务服务不可用。")));
  ModWriteGuard protect = services.protection.update;
  QString title, description, confirm;
  ModUpdate::SourcePlan plan{ModUpdate::Plan{}};
  QJsonObject receipt{{"status", "applied"}, {"changed", true}};
  if (!planner) {
    // 撤销单独注册，绝不在联网或普通启停路径中接受 undoRef。
    const auto ref = args["undoRef"].toString();
    if (args.size() != 1 || ref.size() != 24)
      return std::unexpected(error(QStringLiteral("请先核对本机撤销预览。")));
    const auto result = undo(target, 0, token);
    if (!result)
      return std::unexpected(result.error());
    if (result->preview["undoRef"] != ref)
      return std::unexpected(
          error(QStringLiteral("撤销记录已变化，请重新预览。")));
    plan = result->plan;
    protect =
        [target, ref, guard = protect](
            const QDir &game, const InstanceModLock::Ptr &lock,
            const ModUpdate::Cancellation &cancel) -> ModUpdate::Result<void> {
      if (!lock || !lock->covers(game) || ModUpdate::cancelled(cancel) ||
          undoRef(target) != ref)
        return std::unexpected(QStringLiteral("上次更新记录已失效。"));
      return guard ? guard(game, lock, cancel) : ModUpdate::Result<void>{};
    };
    title = QCoreApplication::translate("Agent", "撤销上一次模组安装或更新");
    description = plan.preview();
    confirm = QCoreApplication::translate("Agent", "确认撤销");
    receipt["action"] = "undo_update";
  } else {
    const auto req = parse(args, true);
    if (!req)
      return std::unexpected(req.error());
    const auto result = prepare(target, planner, *req, 0, token);
    if (!result)
      return std::unexpected(result.error());
    if (result->effects.blocked)
      return std::unexpected(error(result->preview["reason"].toString()));
    if (!result->plan.executable())
      return std::unexpected(
          QJsonObject{{"status", "unchanged"}, {"changed", false}});
    plan = result->plan;
    const bool install = req->install.has_value();
    const bool repair = req->action == "repair_dependencies";
    // 补齐前置属于安装。批量更新中新增的项目也要遵守“安装前”保护。
    // 按项目识别新增项，避免把更新后的 JAR 改名误作另一次安装。
    if (install || repair) {
      protect = services.protection.install;
    } else if (services.protection.install &&
               std::ranges::any_of(
                   result->effects.incoming, [&](const auto &item) {
                     return item.ref.sourceId != req->source ||
                            !req->selected.contains(item.ref.projectId);
                   })) {
      protect = [add = services.protection.install, update = protect](
                    const QDir &game, const InstanceModLock::Ptr &lock,
                    const ModUpdate::Cancellation &cancel) {
        auto saved = add(game, lock, cancel);
        if (!saved || !update)
          return saved;
        return update(game, lock, cancel);
      };
    }
    title = install ? QCoreApplication::translate("Agent", "安装模组及必需前置")
            : repair
                ? QCoreApplication::translate("Agent", "补装缺失的必需前置")
                : QCoreApplication::translate("Agent", "更新模组及必需前置");
    confirm = install || repair
                  ? QCoreApplication::translate("Agent", "确认安装")
                  : QCoreApplication::translate("Agent", "确认更新");
    QStringList ids;
    for (auto it = req->selected.cbegin(); it != req->selected.cend(); ++it)
      ids << it.key() + " @ " + it.value();
    if (install)
      ids << req->install->projectId + " @ " + req->install->releaseId;
    description =
        QCoreApplication::translate(
            "Agent", "%1 · Minecraft %2 · %3\n%4\n\n%5\n\n"
                     "模组会在下次启动时运行代码。请核对来源、版本和所有前置。"
                     "成功后将替换上一次更新的撤销记录。")
            .arg(req->source == "curseforge" ? "CurseForge" : "Modrinth",
                 target.spec.minecraftVersion, target.loader, ids.join('\n'),
                 plan.preview());
    if (req->source == "curseforge")
      description += QCoreApplication::translate(
          "Agent",
          "\n确认后，启动器将再次向 CurseForge 核对选定的版本和文件分发权限。");
    receipt["action"] = req->action;
    receipt["source"] = req->source;
    receipt["selected"] = ids.size();
    if (ids.size() == 1) {
      receipt["projectId"] =
          install ? req->install->projectId : req->selected.firstKey();
      receipt["releaseId"] =
          install ? req->install->releaseId : req->selected.first();
    }
  }

  // 只捕获不可变计划和调用方的保护回调。批准后不重新选版或追加删除项。
  return ToolReview{
      title, description, confirm,
      [manager, plan, added = services.taskAdded, protect,
       receipt](QObject *, std::stop_token token, ToolCompletion done) {
        if (!manager || manager->thread() != QThread::currentThread() ||
            token.stop_requested())
          return done(failed(receipt));
        auto cancel = std::make_shared<Cancel>(token);
        plan.apply(
            *manager, added,
            [cancel, done = std::move(done),
             receipt](ModUpdate::Result<void> status) {
              done(status ? receipt : failed(receipt));
            },
            cancel->flag, protect);
      }};
}
} // namespace zml::agent::detail::mods
