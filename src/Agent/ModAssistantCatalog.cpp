#include "../ModUpdate/CurseForge_p.hpp"
#include "ModAssistant_p.hpp"
#include "ModSource/CurseForgeSource.hpp"
#include "ModSource/ModrinthSource.hpp"

#include <QEventLoop>
#include <QFutureWatcher>
#include <QJsonArray>
#include <QRegularExpression>
#include <QTimer>
#include <algorithm>

namespace zml::agent::detail::mods {
namespace {
using Code = ModSourceError::Code;
using Response = std::expected<ModInfo, ModSourceError>;

// 网络对象和事件循环在同一个工具线程中构造。取消时不等待网络超时。
template <class T>
std::expected<T, ModSourceError>
waitFor(QFuture<std::expected<T, ModSourceError>> request,
        std::stop_token token) {
  QEventLoop loop;
  QFutureWatcher<std::expected<T, ModSourceError>> watcher;
  QTimer timer;
  QObject::connect(&timer, &QTimer::timeout, &loop, [&] {
    if (token.stop_requested())
      loop.quit();
  });
  QObject::connect(&watcher, &QFutureWatcherBase::finished, &loop,
                   &QEventLoop::quit);
  watcher.setFuture(request);
  timer.start(100);
  if (!request.isFinished() && !token.stop_requested())
    loop.exec();
  if (token.stop_requested() || !request.isFinished() || request.isCanceled() ||
      !request.resultCount())
    return std::unexpected(ModSourceError{
        ModSourceError::Code::Network,
        QCoreApplication::translate("Agent", "来源查询已中断。")});
  return request.result();
}

bool cursorValid(const QString &cursor) {
  static const QRegularExpression page(R"(\A(?:0|[1-9][0-9]{0,5})?\z)");
  return page.match(cursor).hasMatch();
}

bool validRef(const QString &source, const ModRef &ref) {
  return ref.sourceId == source &&
         (!ref.projectId.isEmpty() || !ref.releaseId.isEmpty()) &&
         (ref.projectId.isEmpty() || validId(source, ref.projectId)) &&
         (ref.releaseId.isEmpty() || validId(source, ref.releaseId));
}

bool safeInfo(const ModInfoQuery &query, const ModInfo &info) {
  const auto &ref = query.ref;
  const auto &project = info.project.ref;
  const auto &source = ref.sourceId;
  if (info.project.kind != ResourceKind::Mod || project.sourceId != source ||
      !validId(source, project.projectId) ||
      (!ref.projectId.isEmpty() && project.projectId != ref.projectId) ||
      !singleLine(info.project.name) || info.releases.size() > 50 ||
      (!ref.releaseId.isEmpty() &&
       (info.releases.size() != 1 || !info.nextCursor.isEmpty() ||
        info.releases.first().releaseId != ref.releaseId)) ||
      !cursorValid(info.nextCursor) ||
      (!info.nextCursor.isEmpty() &&
       info.nextCursor.toInt() <= query.cursor.toInt()))
    return false;
  QSet<QString> seen;
  for (const auto &release : info.releases) {
    if (!validId(source, release.releaseId) ||
        seen.contains(release.releaseId) || !singleLine(release.version) ||
        (release.dependencies && release.dependencies->size() > 1024))
      return false;
    seen.insert(release.releaseId);
    for (const auto &file : release.files)
      if (!singleLine(file.fileName))
        return false;
    if (release.dependencies)
      for (const auto &dep : *release.dependencies)
        if (!singleLine(dep.fileName) ||
            (dep.target && !validRef(source, *dep.target)))
          return false;
  }
  return true;
}

// 只认索引记录的同平台编号，不把名称、模组 ID 或不同平台的同名项目当成命中。
QJsonObject installed(const QList<InstalledModRecord> *records,
                      const ModRef &ref) {
  if (!records)
    return {{"known", false}};
  int enabled = 0, disabled = 0;
  QStringList ids;
  int exactEnabled = 0, exactDisabled = 0;
  for (const auto &row : *records) {
    if (row.sourceId != ref.sourceId ||
        (ref.projectId.isEmpty() ? row.releaseId != ref.releaseId
                                 : row.projectId != ref.projectId))
      continue;
    row.enabled ? ++enabled : ++disabled;
    if (ids.size() < 4 && validId(row.sourceId, row.releaseId) &&
        !ids.contains(row.releaseId))
      ids.append(row.releaseId);
    if (!ref.releaseId.isEmpty() && row.releaseId == ref.releaseId)
      row.enabled ? ++exactEnabled : ++exactDisabled;
  }
  QJsonObject result{{"known", true},
                     {"enabled", enabled},
                     {"disabled", disabled},
                     {"releaseIds", QJsonArray::fromStringList(ids)}};
  if (!ref.releaseId.isEmpty()) {
    result["exact"] = exactEnabled + exactDisabled > 0;
    result["exactEnabled"] = exactEnabled;
    result["exactDisabled"] = exactDisabled;
  }
  return result;
}

QJsonObject releaseRow(const Target &target, const ModRef &ref,
                       const ModRelease &release,
                       const QList<InstalledModRecord> *records) {
  const bool compatible = ModUpdate::compatible(release, target, false);
  const bool usable =
      ref.sourceId == "curseforge"
          ? ModUpdate::cf::destination(target, ResourceKind::Mod, release)
                .has_value()
          : ModUpdate::primary(release, false) != nullptr;
  QJsonObject out{{"projectId", ref.projectId},
                  {"releaseId", ref.releaseId},
                  {"version", publicLabel(release.version)},
                  {"channel", channelName(release.channel)},
                  {"compatible", compatible},
                  {"downloadable", compatible && usable},
                  {"installed", installed(records, ref)},
                  {"dependenciesKnown", release.dependencies.has_value()}};
  if (release.publishedAt.isValid())
    out["published"] = release.publishedAt.toUTC().toString(Qt::ISODate);
  return out;
}
} // namespace

QJsonObject sourceError(Code code) {
  using enum ModSourceError::Code;
  switch (code) {
  case AccessDenied:
    return {{"code", "accessDenied"},
            {"error", QStringLiteral("来源不可用、拒绝访问或限制第三方分发。请"
                                     "检查启动器来源设置和作者授权。")}};
  case RateLimited:
    return {{"code", "rateLimited"},
            {"error", QStringLiteral("来源限流，请稍后再查。")}};
  case NotFound:
    return {{"code", "notFound"},
            {"error", QStringLiteral("未找到该项目或精确发布，可能已下架。")}};
  case Network:
    return {{"code", "network"},
            {"error", QStringLiteral("来源查询失败或已取消。")}};
  default:
    return {{"code", "invalidSource"},
            {"error",
             QStringLiteral(
                 "查询无效，或来源返回的项目、发布、分页或依赖信息不匹配。")}};
  }
}

ModUpdate::Source sourceFor(const QString &id, std::stop_token token,
                            ModUpdate::Cancellation cancel) {
  // 只在本次工作线程内构造和释放。不向来源暴露文件名、摘要或实例路径。
  ModUpdate::Source source;
  source.id = id;
  source.cancelled = cancel;
  if (id == "curseforge") {
    if (!CurseForgeSource::available())
      return source;
    source = ModUpdate::curseForge(cancel);
  } else if (id == "modrinth") {
    source.lookup = [api = std::make_shared<ModrinthSource>(),
                     token](ModInfoQuery query) {
      return waitFor(api->getModInfo(std::move(query)), token);
    };
  } else {
    return source;
  }

  // ModUpdate 会复制 Source 并递归解析。请求预算和失败状态在同一轮共享。
  struct Budget {
    int remaining = 256;
    std::optional<Code> stopped;
  };
  source.lookup = [lookup = std::move(source.lookup),
                   budget = std::make_shared<Budget>(), id,
                   token](ModInfoQuery query) -> Response {
    if (token.stop_requested() || --budget->remaining < 0 || budget->stopped ||
        !validRef(id, query.ref) || !cursorValid(query.cursor))
      return std::unexpected(
          ModSourceError{budget->stopped.value_or(Code::InvalidQuery), {}});
    auto response = lookup(query);
    if (!response) {
      const auto code = response.error().code;
      if (code == Code::Network || code == Code::RateLimited ||
          code == Code::AccessDenied)
        budget->stopped = code;
      return std::unexpected(ModSourceError{code, {}});
    }
    if (token.stop_requested() || !safeInfo(query, *response))
      return std::unexpected(ModSourceError{Code::InvalidData, {}});
    return response;
  };
  return source;
}

QJsonObject catalog(const Target &target, const QJsonObject &args,
                    std::stop_token token) {
  const auto id = args["source"].toString("modrinth");
  const auto query = args["query"].toString().trimmed();
  const auto project = args["projectId"].toString();
  const auto release = args["releaseId"].toString();
  const auto cursor = args["cursor"].toString();
  const bool exact = args.contains("releaseId");
  static const QRegularExpression keyword(
      QStringLiteral(R"(\A[\p{L}\d][\p{L}\d_ .+-]{0,47}\z)"));
  if ((id != "modrinth" && id != "curseforge") ||
      args.contains("query") == args.contains("projectId") ||
      (args.contains("query") &&
       (!keyword.match(query).hasMatch() || sensitive(query))) ||
      (args.contains("projectId") && !validId(id, project)) ||
      (exact && (project.isEmpty() || !validId(id, release) ||
                 args.contains("cursor"))) ||
      (!exact && args.contains("offset")) || !cursorValid(cursor))
    return error(
        QStringLiteral("请提供公开关键词或有效项目 ID。精确发布须同时指定项目 "
                       "ID 和发布 ID，不使用 cursor。"));
  if (id == "curseforge" && !CurseForgeSource::available())
    return sourceError(Code::AccessDenied);
  if (token.stop_requested() || !ModUpdate::checkTarget(target))
    return error(QStringLiteral("已取消或实例已变化。"));

  const ModFilter filter{target.spec.minecraftVersion, target.loader};
  const auto snapshot = target.index.records(ModScope::All);
  const auto *records = indexMatches(target, snapshot) ? &snapshot : nullptr;
  std::optional<ModRelease> evidence;
  QJsonObject out{{"source", id},
                  {"minecraft", filter.minecraftVersion},
                  {"loader", filter.loader},
                  {"installedBasis", records ? "index" : "unavailable"}};
  QJsonArray rows;
  if (!query.isEmpty()) {
    std::unique_ptr<ModSource> api;
    if (id == "curseforge")
      api = std::make_unique<CurseForgeSource>();
    else
      api = std::make_unique<ModrinthSource>();
    const auto page = waitFor(api->search({query, filter, cursor}), token);
    if (!page)
      return sourceError(page.error().code);
    if (page->projects.size() > 50 || !cursorValid(page->nextCursor) ||
        (!page->nextCursor.isEmpty() &&
         page->nextCursor.toInt() <= cursor.toInt()))
      return sourceError(Code::InvalidData);
    for (const auto &row : page->projects) {
      if (row.kind != ResourceKind::Mod || row.ref.sourceId != id ||
          !validId(id, row.ref.projectId))
        continue;
      rows.append(QJsonObject{{"name", publicLabel(row.name)},
                              {"projectId", row.ref.projectId},
                              {"installed", installed(records, row.ref)}});
    }
    out["projects"] = rows;
    if (!page->nextCursor.isEmpty())
      out["nextCursor"] = page->nextCursor;
  } else {
    Cancel cancel(token);
    const auto source = sourceFor(id, token, cancel.flag);
    if (!source.lookup)
      return sourceError(Code::AccessDenied);
    const ModRef ref{id, project, release};
    const auto info =
        source.lookup({ref, exact ? ModFilter{} : filter, cursor});
    if (!info)
      return sourceError(info.error().code);
    out["name"] = publicLabel(info->project.name);
    if (exact) {
      const auto &item = info->releases.first();
      auto row = releaseRow(target, ref, item, records);
      if (item.dependencies) {
        const int offset = args["offset"].toInt();
        for (const auto &dep : item.dependencies->mid(offset, 20)) {
          QJsonObject relation{{"kind", relationName(dep.kind)}};
          if (dep.target) {
            if (!dep.target->projectId.isEmpty())
              relation["projectId"] = dep.target->projectId;
            if (!dep.target->releaseId.isEmpty())
              relation["releaseId"] = dep.target->releaseId;
            relation["installed"] = installed(records, *dep.target);
          } else {
            relation["unresolved"] = true;
          }
          rows.append(relation);
        }
        row["dependencies"] = rows;
        row["dependencyCount"] = item.dependencies->size();
        if (offset + rows.size() < item.dependencies->size())
          out["nextOffset"] = offset + rows.size();
        if (records && row["downloadable"].toBool())
          evidence = item;
      }
      out["release"] = row;
    } else {
      for (const auto &item : info->releases)
        if (ModUpdate::compatible(item, target, false))
          rows.append(
              releaseRow(target, {id, project, item.releaseId}, item, records));
      out["releases"] = rows;
      if (!info->nextCursor.isEmpty())
        out["nextCursor"] = info->nextCursor;
    }
  }
  if (token.stop_requested() || !ModUpdate::checkTarget(target) ||
      (records && !indexMatches(target, snapshot)))
    return error(QStringLiteral("已取消或实例索引已变化。"));
  if (evidence)
    target.index.rememberRelease({id, project, release}, *evidence);
  return out;
}
} // namespace zml::agent::detail::mods
