#include "ModSource/ModrinthSource.hpp"
#include "ApiRequest_p.hpp"
#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonObject>
#include <QMutex>
#include <QNetworkReply>
#include <QPromise>
#include <QRegularExpression>
#include <algorithm>
#include <limits>
#include <memory>

namespace {
constexpr auto source = "modrinth";
#ifdef ZML_RESOURCE_TESTS
quint16 fixturePort = 0;
#endif
constexpr int pageSize = 20;
using Code = ModSourceError::Code;
template <class T> using Result = std::expected<T, ModSourceError>;

auto error(Code code, QString message) {
  return std::unexpected(ModSourceError{code, std::move(message)});
}

template <class T> auto makePromise() {
  auto promise = std::make_shared<QPromise<Result<T>>>();
  promise->start();
  return promise;
}

template <class T>
void finish(const std::shared_ptr<QPromise<Result<T>>> &promise,
            std::type_identity_t<Result<T>> result) {
  promise->addResult(std::move(result));
  promise->finish();
}

bool isLoopbackHost(const QString &host) {
  const auto lower = host.toLower();
  return lower == QStringLiteral("localhost") ||
         lower == QStringLiteral("127.0.0.1") ||
         lower == QStringLiteral("::1");
}

bool validBaseUrl(const QUrl &url) {
  if (!url.isValid() || url.host().isEmpty())
    return false;
  if (url.scheme() == QStringLiteral("https"))
    return true;
  // 仅允许本地回环地址使用 http，便于本地代理或自动化测试。
  return url.scheme() == QStringLiteral("http") && isLoopbackHost(url.host());
}

QUrl normalizedBaseUrl(QUrl url) {
  QString path = url.path();
  if (!path.endsWith('/')) {
    path.append('/');
    url.setPath(path);
  }
  url.setQuery(QString{});
  url.setFragment(QString{});
  return url;
}

ModrinthMirror normalizedMirror(ModrinthMirror mirror) {
  mirror.apiBase = normalizedBaseUrl(mirror.apiBase);
  if (!mirror.cdnBase.isEmpty())
    mirror.cdnBase = normalizedBaseUrl(mirror.cdnBase);
  return mirror;
}

QUrl rewriteCdnUrl(const QUrl &original, const ModrinthMirror &mirror) {
  if (!original.isValid() || mirror.cdnBase.isEmpty())
    return {};
  if (original.host().compare(QStringLiteral("cdn.modrinth.com"),
                              Qt::CaseInsensitive) != 0)
    return {};
  if (mirror.cdnBase.host().compare(QStringLiteral("cdn.modrinth.com"),
                                    Qt::CaseInsensitive) == 0 &&
      mirror.cdnBase.path() == QStringLiteral("/"))
    return {};
  QString relativePath = original.path(QUrl::FullyEncoded);
  while (relativePath.startsWith('/'))
    relativePath.remove(0, 1);
  QUrl rewritten = mirror.cdnBase;
  rewritten.setPath(mirror.cdnBase.path(QUrl::FullyEncoded) + relativePath,
                    QUrl::StrictMode);
  if (original.hasQuery())
    rewritten.setQuery(original.query(QUrl::FullyEncoded), QUrl::StrictMode);
  return rewritten.isValid() ? rewritten : QUrl{};
}

QMutex &defaultMirrorMutex() {
  static QMutex mutex;
  return mutex;
}

ModrinthMirror &storedDefaultMirror() {
  static ModrinthMirror mirror = ModrinthSource::officialMirror();
  return mirror;
}

int offsetOf(const QString &cursor) {
  if (cursor.isEmpty())
    return 0;
  bool ok = false;
  const int offset = cursor.toInt(&ok);
  return ok && offset >= 0 &&
                 offset <= std::numeric_limits<int>::max() - pageSize
             ? offset
             : -1;
}

bool validId(const QString &id) {
  static const QRegularExpression pattern(
      QStringLiteral(R"(\A[A-Za-z0-9_-]+\z)"));
  return pattern.match(id).hasMatch();
}

QStringList strings(const QJsonValue &array) {
  QStringList values;
  for (const auto &value : array.toArray())
    if (value.isString())
      values.append(value.toString());
  return values;
}

QString projectType(ResourceKind kind) {
  switch (kind) {
  case ResourceKind::Mod: return "mod";
  case ResourceKind::Modpack: return "modpack";
  case ResourceKind::ResourcePack: return "resourcepack";
  case ResourceKind::ShaderPack: return "shader";
  case ResourceKind::DataPack: return "datapack";
  case ResourceKind::World: return {};
  }
  return {};
}

bool matchesPackType(const QJsonObject &project, ResourceKind kind) {
  return kind != ResourceKind::Modpack || !project.contains("project_type") ||
         project["project_type"] == "modpack";
}

ModSummary summary(const QJsonObject &object, const QString &id,
                   const ModrinthMirror &mirror, ResourceKind kind) {
  ModSummary result;
  result.ref = {source, id, {}};
  result.name = object["title"].toString();
  result.summary = object["description"].toString();
  const QUrl icon(object["icon_url"].toString());
  const QUrl mirroredIcon = rewriteCdnUrl(icon, mirror);
  result.iconUrl = mirroredIcon.isValid() ? mirroredIcon : icon;
  result.kind = kind;
  result.projectUrl = QUrl("https://modrinth.com/" + projectType(kind) + '/' + id);
  return result;
}

Result<ModRelease> release(const QJsonObject &object, const QString &project,
                           const ModrinthMirror &mirror) {
  ModRelease result;
  result.releaseId = object["id"].toString();
  if (!validId(result.releaseId) ||
      object["project_id"].toString() != project || !object["files"].isArray())
    return error(Code::InvalidData, QCoreApplication::translate("ModSource", "Modrinth 返回了无效的发布版本。"));

  result.version = object["version_number"].toString();
  result.minecraftVersions = strings(object["game_versions"]);
  result.loaders = strings(object["loaders"]);
  result.publishedAt = QDateTime::fromString(
      object["date_published"].toString(), Qt::ISODateWithMs);
  const auto channel = object["version_type"].toString();
  if (channel == "release")
    result.channel = ModRelease::Channel::Stable;
  else if (channel == "beta")
    result.channel = ModRelease::Channel::Beta;
  else if (channel == "alpha")
    result.channel = ModRelease::Channel::Alpha;

  for (const auto &value : object["files"].toArray()) {
    const auto entry = value.toObject();
    ModFile file;
    file.fileName = entry["filename"].toString();
    if (file.fileName.isEmpty())
      return error(Code::InvalidData, QCoreApplication::translate("ModSource", "Modrinth 返回的文件缺少文件名。"));
    file.size = entry["size"].toInteger(-1);
    file.primary = entry["primary"].toBool();
    const QUrl url(entry["url"].toString(), QUrl::StrictMode);
    if (validBaseUrl(url)) {
      const QUrl mirrored = rewriteCdnUrl(url, mirror);
      if (mirrored.isValid() && mirrored != url) {
        file.urls.append(mirrored);
        if (mirror.fallbackToOfficial)
          file.urls.append(url);
      } else {
        file.urls.append(url);
      }
    }
    const auto hashes = entry["hashes"].toObject();
    for (auto it = hashes.constBegin(); it != hashes.constEnd(); ++it)
      if (it.value().isString())
        file.hashes.insert(it.key().toLower(), it.value().toString().toLower());
    result.files.append(std::move(file));
  }

  if (object["dependencies"].isArray()) {
    result.dependencies.emplace();
    for (const auto &value : object["dependencies"].toArray()) {
      if (!value.isObject())
        return error(Code::InvalidData, QCoreApplication::translate("ModSource", "Modrinth 返回了无效的依赖。"));
      const auto entry = value.toObject();
      ModDependency dep;
      const auto kind = entry["dependency_type"].toString();
      if (kind == "required")
        dep.kind = ModDependency::Kind::Required;
      else if (kind == "optional")
        dep.kind = ModDependency::Kind::Optional;
      else if (kind == "incompatible")
        dep.kind = ModDependency::Kind::Incompatible;
      else if (kind == "embedded")
        dep.kind = ModDependency::Kind::Embedded;
      auto id = entry["project_id"].toString();
      auto version = entry["version_id"].toString();
      if (!id.isEmpty() || !version.isEmpty())
        dep.target = ModRef{source, std::move(id), std::move(version)};
      dep.fileName = entry["file_name"].toString();
      result.dependencies->append(std::move(dep));
    }
  }
  return result;
}
} // namespace

