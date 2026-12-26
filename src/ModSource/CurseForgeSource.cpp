#include "ModSource/CurseForgeSource.hpp"
#include "ApiRequest_p.hpp"
#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMutex>
#include <QNetworkReply>
#include <QPromise>
#include <QRegularExpression>
#include <algorithm>
#include <memory>

namespace {
using Code = ModSourceError::Code;
template <class T> using Result = std::expected<T, ModSourceError>;
constexpr int minecraftId = 432;
constexpr int pageSize = 20;
constexpr int maxResults = 10000;
constexpr qint64 responseLimit = 16 * 1024 * 1024;

QMutex sessionMutex;
QByteArray sessionKey;
#ifdef ZML_RESOURCE_TESTS
quint16 fixturePort = 0;
#endif

auto error(Code code, const QString &message) {
  return std::unexpected(ModSourceError{code, message});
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

const QHash<ResourceKind, int> classes{{ResourceKind::Mod, 6},
                                       {ResourceKind::ResourcePack, 12},
                                       {ResourceKind::ShaderPack, 6552},
                                       {ResourceKind::DataPack, 6945},
                                       {ResourceKind::World, 17}};
const QHash<QString, int> loaders{
    {"forge", 1}, {"fabric", 4}, {"quilt", 5}, {"neoforge", 6}};

bool validId(const QString &id) {
  const auto number = id.toInt();
  return number > 0 && QString::number(number) == id;
}

Result<QUrlQuery> parameters(const ModFilter &filter, const QString &cursor) {
  const int offset = cursor.isEmpty() ? 0 : cursor.toInt();
  if (offset < 0 || offset >= maxResults ||
      (!cursor.isEmpty() && QString::number(offset) != cursor) ||
      !classes.contains(filter.kind))
    return error(Code::InvalidQuery, QCoreApplication::translate("ModSource", "无效的 CurseForge 分类或分页位置。"));
  QUrlQuery params;
  params.addQueryItem("index", QString::number(offset));
  params.addQueryItem("pageSize",
                      QString::number(qMin(pageSize, maxResults - offset)));
  if (!filter.minecraftVersion.isEmpty())
    params.addQueryItem("gameVersion", filter.minecraftVersion);
  if (filter.kind == ResourceKind::Mod && !filter.loader.isEmpty()) {
    if (!loaders.contains(filter.loader))
      return error(Code::InvalidQuery, QCoreApplication::translate("ModSource", "CurseForge 不支持该加载器筛选。"));
    params.addQueryItem("modLoaderType",
                        QString::number(loaders.value(filter.loader)));
  }
  return params;
}

QString nextPage(const QJsonObject &object, const QString &cursor) {
  const auto page = object["pagination"].toObject();
  const auto count = object["data"].toArray().size();
  const auto next = cursor.toInt() + count;
  if (count > 0 && next < maxResults && next < page["totalCount"].toInteger())
    return QString::number(next);
  return {};
}

bool validUrl(const QUrl &url, const QString &domain) {
  return url.isValid() && url.scheme() == "https" && url.port(443) == 443 &&
         url.userInfo().isEmpty() &&
         (url.host() == domain || url.host().endsWith('.' + domain));
}

Result<ModSummary> project(const QJsonObject &obj) {
  const auto id = obj["id"].toInt();
  const auto classId = obj["classId"].toInt();
  const auto name = obj["name"].toString().trimmed();
  if (obj["gameId"].toInt() != minecraftId || id <= 0 || name.isEmpty() ||
      !classes.values().contains(classId))
    return error(Code::InvalidData, QCoreApplication::translate("ModSource", "CurseForge 项目编号、游戏或分类无效。"));
  ModSummary summary;
  summary.ref = {"curseforge", QString::number(id), {}};
  summary.kind = classes.key(classId);
  summary.name = name;
  summary.summary = obj["summary"].toString();
  const QUrl site(obj["links"].toObject()["websiteUrl"].toString(),
                  QUrl::StrictMode);
  if (validUrl(site, "curseforge.com"))
    summary.projectUrl = site;
  const QUrl icon(obj["logo"].toObject()["thumbnailUrl"].toString(),
                  QUrl::StrictMode);
  if (validUrl(icon, "forgecdn.net"))
    summary.iconUrl = icon;
  return summary;
}

bool distributed(const QJsonObject &obj) {
  // 旧项目可能使用 null（平台默认值），仍必须有API 返回的可用直链。
  const auto flag = obj["allowModDistribution"];
  return (flag.isNull() || flag.toBool()) && obj["isAvailable"].toBool();
}

auto restricted(const ModSummary &summary) {
  return error(
      Code::AccessDenied,
      QCoreApplication::translate("ModSource", "CurseForge 项目 "
                     "%1（%2）未开放第三方分发或已下架。请在官方页面查看。%3")
          .arg(summary.name, summary.ref.projectId,
               summary.projectUrl.toString()));
}

Result<ModRelease> release(const QJsonObject &obj, const ModSummary &summary) {
  const int id = obj["id"].toInt();
  if (id <= 0 || obj["gameId"].toInt() != minecraftId ||
      obj["modId"].toInt() != summary.ref.projectId.toInt() ||
      !obj["gameVersions"].isArray())
    return error(Code::InvalidData,
                 QCoreApplication::translate("ModSource", "CurseForge 文件与请求的项目或游戏不匹配。"));

  ModRelease result;
  result.releaseId = QString::number(id);
  result.version = obj["displayName"].toString();
  result.publishedAt =
      QDateTime::fromString(obj["fileDate"].toString(), Qt::ISODateWithMs);
  switch (obj["releaseType"].toInt()) {
  case 1:
    result.channel = ModRelease::Channel::Stable;
    break;
  case 2:
    result.channel = ModRelease::Channel::Beta;
    break;
  case 3:
    result.channel = ModRelease::Channel::Alpha;
    break;
  }
  for (const auto &tag : obj["gameVersions"].toArray()) {
    const auto name = tag.toString();
    const auto lower = name.toLower();
    if (loaders.contains(lower))
      result.loaders.append(lower);
    else if (!name.isEmpty() && lower != "client" && lower != "server" &&
             !lower.startsWith("java "))
      result.minecraftVersions.append(name);
  }

  ModFile file;
  file.fileName = obj["fileName"].toString();
  file.size = obj["fileLength"].toInteger(-1);
  file.primary = true;
  if (file.fileName.isEmpty() || file.size <= 0)
    return error(Code::InvalidData, QCoreApplication::translate("ModSource", "CurseForge 文件名或大小无效。"));
  if (result.version.isEmpty())
    result.version = file.fileName;
  for (const auto &item : obj["hashes"].toArray()) {
    const auto hash = item.toObject();
    const int algo = hash["algo"].toInt();
    if (algo != 1 && algo != 2)
      continue;
    const auto name =
        algo == 1 ? QStringLiteral("sha1") : QStringLiteral("md5");
    const auto digest = hash["value"].toString().toLower();
    static const QRegularExpression hex(R"(\A[0-9a-f]+\z)");
    if (digest.size() != (algo == 1 ? 40 : 32) ||
        !hex.match(digest).hasMatch() ||
        file.hashes.value(name, digest) != digest)
      return error(Code::InvalidData, QCoreApplication::translate("ModSource", "CurseForge 文件哈希无效或冲突。"));
    file.hashes.insert(name, digest);
  }
  // 禁止从文件 ID、文件名推导 CDN 路径。仅通过校验的直链可以进入下载路由。
  const QUrl url(obj["downloadUrl"].toString(), QUrl::StrictMode);
  const auto status = obj["fileStatus"].toInt();
  // 官方 FileStatus 仅采用 Approved 和
  // Released。可空标记若格式错误则不提供自动下载。
  const auto unset = [](const QJsonValue &flag) {
    return flag.isNull() || flag.isUndefined() ||
           (flag.isBool() && !flag.toBool());
  };
  if (obj["isAvailable"].toBool() && (status == 4 || status == 10) &&
      unset(obj["isServerPack"]) && unset(obj["isEarlyAccessContent"]) &&
      file.hashes.contains("sha1") && validUrl(url, "forgecdn.net"))
    file.urls.append(url);
  result.files.append(std::move(file));

  if (obj["dependencies"].isArray()) {
    result.dependencies.emplace();
    for (const auto &value : obj["dependencies"].toArray()) {
      const auto dep = value.toObject();
      const int projectId = dep["modId"].toInt();
      if (projectId <= 0)
        return error(Code::InvalidData, QCoreApplication::translate("ModSource", "CurseForge 文件依赖的项目 ID 无效。"));
      ModDependency entry;
      entry.target = ModRef{"curseforge", QString::number(projectId), {}};
      switch (dep["relationType"].toInt()) {
      case 1:
      case 6:
        entry.kind = ModDependency::Kind::Embedded;
        break;
      case 2:
        entry.kind = ModDependency::Kind::Optional;
        break;
      case 3:
        entry.kind = ModDependency::Kind::Required;
        break;
      case 5:
        entry.kind = ModDependency::Kind::Incompatible;
        break;
      }
      result.dependencies->append(std::move(entry));
    }
  }
  return result;
}
} // namespace

bool CurseForgeSource::setSessionKey(QByteArray key) {
  if (key.size() > 1024 ||
      std::any_of(key.cbegin(), key.cend(),
                  [](unsigned char c) { return c < 33 || c > 126; }))
    return false;
  QMutexLocker lock(&sessionMutex);
  sessionKey = std::move(key);
  return true;
}

bool CurseForgeSource::configured() {
  QMutexLocker lock(&sessionMutex);
  return !sessionKey.isEmpty();
}

bool CurseForgeSource::available() {
  using namespace zml::sources;
  const auto ids = Routes::enabled(Platform::CurseForge);
  return ids.contains("mcim") || (ids.contains("official") && configured());
}

#ifdef ZML_RESOURCE_TESTS
void CurseForgeSource::setFixturePort(quint16 port) {
  QMutexLocker lock(&sessionMutex);
  fixturePort = port;
}
#endif

void CurseForgeSource::request(const QString &path, const QUrlQuery &params,
                               std::function<void(Response)> done,
                               const QJsonObject &body) {
  using namespace zml::sources;
  QList<ApiEndpoint> requests;
  const auto ids = Routes::enabled(Platform::CurseForge);
  {
    QMutexLocker lock(&sessionMutex);
    for (const auto &id : ids) {
      const bool official = id == "official";
      if (official && sessionKey.isEmpty())
        continue;
      auto base = apiBase(Platform::CurseForge, !official);
#ifdef ZML_RESOURCE_TESTS
      if (!fixturePort)
        continue;
      base.setScheme("http");
      base.setHost("127.0.0.1");
      base.setPort(fixturePort);
#endif
      auto req = apiRequest(base, path, params, !official);
      if (official)
        req.request.setRawHeader("x-api-key", sessionKey);
      requests.append(req);
    }
  }
  if (requests.isEmpty()) {
    if (!available())
      return done(error(Code::AccessDenied, QCoreApplication::translate("ModSource",
          "请在「设置 → 镜像源 → CurseForge」输入获授权的 API 密钥（API Key），或启用镜像。")));
    return done(error(Code::Network, QCoreApplication::translate("ModSource", "没有可用的 CurseForge 来源，请检查镜像源设置。")));
  }
  send(network, requests,
       body.isEmpty() ? QByteArray{} : QJsonDocument(body).toJson(QJsonDocument::Compact),
       responseLimit, [done = std::move(done)](int status, bool ok, QJsonDocument doc) {
        if (status == 401 || status == 403)
          return done(error(
              Code::AccessDenied,
              QCoreApplication::translate("ModSource", "CurseForge 拒绝访问。请检查 API 密钥的权限和项目的分发限制。")));
        if (status == 429)
          return done(error(Code::RateLimited,
                            QCoreApplication::translate("ModSource", "CurseForge 请求过于频繁，请稍后重试。")));
        if (status == 404)
          return done(
              error(Code::NotFound,
                    QCoreApplication::translate("ModSource", "CurseForge 未提供该项目或文件，可能已下架或限制分发。")));
        if (status == 400)
          return done(error(Code::InvalidQuery, QCoreApplication::translate("ModSource", "CurseForge 拒绝了查询参数。")));
        if (status != 200 || !ok)
          return done(error(
              Code::Network,
              QCoreApplication::translate("ModSource",
                  "CurseForge 请求失败（HTTP %1），请检查网络或稍后重试。")
                  .arg(status)));
        if (!doc.isObject())
          return done(error(Code::InvalidData, QCoreApplication::translate("ModSource", "CurseForge 返回了无效数据。")));
        done(doc.object());
      });
}

QFuture<Result<ModSearchPage>> CurseForgeSource::search(ModSearchQuery query) {
  auto promise = makePromise<ModSearchPage>();
  auto future = promise->future();
  auto params = parameters(query.filter, query.cursor);
  if (!params) {
    finish(promise, std::unexpected(params.error()));
    return future;
  }
  params->addQueryItem("gameId", QString::number(minecraftId));
  params->addQueryItem("classId",
                       QString::number(classes.value(query.filter.kind)));
  params->addQueryItem("searchFilter", query.keyword);
  request("mods/search", *params, [promise, query](Response result) {
    if (!result)
      return finish(promise, std::unexpected(result.error()));
    if (!result->value("data").isArray())
      return finish(promise,
                    error(Code::InvalidData, QCoreApplication::translate("ModSource", "CurseForge 项目列表无效。")));
    ModSearchPage page;
    for (const auto &value : result->value("data").toArray()) {
      auto item = project(value.toObject());
      if (!item || item->kind != query.filter.kind)
        return finish(promise, error(Code::InvalidData,
                                     QCoreApplication::translate("ModSource", "CurseForge 项目分类与查询不匹配。")));
      page.projects.append(std::move(*item));
    }
    page.nextCursor = nextPage(*result, query.cursor);
    finish(promise, std::move(page));
  });
  return future;
}

QFuture<Result<ModInfo>> CurseForgeSource::getModInfo(ModInfoQuery query) {
  auto promise = makePromise<ModInfo>();
  auto future = promise->future();
  const auto &ref = query.ref;
  const auto params = parameters(query.filter, query.cursor);
  const bool exact = !ref.releaseId.isEmpty();
  if (!params || ref.sourceId != "curseforge" ||
      (!ref.projectId.isEmpty() && !validId(ref.projectId)) ||
      (exact ? !validId(ref.releaseId) || !query.cursor.isEmpty() ||
                   !query.filter.minecraftVersion.isEmpty() ||
                   !query.filter.loader.isEmpty()
             : ref.projectId.isEmpty())) {
    finish(promise,
           error(Code::InvalidQuery, QCoreApplication::translate("ModSource", "无效的 CurseForge 项目或文件查询。")));
    return future;
  }
  if (ref.projectId.isEmpty()) {
    (void)pinnedFiles({ref}).then(
        &network, [promise](Result<QList<ModInfo>> result) {
          if (!result)
            return finish(promise, std::unexpected(result.error()));
          finish(promise, result->first());
        });
    return future;
  }
  const auto path = "mods/" + ref.projectId;
  request(
      path, {}, [this, path, promise, query, exact, params](Response result) {
        if (!result)
          return finish(promise, std::unexpected(result.error()));
        const auto data = result->value("data").toObject();
        auto summary = project(data);
        if (!summary || summary->ref.projectId != query.ref.projectId ||
            (!exact && summary->kind != query.filter.kind))
          return finish(promise, error(Code::InvalidData,
                                       QCoreApplication::translate("ModSource", "CurseForge 返回了错误的项目或分类。")));
        if (!distributed(data))
          return finish(promise, restricted(*summary));
        const auto files =
            path + "/files" + (exact ? '/' + query.ref.releaseId : QString{});
        request(files, exact ? QUrlQuery{} : *params,
                [promise, query, exact,
                 summary = std::move(*summary)](Response response) {
                  if (!response)
                    return finish(promise, std::unexpected(response.error()));
                  const auto values = response->value("data");
                  if ((exact && !values.isObject()) ||
                      (!exact && !values.isArray()))
                    return finish(promise, error(Code::InvalidData,
                                                 QCoreApplication::translate("ModSource", "CurseForge 文件列表无效。")));
                  ModInfo info;
                  info.project = summary;
                  info.description = summary.summary;
                  const auto entries =
                      exact ? QJsonArray{values} : values.toArray();
                  for (const auto &entry : entries) {
                    auto file = release(entry.toObject(), summary);
                    if (!file)
                      return finish(promise, std::unexpected(file.error()));
                    if (exact && file->releaseId != query.ref.releaseId)
                      return finish(
                          promise,
                          error(Code::NotFound,
                                QCoreApplication::translate("ModSource", "CurseForge 文件编号与指定版本不匹配。")));
                    if (!exact && !query.filter.minecraftVersion.isEmpty() &&
                        !file->minecraftVersions.contains(
                            query.filter.minecraftVersion))
                      continue;
                    if (!exact && query.filter.kind == ResourceKind::Mod &&
                        !query.filter.loader.isEmpty() &&
                        !file->loaders.contains(query.filter.loader))
                      continue;
                    info.releases.append(std::move(*file));
                  }
                  if (!exact)
                    info.nextCursor = nextPage(*response, query.cursor);
                  finish(promise, std::move(info));
                });
      });
  return future;
}

QFuture<Result<QList<ModInfo>>>
CurseForgeSource::pinnedFiles(QList<ModRef> refs) {
  auto promise = makePromise<QList<ModInfo>>();
  auto future = promise->future();
  QJsonArray fileIds;
  if (refs.isEmpty() || refs.size() > 50) {
    finish(promise, error(Code::InvalidQuery,
                          QCoreApplication::translate("ModSource", "CurseForge 每批查询需包含 1 至 50 个文件。")));
    return future;
  }
  for (const auto &ref : std::as_const(refs)) {
    if (ref.sourceId != "curseforge" || !validId(ref.releaseId) ||
        (!ref.projectId.isEmpty() && !validId(ref.projectId)) ||
        fileIds.contains(ref.releaseId.toInt())) {
      finish(promise,
             error(Code::InvalidQuery, QCoreApplication::translate("ModSource", "无效或重复的 CurseForge 文件编号。")));
      return future;
    }
    fileIds.append(ref.releaseId.toInt());
  }
  request(
      "mods/files", {},
      [this, refs, promise, fileIds](Response result) {
        if (!result)
          return finish(promise, std::unexpected(result.error()));
        QHash<QString, QJsonObject> files;
        for (const auto &value : result->value("data").toArray()) {
          const auto obj = value.toObject();
          const auto id = QString::number(obj["id"].toInt());
          if (!fileIds.contains(id.toInt()) || files.contains(id))
            return finish(promise,
                          error(Code::InvalidData,
                                QCoreApplication::translate("ModSource", "CurseForge 返回了意外或重复的文件编号。")));
          files.insert(id, obj);
        }
        QJsonArray modIds;
        for (const auto &ref : refs) {
          const auto obj = files.value(ref.releaseId);
          const auto mod = obj["modId"].toInt();
          if (mod <= 0 ||
              (!ref.projectId.isEmpty() && mod != ref.projectId.toInt()))
            return finish(
                promise,
                error(Code::NotFound,
                      QCoreApplication::translate("ModSource", "CurseForge 项目 %1 的文件 %2 "
                                     "不可用或项目不匹配，请检查作者分发限制。")
                          .arg(ref.projectId, ref.releaseId)));
          if (!modIds.contains(mod))
            modIds.append(mod);
        }
        request("mods", {},
                [promise, refs, files, modIds](Response projects) {
                  if (!projects)
                    return finish(promise, std::unexpected(projects.error()));
                  QHash<QString, ModSummary> items;
                  for (const auto &value : projects->value("data").toArray()) {
                    auto item = project(value.toObject());
                    if (!item)
                      return finish(promise, std::unexpected(item.error()));
                    if (!distributed(value.toObject()))
                      return finish(promise, restricted(*item));
                    const auto key = item->ref.projectId;
                    if (!modIds.contains(key.toInt()) || items.contains(key))
                      return finish(
                          promise,
                          error(Code::InvalidData,
                                QCoreApplication::translate("ModSource", "CurseForge 返回了意外或重复的项目编号。")));
                    items.insert(key, std::move(*item));
                  }
                  QList<ModInfo> resolved;
                  for (const auto &ref : refs) {
                    const auto obj = files.value(ref.releaseId);
                    const auto modId = QString::number(obj["modId"].toInt());
                    if (!items.contains(modId))
                      return finish(
                          promise,
                          error(Code::NotFound,
                                QCoreApplication::translate("ModSource", "CurseForge 项目不可用或限制分发：%1").arg(modId)));
                    const auto summary = items.value(modId);
                    auto entry = release(obj, summary);
                    if (!entry)
                      return finish(promise, std::unexpected(entry.error()));
                    resolved.append({summary, summary.summary, {*entry}, {}});
                  }
                  finish(promise, std::move(resolved));
                },
                {{"modIds", modIds}});
      },
      {{"fileIds", fileIds}});
  return future;
}
