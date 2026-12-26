#pragma once

#include "Gui/ModUpdatesDialog.hpp"
#include "InstallVersion/Modpack.hpp"
#include "ModSource/ModrinthSource.hpp"
#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QtTest>
#include <archive.h>
#include <archive_entry.h>

namespace fixture {
using namespace ModUpdate;
using Channel = ModRelease::Channel;
using Kind = ModDependency::Kind;

inline bool write(const QString &path, const QByteArray &data) {
  QFile file(path);
  return QDir().mkpath(QFileInfo(path).absolutePath()) &&
         file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
}
inline QByteArray read(const QString &path) {
  QFile file(path);
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}
inline QString
hash(const QByteArray &data,
     QCryptographicHash::Algorithm algo = QCryptographicHash::Sha512) {
  return QString::fromLatin1(QCryptographicHash::hash(data, algo).toHex());
}
inline QByteArray zip(const QMap<QString, QByteArray> &files) {
  QByteArray bytes(1024 * 1024, Qt::Uninitialized);
  size_t size = 0;
  auto *store = archive_write_new();
  archive_write_set_format_zip(store);
  bool ok = archive_write_open_memory(store, bytes.data(), bytes.size(),
                                      &size) == ARCHIVE_OK;
  for (auto it = files.cbegin(); it != files.cend(); ++it) {
    auto *entry = archive_entry_new();
    archive_entry_set_pathname(entry, it.key().toUtf8().constData());
    archive_entry_set_filetype(entry, AE_IFREG);
    archive_entry_set_perm(entry, 0644);
    archive_entry_set_size(entry, it.value().size());
    ok &= archive_write_header(store, entry) == ARCHIVE_OK;
    ok &= archive_write_data(store, it.value().constData(),
                             it.value().size()) == it.value().size();
    archive_entry_free(entry);
  }
  ok &= archive_write_close(store) == ARCHIVE_OK;
  archive_write_free(store);
  return ok ? bytes.first(size) : QByteArray{};
}

inline QByteArray jar(const QString &id, const QString &version) {
  const QJsonObject data{{"schemaVersion", 1},
                         {"id", id},
                         {"name", "Name " + id},
                         {"version", version}};
  return zip({{"fabric.mod.json", QJsonDocument(data).toJson()}});
}
inline ModDependency dep(const QString &id, const QString &release = {},
                         Kind kind = Kind::Required) {
  return {kind, ModRef{"modrinth", id, release}, {}};
}
inline ModFile file(const QString &name, const QByteArray &data,
                    const QString &url) {
  return {
      name,
      data.size(),
      {{"sha512", hash(data)}, {"sha1", hash(data, QCryptographicHash::Sha1)}},
      {QUrl(url)},
      true};
}

class Downloads final : public DownloadManager {
public:
  QMap<QString, QByteArray> payloads;
  QStringList requests;
  std::function<void()> during;
  bool wrongThread = false;
  bool pause = false;
  DownloadTaskPtr paused;
  void finishPaused() {
    auto task = paused;
    paused.reset();
    const auto bytes = payloads.value(task->urls().first());
    if (write(QDir(task->directory()).filePath(task->fileName()), bytes))
      updateTask(task, DownloadTask::State::Complete, bytes.size(),
                 bytes.size());
    else
      updateTask(task, DownloadTask::State::Failed, 0, 0, "fixture");
  }
  DownloadTaskPtr download(QStringList urls, QString directory,
                           QString name) override {
    if (thread() != QThread::currentThread())
      wrongThread = true;
    requests.append(urls.first());
    auto task = DownloadTaskPtr::create(urls, directory, name);
    QTimer::singleShot(1, this, [this, task] {
      if (during)
        during();
      if (pause) {
        paused = task;
        return updateTask(task, DownloadTask::State::Paused, 0, 0);
      }
      const auto key = task->urls().first();
      auto payload = payloads.constFind(key);
      if (payload == payloads.cend() ||
          !write(QDir(task->directory()).filePath(task->fileName()), *payload))
        return updateTask(task, DownloadTask::State::Failed, 0, 0, "fixture");
      updateTask(task, DownloadTask::State::Complete, payload->size(),
                 payload->size());
    });
    return task;
  }
  void refreshTask(const DownloadTaskPtr &) override {
    if (thread() != QThread::currentThread())
      wrongThread = true;
  }
};

class Fixture {
public:
  QTemporaryDir temp;
  Downloads downloads;
  QMap<QString, ModInfo> projects;
  Target t;
  QDir peer;
  explicit Fixture(bool customIndex = false) {
    t.root = QDir(temp.path());
    t.instance = QDir(temp.filePath("instances/demo"));
    peer = QDir(temp.filePath("instances/peer"));
    t.instance.mkpath("zml");
    peer.mkpath("mods");
    for (const auto &game : {t.instance, peer})
      write(game.filePath("zml/config.json"),
            R"({"minecraftVersion":"1.21","fabricVersion":"0.16"})");
    t.spec.minecraftVersion = "1.21";
    t.spec.fabricVersion = "0.16";
    t.loader = "fabric";
    t.hashes.initialize(t.root, {t.instance.path(), peer.path()});
    t.index.initialize(t.instance, customIndex
                                       ? t.instance.filePath("zml/custom.json")
                                       : QString{});
    t.index.ready().waitForFinished();
    t.hashes.ready().waitForFinished();
  }