ModrinthMirror ModrinthSource::officialMirror() {
  return {QStringLiteral("official"),
          QCoreApplication::translate("ModSource", "Modrinth 官方"),
          zml::sources::apiBase(zml::sources::Platform::Modrinth, false),
          QUrl(QStringLiteral("https://cdn.modrinth.com/")),
          true};
}

QList<ModrinthMirror> ModrinthSource::builtinMirrors() {
  return {officialMirror(),
          {QStringLiteral("mcim"),
           QCoreApplication::translate("ModSource", "MCIM 镜像"),
           zml::sources::apiBase(zml::sources::Platform::Modrinth, true),
           QUrl(QStringLiteral("https://mod.mcimirror.top/")),
           true}};
}

std::optional<ModrinthMirror> ModrinthSource::findMirror(const QString &id) {
  for (const auto &mirror : builtinMirrors()) {
    if (mirror.id.compare(id.trimmed(), Qt::CaseInsensitive) == 0)
      return mirror;
  }
  return std::nullopt;
}

bool ModrinthSource::isValidMirror(const ModrinthMirror &mirror) {
  if (!validBaseUrl(mirror.apiBase))
    return false;
  if (!mirror.cdnBase.isEmpty() && !validBaseUrl(mirror.cdnBase))
    return false;
  return true;
}

