#include "File/ResourceZip.hpp"
#include "Download/MirrorSources.hpp"
#include "IO/LimitedHttp.hpp"
#include "PackExport_p.hpp"
#include <QCoreApplication>
#include <QEventLoop>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QRegularExpression>
#include <QUrlQuery>
#include <atomic>

namespace zml::packexport {
#ifdef ZML_PACK_EXPORT_TESTS
static std::atomic<quint16> fixturePort;
void setFixturePort(quint16 port) { fixturePort.store(port); }
#endif

namespace {
constexpr qsizetype batchSize = 50;

Result<QJsonDocument> query(QNetworkAccessManager &network,
                            const QStringList &values, bool projects,
                            std::stop_token cancel) {
  if (cancel.stop_requested())
    return cancelled();
  const auto list = QJsonArray::fromStringList(values);
  const auto routes = sources::Routes::enabled(sources::Platform::Modrinth);
  for (const auto &id : routes) {
    auto base = sources::apiBase(sources::Platform::Modrinth, id == "mcim");
#ifdef ZML_PACK_EXPORT_TESTS
    const auto port = fixturePort.load();
    if (!port)
      return std::unexpected(QStringLiteral("未配置本地模拟服务。"));
    base.setScheme("http");
    base.setHost("127.0.0.1");
    base.setPort(port);
#endif
    auto url = base.resolved(QUrl(projects ? "projects" : "version_files"));
    if (projects) {
      QUrlQuery params;
      params.addQueryItem("ids", QString::fromUtf8(QJsonDocument(list).toJson(
                                     QJsonDocument::Compact)));
      url.setQuery(params);
    }
    auto request = http::request(url);
    request.setRawHeader("User-Agent", sources::userAgent);
    request.setRawHeader("Accept", "application/json");
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    const QJsonObject body{{"hashes", list}, {"algorithm", "sha512"}};
    auto *reply = projects ? network.get(request)
                           : network.post(request, QJsonDocument(body).toJson(
                                                       QJsonDocument::Compact));
    QEventLoop loop;
    QTimer poll;
    QObject::connect(&poll, &QTimer::timeout, &loop, [&] {
      if (cancel.stop_requested())
        reply->abort();
    });
    poll.start(75);
    http::Response response{};
    http::receive(reply, &loop, 8 * 1024 * 1024,
                  [&](const http::Response &value) {
                    response = value;
                    loop.quit();
                  });
    loop.exec();
    if (cancel.stop_requested())
      return cancelled();
    const auto doc = QJsonDocument::fromJson(response.body);
    if (id != routes.last() &&
        sources::tryNext(response.status, response.ok() && !doc.isNull(),
                         id == "mcim"))
      continue;
    if (response.status == 429)
      return std::unexpected(QCoreApplication::translate(
          "InstallVersion", "Modrinth 请求过于频繁，请稍后重新预览。"));
    if (!response.ok() || response.status != 200)
      return std::unexpected(
          QCoreApplication::translate(
              "InstallVersion",
              "Modrinth 查询失败（HTTP %1），请检查网络后重试。")
              .arg(response.status));
    if (projects ? !doc.isArray() : !doc.isObject())
      return std::unexpected(QCoreApplication::translate(
          "InstallVersion", "Modrinth 响应格式错误，请重新预览。"));
    return doc;
  }
  return std::unexpected(QCoreApplication::translate(
      "InstallVersion", "没有可用的 Modrinth 源。"));
}

bool id(const QString &value) {
  static const QRegularExpression base62(R"(\A[a-zA-Z0-9]{1,32}\z)");
  return value.contains(base62);
}

QString loader(const QJsonObject &dependencies) {
  if (dependencies.contains("fabric-loader"))
    return "fabric";
  if (dependencies.contains("quilt-loader"))
    return "quilt";
  if (dependencies.contains("neoforge"))
    return "neoforge";
  if (dependencies.contains("forge"))
    return "forge";
  return {};
}

QJsonObject environment(const QJsonObject &version, const QJsonObject &project) {
  // 优先采用精确版本的环境。缺少新版字段时兼容 v2 旧项目的两端标记。
  static const QHash<QString, QPair<QString, QString>> sides{
      {"client_only", {"required", "unsupported"}},
      {"singleplayer_only", {"required", "unsupported"}},
      {"server_only", {"optional", "required"}},
      {"dedicated_server_only", {"unsupported", "required"}},
      {"client_and_server", {"required", "required"}},
      {"server_only_client_optional", {"optional", "required"}},
      {"client_only_server_optional", {"required", "optional"}},
      {"client_or_server", {"optional", "optional"}},
      {"client_or_server_prefers_both", {"optional", "optional"}}};
  if (version.contains("environment")) {
    const auto pair = sides.value(version.value("environment").toString());
    if (pair.first.isEmpty())
      return {};
    return {{"client", pair.first}, {"server", pair.second}};
  }
  static const QSet<QString> valid{"required", "optional", "unsupported"};
  const auto client = project.value("client_side").toString();
  const auto server = project.value("server_side").toString();
  if (!valid.contains(client) || !valid.contains(server) ||
      (client == "unsupported" && server == "unsupported"))
    return {};
  return {{"client", client}, {"server", server}};
}

QString download(const QJsonObject &file, const QJsonObject &version, bool mod) {
  const auto raw = file.value("url").toString();
  const auto name = file.value("filename").toString();
  if (!ResourceZip::validName(name) || !name.endsWith(mod ? ".jar" : ".zip", Qt::CaseInsensitive) ||
      raw.size() > 2048 || raw.contains('\\') || raw.contains(QChar::Null))
    return {};
  const QUrl url(raw, QUrl::StrictMode);
  if (!url.isValid() || url.scheme() != "https" || url.authority() != "cdn.modrinth.com" || url.hasQuery() ||
      url.hasFragment() || url.path(QUrl::FullyEncoded).contains("%2F", Qt::CaseInsensitive))
    return {};
  const auto parts = url.path(QUrl::FullyDecoded).split('/');
  if (parts.size() != 6 || !parts[0].isEmpty() || parts[1] != "data" || parts[2] != version["project_id"] ||
      parts[3] != "versions" || (parts[4] != version["id"] && parts[4] != version["version_number"]) ||
      !ResourceZip::validName(parts[4]) || parts[5] != name || parts[4].contains('%') ||
      parts[5].contains('%'))
    return {};
  return url.toString(QUrl::FullyEncoded);
}

Result<PackExport::File> verify(const Artifact &local, const QJsonObject &dependencies,
                                const QJsonObject &version, const QJsonObject &project) {
  if (version.isEmpty())
    return std::unexpected(QCoreApplication::translate("InstallVersion", "Modrinth 上没有找到校验值与此文件相同的公开版本。"));
  const auto projectId = version.value("project_id").toString();
  const auto release = version.value("id").toString();
  const auto number = version.value("version_number").toString();
  static const QRegularExpression unsafe(R"([\p{C}])");
  if (!id(projectId) || !id(release) || project["id"] != projectId || number.trimmed().isEmpty() ||
      number.size() > 128 || number.contains(unsafe) ||
      (!local.project.isEmpty() && (local.project != projectId || local.release != release)))
    return std::unexpected(QCoreApplication::translate("InstallVersion", "项目或发布版本与来源记录不符，不能按文件名替代。"));
  if ((project["status"] != "approved" && project["status"] != "archived") ||
      (version["status"] != "listed" && version["status"] != "archived"))
    return std::unexpected(QCoreApplication::translate("InstallVersion", "项目或版本没有可核实的公开分发状态。"));
  const bool mod = local.path.startsWith("mods/");
  const auto type = mod ? "mod" : local.path.startsWith("shaderpacks/") ? "shader" : "resourcepack";
  if (project["project_type"] != type ||
      !version.value("game_versions").toArray().contains(dependencies["minecraft"]) ||
      (mod && (loader(dependencies).isEmpty() ||
               !version.value("loaders").toArray().contains(loader(dependencies)))))
    return std::unexpected(QCoreApplication::translate("InstallVersion", "项目类别、Minecraft 或加载器不匹配。"));
  const auto env = environment(version, project);
  if (env.isEmpty())
    return std::unexpected(QCoreApplication::translate("InstallVersion", "无法确认客户端和服务端环境。"));

  for (const auto &value : version["files"].toArray()) {
    const auto remote = value.toObject();
    const auto kind = remote.value("file_type").toString();
    if (!kind.isEmpty() && kind != "unknown" &&
        (mod || (kind != "required-resource-pack" && kind != "optional-resource-pack")))
      continue;
    const auto hashes = remote.value("hashes").toObject();
    if (hashes["sha1"].toString().toLower() != local.sha1 ||
        hashes["sha512"].toString().toLower() != local.sha512 || remote["size"].toInteger(-1) != local.size)
      continue;
    const auto url = download(remote, version, mod);
    if (url.isEmpty())
      continue;
    QJsonObject entry{{"path", local.path},
                      {"fileSize", local.size},
                      {"env", env},
                      {"hashes", QJsonObject{{"sha1", local.sha1}, {"sha512", local.sha512}}},
                      {"downloads", QJsonArray{url}}};
    return PackExport::File{local.path, projectId, release, number, entry};
  }
  return std::unexpected(QCoreApplication::translate("InstallVersion", "发布文件的大小、SHA-1、SHA-512 或官方 CDN 地址未通过核对。"));
}

struct Dependency {
  QString path;
  QString project;
  QString release;
};
} // namespace

Result<QList<PackExport::File>> resolve(const Snapshot &snapshot, PackExport::Lookup lookup,
                                        QList<PackExport::Issue> &unresolved, std::stop_token cancel) {
  QList<PackExport::File> files;
  QMap<QString, QList<Artifact>> wanted;
  for (const auto &local : snapshot.artifacts) {
    if (!local.known && lookup != PackExport::Lookup::IncludeUnknown)
      unresolved.append(
          {local.path, QCoreApplication::translate("InstallVersion", "此文件没有来源记录。可联网查找本地 JAR 和 ZIP 的来源，或按原项目许可手动安装。")});
    else if (lookup == PackExport::Lookup::Offline)
      unresolved.append({local.path, QCoreApplication::translate("InstallVersion", "离线预览无法核对 Modrinth 版本，请选择联网核对后重新预览。")});
    else
      wanted[local.sha512].append(local);
  }
  if (wanted.isEmpty())
    return files;
  QNetworkAccessManager network;
  const auto all = wanted.keys();
  QString failure;
  QList<Dependency> required;
  QSet<QString> verifiedProjects;
  QMap<QString, QString> releaseProjects;
  for (qsizetype start = 0; start < all.size(); start += batchSize) {
    if (cancel.stop_requested())
      return cancelled();
    const auto hashes = all.mid(start, batchSize);
    QJsonObject versions;
    QMap<QString, QJsonObject> projects;
    if (failure.isEmpty()) {
      const auto response = query(network, hashes, false, cancel);
      if (!response)
        failure = response.error();
      else
        versions = response->object();
    }
    QStringList ids;
    for (const auto &hash : hashes) {
      const auto key = versions.value(hash).toObject().value("project_id").toString();
      if (id(key) && !ids.contains(key))
        ids.append(key);
    }
    if (!ids.isEmpty()) {
      const auto response = query(network, ids, true, cancel);
      if (!response) {
        failure = response.error();
      } else {
        for (const auto &value : response->array()) {
          const auto project = value.toObject();
          const auto key = project.value("id").toString();
          if (!ids.contains(key) || projects.contains(key)) {
            failure = QCoreApplication::translate("InstallVersion", "Modrinth 返回了重复或未请求的项目。");
            break;
          }
          projects.insert(key, project);
        }
      }
    }
    // 服务错误后不继续发送批次。已核实的条目保留，其他条目逐项标为待处理。
    for (const auto &hash : hashes) {
      if (cancel.stop_requested())
        return cancelled();
      const auto version = versions.value(hash).toObject();
      const auto project = projects.value(version.value("project_id").toString());
      for (const auto &local : wanted.value(hash)) {
        if (!failure.isEmpty()) {
          unresolved.append({local.path, failure});
          continue;
        }
        auto result = verify(local, snapshot.dependencies, version, project);
        if (!result) {
          unresolved.append({local.path, result.error()});
          continue;
        }
        verifiedProjects.insert(result->projectId);
        releaseProjects.insert(result->releaseId, result->projectId);
        for (const auto &value : version["dependencies"].toArray()) {
          const auto dep = value.toObject();
          if (dep["dependency_type"] == "required")
            required.append({local.path, dep["project_id"].toString(), dep["version_id"].toString()});
        }
        files.append(std::move(*result));
      }
    }
  }
  for (const auto &dep : required) {
    if ((!dep.project.isEmpty() && !verifiedProjects.contains(dep.project)) ||
        (!dep.release.isEmpty() &&
         (!releaseProjects.contains(dep.release) ||
          (!dep.project.isEmpty() && releaseProjects.value(dep.release) != dep.project))) ||
        (dep.release.isEmpty() && dep.project.isEmpty())) {
      const auto display = id(dep.project) ? dep.project : QCoreApplication::translate("InstallVersion", "未标明");
      const auto release = id(dep.release) ? dep.release : QCoreApplication::translate("InstallVersion", "未指定");
      unresolved.append(
          {dep.path,
           QCoreApplication::translate("InstallVersion", "必需前置尚未核实（项目 ID %1，版本 ID %2），请手动核对。").arg(display, release)});
    }
  }
  return files;
}
} // namespace zml::packexport