  ModRelease add(const QString &project, int order, const QString &name,
                 QList<ModDependency> deps = {}, QByteArray data = {}) {
    const auto id = project + QString::number(order);
    const auto url = "https://cdn.modrinth.com/" + id + "/" + name;
    if (data.isEmpty())
      data = jar(project, id);
    downloads.payloads.insert(url, data);
    ModRelease version;
    version.releaseId = id;
    version.version = QString::number(order) + ".0";
    version.channel = Channel::Stable;
    version.minecraftVersions = {"1.21"};
    version.loaders = {"fabric"};
    version.publishedAt = QDateTime::fromSecsSinceEpoch(1700000000 + order);
    version.files.append(file(name, data, url));
    version.dependencies = deps;
    auto &info = projects[project];
    info.project.ref = {"modrinth", project, {}};
    info.project.name = project;
    info.releases.append(version);
    return version;
  }

  Source source() {
    return {
        "modrinth",
        [this](ModInfoQuery query) -> std::expected<ModInfo, ModSourceError> {
          for (const auto &info : std::as_const(projects)) {
            if (!query.ref.projectId.isEmpty() &&
                query.ref.projectId != info.project.ref.projectId)
              continue;
            if (query.ref.releaseId.isEmpty())
              return info;
            for (const auto &version : info.releases)
              if (version.releaseId == query.ref.releaseId)
                return ModInfo{info.project, {}, {version}, {}};
          }
          return std::unexpected(ModSourceError{ModSourceError::Code::NotFound,
                                                "fixture missing"});
        },
        {},
        {}};
  }

  bool install(const QString &id, bool shared = false) {
    const auto release = projects.value(id).releases.first();
    const auto mod = release.files.first();
    const auto bytes = downloads.payloads.value(mod.urls.first().toString());
    const auto ref = ModRef{"modrinth", id, release.releaseId};
    const auto path = temp.filePath("source/" + mod.fileName);
    if (!write(path, bytes))
      return false;
    auto result = t.library().install(
        ref, mod, instanceModDirectory(t.instance, true), path);
    if (!result)
      return false;
    if (shared &&
        !t.library().install(ref, mod, instanceModDirectory(peer, true)))
      return false;
    const QFileInfo local(t.instance.filePath("mods/" + mod.fileName));
    InstalledModRecord record;
    record.fileName = mod.fileName;
    record.fileSize = local.size();
    record.lastModifiedMs = local.lastModified().toMSecsSinceEpoch();
    record.sourceId = "modrinth";
    record.projectId = id;
    record.releaseId = release.releaseId;
    record.libraryEntry = result->entryName;
    record.version = release.releaseId;
    record.modIds = {id};
    return bool(t.index.upsert(record));
  }

  Plan select(const QMap<QString, QString> &pick) {
    auto catalog = checkMods(t, source(), Channel::Stable);
    return planMods(catalog, pick, source());
  }
  QString run(const Plan &plan, Cancellation cancel = {}) {
    QEventLoop loop;
    QTimer timeout;
    timeout.setSingleShot(true);
    QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
    timeout.start(12000);
    std::optional<Result<void>> result;
    ModUpdate::apply(
        downloads, plan, {},
        [&](Result<void> status) {
          result = std::move(status);
          loop.quit();
        },
        std::move(cancel));
    if (!result)
      loop.exec();
    if (!result)
      return "timeout";
    return result->has_value() ? QString{} : result->error();
  }