ModrinthMirror ModrinthSource::defaultMirror() {
  QMutexLocker lock(&defaultMirrorMutex());
  return storedDefaultMirror();
}

bool ModrinthSource::setDefaultMirror(ModrinthMirror mirror) {
  if (!isValidMirror(mirror))
    return false;
  QMutexLocker lock(&defaultMirrorMutex());
  storedDefaultMirror() = normalizedMirror(std::move(mirror));
  return true;
}

bool ModrinthSource::setDefaultMirrorById(const QString &id) {
  const auto found = findMirror(id);
  return found && setDefaultMirror(*found);
}

#ifdef ZML_RESOURCE_TESTS
void ModrinthSource::setFixturePort(quint16 port) { fixturePort = port; }
#endif

ModrinthSource::ModrinthSource() : ModrinthSource(defaultMirror()) {
  followRoutes = activeMirror.apiBase == officialMirror().apiBase &&
                 activeMirror.cdnBase == officialMirror().cdnBase;
}

ModrinthSource::ModrinthSource(ModrinthMirror mirror)
    : activeMirror(isValidMirror(mirror) ? normalizedMirror(std::move(mirror))
                                         : officialMirror()) {}

void ModrinthSource::clearCache() {
  cachedProjectId.clear();
  projectCache = {};
  versionsRequest.clear();
  versionsCache = {};
}

bool ModrinthSource::setMirror(ModrinthMirror mirror) {
  if (!isValidMirror(mirror))
    return false;
  followRoutes = false;
  activeMirror = normalizedMirror(std::move(mirror));
  clearCache();
  return true;
}

bool ModrinthSource::setMirrorById(const QString &id) {
  const auto found = findMirror(id);
  return found && setMirror(*found);
}

