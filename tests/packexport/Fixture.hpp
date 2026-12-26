#pragma once

#include "../resources/MockApi.hpp"
#include "File/ResourceZip.hpp"
#include "InstallVersion/PackImport.hpp"
#include "PackExport_p.hpp"
#include <QFile>
#include <QNetworkProxy>
#include <QTemporaryDir>
#include <QtTest>

#define CHECK_OK(expression)                                                                                 \
  do {                                                                                                       \
    const auto &outcome = (expression);                                                                      \
    if (!outcome)                                                                                            \
      QFAIL(qPrintable(outcome.error()));                                                                    \
  } while (false)

namespace fixture {
inline bool put(const QString &path, const QByteArray &bytes) {
  QFile file(path);
  return QDir().mkpath(QFileInfo(path).absolutePath()) && file.open(QIODevice::WriteOnly) &&
         file.write(bytes) == bytes.size() && file.flush();
}

inline QByteArray read(const QString &path) {
  QFile file(path);
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

inline QString digest(const QByteArray &bytes,
                      QCryptographicHash::Algorithm algorithm = QCryptographicHash::Sha512) {
  return QString::fromLatin1(QCryptographicHash::hash(bytes, algorithm).toHex());
}

inline QJsonObject hashes(const QByteArray &data) {
  return {{"sha512", digest(data)}, {"sha1", digest(data, QCryptographicHash::Sha1)}};
}

inline auto archiveContents(const QString &path) -> std::expected<QMap<QString, QByteArray>, QString> {
  QMap<QString, QByteArray> result;
  const auto checked =
      ResourceZip::visit(path, [&](const QString &name) -> ResourceZip::Result<ResourceZip::Output> {
        return ResourceZip::Output{{}, &result[name]};
      });
  if (!checked)
    return std::unexpected(checked.error());
  return result;
}

struct Fixture {
  QTemporaryDir temp;
  QDir root{temp.filePath("root")};
  QDir game{root.filePath("instances/sample")};
  const QString output = temp.filePath("test.mrpack");
  const QByteArray artifact = "fixture-mod-binary";
  const QString projectId = "Abc12345";
  const QString releaseId = "Rel12345";
  const QString downloadUrl = "https://cdn.modrinth.com/data/Abc12345/versions/Rel12345/demo%20mod.jar";
  QJsonObject config{{"minecraftVersion", "1.21.1"},
                     {"fabricVersion", "0.16.10"},
                     {"selectedJvm", "/home/private/java"},
                     {"selectedOnlineAccount", "private-id"}};
  QJsonObject project{{"id", projectId},
                      {"status", "approved"},
                      {"project_type", "mod"},
                      {"client_side", "required"},
                      {"server_side", "optional"}};
  QJsonObject file{{"url", downloadUrl},
                   {"filename", "demo mod.jar"},
                   {"size", artifact.size()},
                   {"hashes", hashes(artifact)}};
  QJsonObject version{{"id", releaseId},
                      {"project_id", projectId},
                      {"status", "listed"},
                      {"version_number", "2.0.1"},
                      {"loaders", QJsonArray{"fabric"}},
                      {"game_versions", QJsonArray{"1.21.1"}},
                      {"environment", "client_only"}};
  QJsonObject record{{"sourceId", "modrinth"}, {"projectId", projectId}, {"releaseId", releaseId},
                     {"fileName", "demo.jar"}, {"enabled", true},        {"fileSize", artifact.size()}};
  PackExport::Selection options{"示例包", "3.1.0", {}, false};
  MockApi api;

  Fixture() {
    QNetworkProxy::setApplicationProxy(QNetworkProxy::NoProxy);
    if (!temp.isValid() || !api.listen(QHostAddress::LocalHost) ||
        !write("zml/config.json", QJsonDocument(config).toJson()))
      qFatal("Cannot initialize private export fixture");
    zml::packexport::setFixturePort(api.serverPort());
    api.respond = [this](const MockApi::Request &req) {
      if (req.method == "POST" && req.url.path() == "/v2/version_files") {
        auto remote = version;
        remote["files"] = QJsonArray{QJsonObject{{"filename", "other.jar"}}, file};
        return QJsonDocument(QJsonObject{{digest(artifact), remote}});
      }
      if (req.method == "GET" && req.url.path() == "/v2/projects")
        return QJsonDocument(QJsonArray{project});
      return QJsonDocument{};
    };
  }

  ~Fixture() { zml::packexport::setFixturePort(0); }
  QString path(const QString &relative) const { return game.filePath(relative); }
  bool write(const QString &relative, const QByteArray &data) const { return put(path(relative), data); }
  bool withMod() const {
    return write("mods/demo.jar", artifact) &&
           write("zml/mods.json", QJsonDocument(QJsonArray{record}).toJson());
  }
  auto preview(PackExport::Lookup lookup = PackExport::Lookup::Modrinth) const {
    return PackExport::preview(game, lookup);
  }
};
} // namespace fixture
