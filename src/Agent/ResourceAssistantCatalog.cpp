#include "File/ResourceZip.hpp"
#include "ModAssistant_p.hpp"
#include "ModSource/CurseForgeSource.hpp"
#include "ModSource/ModrinthSource.hpp"
#include "ResourceAssistant_p.hpp"

#include <QEventLoop>
#include <QFutureWatcher>
#include <QJsonDocument>
#include <QRegularExpression>
#include <algorithm>

namespace zml::agent::detail::resources {
bool sourceAvailable(const QString &id, ResourceKind kind) {
  return id == "curseforge" ? CurseForgeSource::available()
                            : id == "modrinth" && kind != ResourceKind::World;
}

namespace {
using Code = ModSourceError::Code;
template <class T> using Result = std::expected<T, QJsonObject>;

template <class T>
Result<T> await(QFuture<std::expected<T, ModSourceError>> request,
                std::stop_token token) {
  QEventLoop loop;
  QFutureWatcher<std::expected<T, ModSourceError>> watcher;
  QObject::connect(&watcher, &QFutureWatcherBase::finished, &loop,
                   &QEventLoop::quit);
  watcher.setFuture(request);
  std::stop_callback stop(token, [&loop] {
    QMetaObject::invokeMethod(&loop, &QEventLoop::quit, Qt::QueuedConnection);
  });
  if (!request.isFinished() && !token.stop_requested())
    loop.exec();
  if (token.stop_requested() || !request.isFinished() || request.isCanceled() ||
      !request.resultCount())
    return std::unexpected(mods::sourceError(Code::Network));
  auto response = request.result();
  if (!response)
    return std::unexpected(mods::sourceError(response.error().code));
  return std::move(*response);
}

std::unique_ptr<ModSource> api(const QString &source) {
  if (source == "curseforge")
    return std::make_unique<CurseForgeSource>();
  return std::make_unique<ModrinthSource>();
}

bool cursorOk(const QString &cursor) {
  static const QRegularExpression page(R"(\A(?:0|[1-9][0-9]{0,5})?\z)");
  return page.match(cursor).hasMatch();
}
bool nextOk(const QString &cursor, const QString &next) {
  return next.isEmpty() || (cursorOk(next) && next.toInt() > cursor.toInt());
}
bool safeLabel(const QString &value) {
  return mods::singleLine(value) && value.isValidUtf16() &&
         publicLabel(value, 256) == value;
}

bool usable(const ModFile &file) {
  if (!ResourceZip::validName(file.fileName) || !safeLabel(file.fileName) ||
      !file.fileName.endsWith(".zip", Qt::CaseInsensitive) ||
      file.fileName.startsWith('.') || file.fileName.toUtf8().size() > 178 ||
      file.size <= 0 || file.size > 4LL * 1024 * 1024 * 1024 ||
      file.urls.isEmpty())
    return false;
  static const QRegularExpression hex(R"(\A[0-9a-f]+\z)");
  bool hasDigest = false;
  for (auto it = file.hashes.cbegin(); it != file.hashes.cend(); ++it) {
    const int n = it.key() == "sha512"   ? 128
                  : it.key() == "sha256" ? 64
                  : it.key() == "sha1"   ? 40
                                         : 0;
    if (!n)
      continue;
    if (it->size() != n || !hex.match(*it).hasMatch())
      return false;
    hasDigest = true;
  }
  return hasDigest && std::ranges::all_of(file.urls, [](const QUrl &url) {
           return url.isValid() && url.scheme() == "https" &&
                  !url.host().isEmpty() && !url.path().isEmpty() &&
                  !url.path().endsWith('/') && !url.hasFragment() &&
                  url.userInfo().isEmpty();
         });
}

// 只按相同来源和项目/发布精确匹配。没有索引证据时不能断言资源或前置不存在。
QJsonObject relationships(const Target &target, const ModRelease &release,
                          int offset,
                          const QList<InstalledModRecord> &records) {
  const bool indexed = mods::indexMatches(target, records);
  QJsonObject result{{"known", release.dependencies.has_value()},
                     {"modIndexCurrent", indexed}};
  if (!release.dependencies)
    return result;
  QJsonArray rows;
  int required = 0, unverified = 0, conflict = 0, i = 0;
  for (const auto &dep : *release.dependencies) {
    const auto ref = dep.target.value_or(ModRef{});
    bool exact = false, disabled = false, different = false;
    if (indexed && dep.target) {
      for (const auto &record : records) {
        if (record.sourceId != ref.sourceId ||
            (!ref.projectId.isEmpty() && record.projectId != ref.projectId))
          continue;
        if (!ref.releaseId.isEmpty() && ref.releaseId != record.releaseId) {
          different |= !ref.projectId.isEmpty() && record.enabled;
          continue;
        }
        exact |= record.enabled;
        disabled |= !record.enabled;
      }
    }
    if (dep.kind == ModDependency::Kind::Required) {
      ++required;
      if (!exact)
        ++unverified;
    }
    if (dep.kind == ModDependency::Kind::Incompatible && exact)
      ++conflict;
    if (i++ < offset || rows.size() >= 16)
      continue;
    QJsonObject row{{"kind", mods::relationName(dep.kind)},
                    {"indexedMod", exact       ? "enabled"
                                   : disabled  ? "disabled"
                                   : different ? "otherRelease"
                                               : "unverified"}};
    if (!ref.projectId.isEmpty())
      row["projectId"] = ref.projectId;
    if (!ref.releaseId.isEmpty())
      row["releaseId"] = ref.releaseId;
    rows.append(row);
  }
  result["items"] = rows;
  result["total"] = i;
  result["required"] = required;
  result["unverifiedRequired"] = unverified;
  result["enabledConflicts"] = conflict;
  if (offset + rows.size() < i)
    result["nextOffset"] = offset + rows.size();
  return result;
}

QString fileRef(const ModRef &ref, const ModFile &file) {
  QJsonObject hashes;
  for (auto it = file.hashes.begin(); it != file.hashes.end(); ++it)
    hashes.insert(it.key(), *it);
  return digest(QJsonDocument(QJsonArray{ref.sourceId, ref.projectId,
                                         ref.releaseId, file.fileName,
                                         file.size, hashes})
                    .toJson(QJsonDocument::Compact))
      .left(24);
}

bool compatible(const Target &target, ResourceKind kind, const ModRef &ref,
                const ModRelease &release) {
  return release.minecraftVersions.contains(target.spec.minecraftVersion) &&
         (kind != ResourceKind::DataPack || ref.sourceId != "modrinth" ||
          release.loaders.contains("datapack"));
}

bool validRelease(const QString &id, const ModRelease &release) {
  if (!mods::validId(id, release.releaseId) ||
      !mods::singleLine(release.version) || release.files.size() > 128 ||
      release.minecraftVersions.size() > 1024 || release.loaders.size() > 256 ||
      (release.dependencies && release.dependencies->size() > 1024))
    return false;
  if (release.dependencies)
    for (const auto &dep : *release.dependencies) {
      if (!dep.target)
        continue;
      const auto &ref = *dep.target;
      if (ref.sourceId != id ||
          (ref.projectId.isEmpty() && ref.releaseId.isEmpty()) ||
          (!ref.projectId.isEmpty() && !mods::validId(id, ref.projectId)) ||
          (!ref.releaseId.isEmpty() && !mods::validId(id, ref.releaseId)))
        return false;
    }
  return true;
}

Result<ModInfo> lookup(const Target &target, const ModRef &ref,
                       ResourceKind kind, const QString &cursor,
                       std::stop_token token) {
  const auto &id = ref.sourceId;
  const bool exact = !ref.releaseId.isEmpty();
  if (!mods::validId(id, ref.projectId) ||
      (exact && (!cursor.isEmpty() || !mods::validId(id, ref.releaseId))) ||
      !cursorOk(cursor) || !mods::validVersion(target.spec.minecraftVersion) ||
      !current(target, token))
    return std::unexpected(mods::sourceError(Code::InvalidQuery));
  if (!sourceAvailable(id, kind))
    return std::unexpected(mods::sourceError(Code::AccessDenied));
  const ModFilter filter{
      exact ? QString{} : target.spec.minecraftVersion, {}, kind};
  auto source = api(id);
  auto info = await(source->getModInfo({ref, filter, cursor}), token);
  if (!info)
    return info;
  if (info->project.kind != kind || info->project.ref.sourceId != id ||
      info->project.ref.projectId != ref.projectId ||
      !nextOk(cursor, info->nextCursor) || info->releases.size() > 50 ||
      (exact && (info->releases.size() != 1 ||
                 info->releases.first().releaseId != ref.releaseId ||
                 !info->nextCursor.isEmpty())) ||
      !current(target, token) || !sourceAvailable(id, kind))
    return std::unexpected(mods::sourceError(Code::InvalidData));
  QSet<QString> ids;
  for (const auto &item : std::as_const(info->releases)) {
    if (!validRelease(id, item) || ids.contains(item.releaseId))
      return std::unexpected(mods::sourceError(Code::InvalidData));
    ids.insert(item.releaseId);
  }
  return info;
}

QJsonObject releaseRow(const Target &target, ResourceKind kind,
                       const ModRef &ref, const ModRelease &item) {
  const bool fits = compatible(target, kind, ref, item);
  return {{"projectId", ref.projectId},
          {"releaseId", item.releaseId},
          {"version", publicLabel(item.version)},
          {"channel", mods::channelName(item.channel)},
          {"compatible", fits},
          {"downloadable", fits && std::ranges::any_of(item.files, usable)},
          {"dependenciesKnown", item.dependencies.has_value()}};
}
} // namespace

QJsonObject catalog(const Target &target, const QJsonObject &args,
                    std::stop_token token) {
  const auto id = args["source"].toString("modrinth");
  const auto query = args["query"].toString().trimmed();
  const ModRef ref{id, args["projectId"].toString(),
                   args["releaseId"].toString()};
  const auto cursor = args["cursor"].toString();
  const bool exact = args.contains("releaseId");
  const auto kind = args["kind"].toString();
  const auto type = kind == "resources"   ? ResourceKind::ResourcePack
                    : kind == "shaders"   ? ResourceKind::ShaderPack
                    : kind == "datapacks" ? ResourceKind::DataPack
                                          : ResourceKind::World;
  static const QRegularExpression keyword(
      QStringLiteral(R"(\A[\p{L}\d][\p{L}\d_ .+-]{0,47}\z)"));
  if (args.contains("query") == args.contains("projectId") ||
      (args.contains("query") &&
       (!keyword.match(query).hasMatch() || sensitive(query))) ||
      (exact && (!mods::validId(id, ref.releaseId) || ref.projectId.isEmpty() ||
                 args.contains("cursor"))) ||
      (!exact && args.contains("offset")) || !cursorOk(cursor) ||
      !mods::validVersion(target.spec.minecraftVersion) ||
      !current(target, token))
    return mods::sourceError(Code::InvalidQuery);
  if (!sourceAvailable(id, type))
    return mods::sourceError(Code::AccessDenied);

  QJsonObject out{{"source", id},
                  {"kind", kind},
                  {"minecraft", target.spec.minecraftVersion},
                  {"previewOnly", true}};
  QJsonArray rows;
  if (!query.isEmpty()) {
    auto source = api(id);
    const auto page =
        await(source->search(
                  {query, {target.spec.minecraftVersion, {}, type}, cursor}),
              token);
    if (!page)
      return page.error();
    if (!nextOk(cursor, page->nextCursor) || page->projects.size() > 50)
      return mods::sourceError(Code::InvalidData);
    for (const auto &entry : page->projects) {
      if (entry.ref.sourceId != id || entry.kind != type ||
          !mods::validId(id, entry.ref.projectId))
        return mods::sourceError(Code::InvalidData);
      rows.append(QJsonObject{{"projectId", entry.ref.projectId},
                              {"name", publicLabel(entry.name)}});
    }
    out["projects"] = rows;
    if (!page->nextCursor.isEmpty())
      out["nextCursor"] = page->nextCursor;
  } else {
    const auto info = lookup(target, ref, type, cursor, token);
    if (!info)
      return info.error();
    out["name"] = publicLabel(info->project.name);
    if (!exact) {
      for (const auto &item : info->releases)
        if (compatible(target, type, ref, item))
          rows.append(releaseRow(target, type, ref, item));
      out["releases"] = rows;
      if (!info->nextCursor.isEmpty())
        out["nextCursor"] = info->nextCursor;
    } else {
      const auto &item = info->releases.first();
      auto result = releaseRow(target, type, ref, item);
      const int offset = args["offset"].toInt();
      auto deps = relationships(target, item, offset,
                                target.index.records(ModScope::All));
      int files = 0;
      for (const auto &file : item.files) {
        if (!usable(file))
          continue;
        if (files++ < offset || rows.size() >= 16)
          continue;
        rows.append(QJsonObject{{"fileRef", fileRef(ref, file)},
                                {"bytes", file.size},
                                {"primary", file.primary},
                                {"name", publicLabel(file.fileName)}});
      }
      result["files"] = rows;
      result["fileCount"] = files;
      result["dependencies"] = deps;
      result["requiresShaderLoader"] = type == ResourceKind::ShaderPack;
      result["checksGameSelection"] = false;
      result["zipContentsVerified"] = false;
      if (files > offset + rows.size() || deps.contains("nextOffset"))
        out["nextOffset"] = offset + 16;
      out["release"] = result;
    }
  }
  if (!current(target, token) || !sourceAvailable(id, type))
    return mods::sourceError(Code::InvalidQuery);
  return out;
}

Result<Selection> select(const Target &target, ResourceKind kind,
                         const QJsonObject &args, std::stop_token token) {
  const ModRef ref{args["source"].toString("modrinth"),
                   args["projectId"].toString(), args["releaseId"].toString()};
  const auto key = args["fileRef"].toString();
  if (!mods::validId(ref.sourceId, ref.releaseId) ||
      (args.contains("fileRef") && key.size() != 24))
    return std::unexpected(mods::sourceError(Code::InvalidQuery));
  const auto info = lookup(target, ref, kind, {}, token);
  if (!info)
    return std::unexpected(info.error());
  const auto &item = info->releases.first();
  if (!compatible(target, kind, ref, item) || !safeLabel(info->project.name) ||
      !safeLabel(item.version) || info->project.name.trimmed().isEmpty())
    return std::unexpected(error(QCoreApplication::translate(
        "Agent", "项目、发布或游戏版本不匹配，请重新核对资源。")));
  const ModFile *selected = nullptr;
  for (const auto &file : item.files) {
    if (!usable(file) || (!key.isEmpty() && fileRef(ref, file) != key))
      continue;
    if (selected)
      return std::unexpected(error(QCoreApplication::translate(
          "Agent",
          "请先查询精确发布，使用唯一的 fileRef 选择一个 ZIP 文件。")));
    selected = &file;
  }
  if (!selected)
    return std::unexpected(error(QCoreApplication::translate(
        "Agent", "找不到有分发许可和校验值的指定 ZIP 文件。")));

  // 发布标识、文件及依赖均绑定在审批内容里。短时签名只取复核得到的值。
  const auto records = target.index.records(ModScope::All);
  const auto deps = relationships(target, item, 0, records);
  QJsonArray declarations;
  if (item.dependencies)
    for (const auto &dep : *item.dependencies) {
      const auto id = dep.target.value_or(ModRef{});
      declarations.append(QJsonArray{int(dep.kind), id.sourceId, id.projectId,
                                     id.releaseId, dep.fileName});
    }
  QJsonArray routes;
  for (const auto &url : selected->urls)
    routes.append(url.toString(QUrl::RemoveQuery | QUrl::FullyEncoded));
  const QJsonArray binding{info->project.name,
                           item.version,
                           int(item.channel),
                           QJsonArray::fromStringList(item.minecraftVersions),
                           QJsonArray::fromStringList(item.loaders),
                           item.publishedAt.toUTC().toString(Qt::ISODateWithMs),
                           fileRef(ref, *selected),
                           selected->primary,
                           routes,
                           deps,
                           declarations};
  const auto evidence =
      digest(QJsonDocument(binding).toJson(QJsonDocument::Compact)).toLatin1();
  return Selection{ref,
                   *selected,
                   info->project.name,
                   item.version,
                   item.channel,
                   deps,
                   evidence,
                   deps["total"].toInt() ? std::optional(records)
                                         : std::nullopt};
}
} // namespace zml::agent::detail::resources