void ModrinthSource::get(const QString &path, const QUrlQuery &query,
                         std::function<void(Response)> done) {
  using namespace zml::sources;
  QList<ApiEndpoint> requests;
  if (followRoutes) {
    const auto ids = Routes::enabled(Platform::Modrinth);
    for (const auto &id : ids) {
      auto base = apiBase(Platform::Modrinth, id == "mcim");
#ifdef ZML_RESOURCE_TESTS
      if (!fixturePort)
        return done(error(Code::Network, QStringLiteral("未配置本地模拟服务。")));
      base.setScheme("http");
      base.setHost("127.0.0.1");
      base.setPort(fixturePort);
#endif
      requests.append(apiRequest(base, path, query, id == "mcim"));
    }
  } else {
    requests.append(apiRequest(activeMirror.apiBase, path, query, activeMirror.id == "mcim"));
  }
  send(network, requests, {}, 32 * 1024 * 1024,
       [done = std::move(done)](int status, bool ok, QJsonDocument json) {
        if (status == 404)
          return done(error(Code::NotFound, QCoreApplication::translate("ModSource", "Modrinth 上找不到该项目或版本。")));
        if (status == 401 || status == 403)
          return done(error(Code::AccessDenied, QCoreApplication::translate("ModSource", "Modrinth 拒绝了请求。")));
        if (status == 429)
          return done(
              error(Code::RateLimited, QCoreApplication::translate("ModSource", "Modrinth 请求过于频繁，请稍后重试。")));
        if (status == 400)
          return done(error(Code::InvalidQuery, QCoreApplication::translate("ModSource", "Modrinth 拒绝了查询参数。")));
        if (!ok || status != 200)
          return done(error(Code::Network, QCoreApplication::translate("ModSource", "Modrinth 请求失败（HTTP %1）。").arg(status)));
        if (json.isNull())
          return done(error(Code::InvalidData, QCoreApplication::translate("ModSource", "Modrinth 返回了无效数据。")));
        done(std::move(json));
      });
}

QFuture<Result<ModSearchPage>> ModrinthSource::search(ModSearchQuery query) {
  auto promise = makePromise<ModSearchPage>();
  auto future = promise->future();
  const int offset = offsetOf(query.cursor);
  if (offset < 0) {
    finish(promise, error(Code::InvalidQuery, QCoreApplication::translate("ModSource", "无效的搜索分页位置。")));
    return future;
  }
  const auto kind = query.filter.kind;
  const auto type = projectType(kind);
  if (type.isEmpty()) {
    finish(promise, error(Code::InvalidQuery, QCoreApplication::translate("ModSource", "地图请使用 CurseForge 或在实例中导入本地 ZIP。")));
    return future;
  }
  QJsonArray facets{QJsonArray{"project_type:" + type}};
  if (!query.filter.minecraftVersion.isEmpty())
    facets.append(QJsonArray{"versions:" + query.filter.minecraftVersion});
  if (query.filter.filtersLoader())
    facets.append(QJsonArray{"categories:" + query.filter.loader});
  QUrlQuery params;
  params.addQueryItem("query", query.keyword);
  params.addQueryItem("facets", QString::fromUtf8(QJsonDocument(facets).toJson(
                                    QJsonDocument::Compact)));
  params.addQueryItem("limit", QString::number(pageSize));
  params.addQueryItem("offset", QString::number(offset));
  const auto mirrorSnapshot = activeMirror;
  get("search", params, [promise, offset, mirrorSnapshot, kind](Response response) {
    if (!response)
      return finish(promise, std::unexpected(response.error()));
    const auto object = response->object();
    if (!object["hits"].isArray())
      return finish(
          promise, error(Code::InvalidData, QCoreApplication::translate("ModSource", "Modrinth 返回了无效的搜索结果。")));
    ModSearchPage page;
    for (const auto &hit : object["hits"].toArray()) {
      const auto entry = hit.toObject();
      const auto id = entry["project_id"].toString();
      if (!validId(id))
        return finish(promise, error(Code::InvalidData,
                                     QCoreApplication::translate("ModSource", "Modrinth 返回了无效的项目 ID。")));
      if (!matchesPackType(entry, kind))
        return finish(promise, error(Code::InvalidData,
                                     QCoreApplication::translate("ModSource", "Modrinth 返回了无效的项目信息。")));
      page.projects.append(summary(entry, id, mirrorSnapshot, kind));
    }
    const auto next = offset + page.projects.size();
    if (!page.projects.isEmpty() && next < object["total_hits"].toInteger())
      page.nextCursor = QString::number(next);
    finish(promise, std::move(page));
  });
  return future;
}