  QByteArray pack(int version, const QMap<QString, QByteArray> &overrides,
                  const QMap<QString, QByteArray> &files = {},
                  const QString &loader = "0.16") {
    QJsonArray entries;
    for (auto it = files.cbegin(); it != files.cend(); ++it) {
      const auto url = "https://cdn.modrinth.com/pack/" +
                       QString::number(version) + "/" + it.key();
      downloads.payloads.insert(url, it.value());
      entries.append(QJsonObject{
          {"path", it.key()},
          {"fileSize", it->size()},
          {"hashes",
           QJsonObject{{"sha512", hash(*it)},
                       {"sha1", hash(*it, QCryptographicHash::Sha1)}}},
          {"downloads", QJsonArray{url}}});
    }
    const QJsonObject index{
        {"formatVersion", 1},
        {"game", "minecraft"},
        {"name", "Demo"},
        {"versionId", QString::number(version)},
        {"files", entries},
        {"dependencies",
         QJsonObject{{"minecraft", "1.21"}, {"fabric-loader", loader}}}};
    QMap<QString, QByteArray> archive{
        {"modrinth.index.json", QJsonDocument(index).toJson()}};
    for (auto it = overrides.cbegin(); it != overrides.cend(); ++it)
      archive.insert("overrides/" + it.key(), *it);
    return zip(archive);
  }
};

class Api final : public QTcpServer {
public:
  QMap<QString, QByteArray> replies;
  QMap<QString, QByteArray> statuses;
  QStringList queries;
  Api() {
    connect(this, &QTcpServer::newConnection, this, [this] {
      while (auto *socket = nextPendingConnection()) {
        connect(socket, &QTcpSocket::readyRead, socket, [this, socket] {
          if (!socket->canReadLine())
            return;
          const auto request = socket->readLine().split(' ').value(1);
          socket->readAll();
          queries.append(QString::fromUtf8(request));
          const auto route = QString::fromUtf8(request.split('?').first());
          const auto payload = replies.value(route);
          const auto status = statuses.value(
              route, payload.isEmpty() ? "404 Not Found" : "200 OK");
          socket->write("HTTP/1.1 " + status +
                        "\r\nContent-Type: application/json\r\nConnection: "
                        "close\r\nContent-Length: " +
                        QByteArray::number(payload.size()) + "\r\n\r\n" +
                        payload);
          socket->disconnectFromHost();
        });
      }
    });
  }
  bool start(const Fixture &fixture) {
    if (!listen(QHostAddress::LocalHost, 0))
      return false;
    for (const auto &info : fixture.projects) {
      const auto id = info.project.ref.projectId;
      replies["/project/" + id] =
          QJsonDocument(QJsonObject{{"id", id}, {"title", id}}).toJson();
      QJsonArray versions;
      for (const auto &release : info.releases) {
        const auto &mod = release.files.first();
        const QJsonObject entry{
            {"id", release.releaseId},
            {"project_id", id},
            {"version_number", release.version},
            {"version_type", "release"},
            {"date_published",
             release.publishedAt.toUTC().toString(Qt::ISODateWithMs)},
            {"game_versions", QJsonArray{"1.21"}},
            {"loaders", QJsonArray{"fabric"}},
            {"dependencies", QJsonArray{}},
            {"files", QJsonArray{QJsonObject{
                          {"filename", mod.fileName},
                          {"size", mod.size},
                          {"primary", true},
                          {"hashes",
                           QJsonObject{{"sha512", mod.hashes.value("sha512")}}},
                          {"url", mod.urls.first().toString()}}}}};
        versions.append(entry);
        replies["/version_file/" + mod.hashes.value("sha512")] =
            QJsonDocument(entry).toJson();
      }
      replies["/project/" + id + "/version"] = QJsonDocument(versions).toJson();
    }
    return ModrinthSource::setDefaultMirror(
        {"local",
         "Local",
         QUrl(QString("http://127.0.0.1:%1/").arg(serverPort())),
         {},
         false});
  }
  ~Api() override { ModrinthSource::setDefaultMirrorById("official"); }
};
} // namespace fixture