QFuture<Result<ModInfo>> ModrinthSource::getModInfo(ModInfoQuery query) {
  auto promise = makePromise<ModInfo>();
  auto future = promise->future();
  if (followRoutes) {
    const auto ids = zml::sources::Routes::enabled(zml::sources::Platform::Modrinth);
    if (cachedRoutes != ids) {
      clearCache();
      cachedRoutes = ids;
    }
  }
  const auto &ref = query.ref;
  const auto offset = offsetOf(query.cursor);
  const bool exact = !ref.releaseId.isEmpty();
  if (ref.sourceId != source || offset < 0 || projectType(query.filter.kind).isEmpty() ||
      (!ref.projectId.isEmpty() && !validId(ref.projectId)) ||
      (exact ? !validId(ref.releaseId) || !query.cursor.isEmpty() ||
                   !query.filter.minecraftVersion.isEmpty() ||
                   !query.filter.loader.isEmpty()
             : ref.projectId.isEmpty())) {
    finish(promise,
           error(Code::InvalidQuery, QCoreApplication::translate("ModSource", "无效的 Modrinth 项目或版本查询。")));
    return future;
  }

  const auto mirrorSnapshot = activeMirror;
  const auto loadProject = [this, promise, filter = query.filter, offset,
                            mirrorSnapshot](const QString &id,
                                            std::optional<ModRelease> version) {
    auto completeProject = [this, promise, filter, offset, mirrorSnapshot,
                            requestedId = id, version = std::move(version)](Response response) mutable {
      if (!response)
        return finish(promise, std::unexpected(response.error()));
      const auto project = response->object();
      const auto id = project["id"].toString();
      if (!validId(id) || !matchesPackType(project, filter.kind) ||
          (filter.kind == ResourceKind::Modpack && id != requestedId))
        return finish(promise, error(Code::InvalidData,
                                     QCoreApplication::translate("ModSource", "Modrinth 返回了无效的项目信息。")));
      cachedProjectId = id;
      projectCache = *response;
      ModInfo info;
      info.project = summary(project, id, mirrorSnapshot, filter.kind);
      info.description = project["body"].toString();
      if (version) {
        info.releases.append(std::move(*version));
        return finish(promise, std::move(info));
      }
      QUrlQuery params;
      QString loader;
      if (filter.filtersLoader())
        loader = filter.loader;
      else if (filter.kind == ResourceKind::DataPack)
        loader = "datapack"; // 同一个项目可能同时发布 JAR 和数据包。
      for (const auto &[key, value] :
           {std::pair{"game_versions", filter.minecraftVersion},
            std::pair{"loaders", loader}}) {
        if (!value.isEmpty())
          params.addQueryItem(
              key, QString::fromUtf8(QJsonDocument(QJsonArray{value})
                                         .toJson(QJsonDocument::Compact)));
      }
      const auto path = "project/" + id + "/version";
      QUrl key(path);
      key.setQuery(params);
      auto complete = [this, promise, id, offset, key, mirrorSnapshot,
                       info = std::move(info)](Response versions) mutable {
        if (!versions)
          return finish(promise, std::unexpected(versions.error()));
        if (!versions->isArray())
          return finish(promise, error(Code::InvalidData,
                                       QCoreApplication::translate("ModSource", "Modrinth 返回了无效的版本列表。")));
        versionsRequest = key;
        versionsCache = *versions;
        const auto entries = versions->array();
        const auto end = std::min<qsizetype>(entries.size(), offset + pageSize);
        for (auto i = qsizetype(offset); i < end; ++i) {
          auto parsed = release(entries.at(i).toObject(), id, mirrorSnapshot);
          if (!parsed)
            return finish(promise, std::unexpected(parsed.error()));
          info.releases.append(std::move(*parsed));
        }
        if (end < entries.size())
          info.nextCursor = QString::number(end);
        finish(promise, std::move(info));
      };
      if (offset && key == versionsRequest)
        complete(versionsCache);
      else
        get(path, params, std::move(complete));
    };
    if (offset && cachedProjectId == id)
      completeProject(projectCache);
    else
      get("project/" + id, {}, std::move(completeProject));
  };

  if (!exact) {
    loadProject(ref.projectId, std::nullopt);
  } else {
    get("version/" + ref.releaseId, {},
        [promise, ref, mirrorSnapshot, loadProject](Response response) {
          if (!response)
            return finish(promise, std::unexpected(response.error()));
          const auto object = response->object();
          const auto project = object["project_id"].toString();
          if (!validId(project) || object["id"].toString() != ref.releaseId)
            return finish(promise, error(Code::InvalidData,
                                         QCoreApplication::translate("ModSource", "Modrinth 返回了无效的版本信息。")));
          if (!ref.projectId.isEmpty() && ref.projectId != project)
            return finish(promise,
                          error(Code::NotFound, QCoreApplication::translate("ModSource", "该版本不属于指定项目。")));
          auto version = release(object, project, mirrorSnapshot);
          if (!version)
            return finish(promise, std::unexpected(version.error()));
          loadProject(project, std::move(*version));
        });
  }
  return future;
}

QFuture<Result<ModRef>> ModrinthSource::archiveVersion(const QString &sha512) {
  auto promise = makePromise<ModRef>();
  auto future = promise->future();
  static const QRegularExpression digest(QStringLiteral(R"(\A[0-9a-f]{128}\z)"));
  if (!digest.match(sha512).hasMatch()) {
    finish(promise, error(Code::InvalidQuery, QCoreApplication::translate("ModSource", "无效的整合包摘要。")));
    return future;
  }
  QUrlQuery params;
  params.addQueryItem("algorithm", "sha512");
  get("version_file/" + sha512, params, [promise, sha512](Response response) {
    if (!response)
      return finish(promise, std::unexpected(response.error()));
    const auto obj = response->object();
    const auto project = obj["project_id"].toString();
    const auto version = obj["id"].toString();
    if (validId(project) && validId(version)) {
      for (const auto &entry : obj["files"].toArray()) {
        const auto file = entry.toObject();
        if (file["filename"].toString().endsWith(".mrpack", Qt::CaseInsensitive) &&
            file["hashes"].toObject()["sha512"].toString().toLower() == sha512)
          return finish(promise, ModRef{source, project, version});
      }
    }
    finish(promise, error(Code::InvalidData, QCoreApplication::translate("ModSource", "原始整合包与来源返回的发布文件不符。")));
  });
  return future;
}

QFuture<Result<QHash<QString, QString>>>
ModrinthSource::projectNames(const QStringList &ids) {
  auto promise = makePromise<QHash<QString, QString>>();
  auto future = promise->future();
  QJsonArray requested;
  for (const auto &id : ids)
    if (validId(id))
      requested.append(id);
  if (requested.isEmpty()) {
    finish(promise, QHash<QString, QString>{});
    return future;
  }
  QUrlQuery params;
  params.addQueryItem("ids", QString::fromUtf8(QJsonDocument(requested).toJson(
                                 QJsonDocument::Compact)));
  get("projects", params, [promise](Response response) {
    if (!response)
      return finish(promise, std::unexpected(response.error()));
    if (!response->isArray())
      return finish(
          promise, error(Code::InvalidData, QCoreApplication::translate("ModSource", "Modrinth 返回了无效的项目列表。")));
    QHash<QString, QString> names;
    for (const auto &value : response->array()) {
      const auto entry = value.toObject();
      const auto id = entry["id"].toString();
      const auto title = entry["title"].toString();
      if (!id.isEmpty() && !title.isEmpty())
        names.insert(id, title);
    }
    finish(promise, std::move(names));
  });
  return future;
}
