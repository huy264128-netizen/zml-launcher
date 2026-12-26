#pragma once
#include "AppContext/AppContext.hpp"
#include "GameInstance/InstanceLifecycle.hpp"
#include "InstallVersion/GameInstaller.hpp"
#include "InstallVersion/Modpack.hpp"
#include "PackMigration/PackMigration.hpp"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QEventLoop>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QThreadPool>
#include <QTimer>
#include <archive.h>
#include <archive_entry.h>

namespace fixtures {
namespace migration = PackMigration;

inline QByteArray json(const QJsonObject &object) {
  return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

inline void put(const QString &path, const QByteArray &bytes) {
  QFile file(path);
  if (!QDir().mkpath(QFileInfo(path).absolutePath()) ||
      !file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() ||
      !file.flush())
    qFatal("Cannot write fixture %s", qPrintable(path));
}

inline QByteArray get(const QString &path) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly))
    return {};
  return file.readAll();
}

inline QString sha1(const QByteArray &bytes) {
  return QString::fromLatin1(
      QCryptographicHash::hash(bytes, QCryptographicHash::Sha1).toHex());
}

inline QString sha512(const QByteArray &bytes) {
  return QString::fromLatin1(
      QCryptographicHash::hash(bytes, QCryptographicHash::Sha512).toHex());
}

inline QByteArray zip(const QMap<QString, QByteArray> &entries) {
  QByteArray bytes(1024 * 1024, Qt::Uninitialized);
  size_t size = 0;
  auto *writer = archive_write_new();
  archive_write_set_format_zip(writer);
  if (archive_write_open_memory(writer, bytes.data(), bytes.size(), &size) !=
      ARCHIVE_OK)
    qFatal("Cannot open fixture ZIP");
  for (auto it = entries.begin(); it != entries.end(); ++it) {
    auto *entry = archive_entry_new();
    archive_entry_set_pathname_utf8(entry, it.key().toUtf8().constData());
    archive_entry_set_filetype(entry, AE_IFREG);
    archive_entry_set_perm(entry, 0644);
    archive_entry_set_size(entry, it->size());
    if (archive_write_header(writer, entry) != ARCHIVE_OK ||
        archive_write_data(writer, it->constData(), it->size()) != it->size())
      qFatal("Cannot write fixture ZIP");
    archive_entry_free(entry);
  }
  if (archive_write_close(writer) != ARCHIVE_OK)
    qFatal("Cannot close fixture ZIP");
  archive_write_free(writer);
  return bytes.first(size);
}

inline QByteArray jar(const QString &id,
                      const QString &minecraft = ">=1.21 <1.22",
                      const QJsonObject &breaks = {}) {
  return zip({{"fabric.mod.json",
               json({{"schemaVersion", 1},
                     {"id", id},
                     {"version", "2.1"},
                     {"depends", QJsonObject{{"minecraft", minecraft},
                                             {"fabricloader", ">=0.16"}}},
                     {"breaks", breaks}})}});
}

inline QJsonObject descriptor(const QByteArray &body, const QString &url) {
  return {{"url", url}, {"size", body.size()}, {"sha1", sha1(body)}};
}

class Downloads final : public DownloadManager {
public:
  QHash<QString, QByteArray> content;
  QStringList requested;
  QString delayed;
  DownloadTaskPtr waiting;

  DownloadTaskPtr download(QStringList urls, QString directory,
                           QString fileName) override {
    auto task = DownloadTaskPtr::create(urls, directory, fileName);
    requested << urls.first();
    if (urls.first() == delayed) {
      waiting = task;
      updateTask(task, DownloadTask::State::Paused, 0, 0);
    } else
      finish(task);
    return task;
  }
  void refreshTask(const DownloadTaskPtr &) override {}
  void finish(const DownloadTaskPtr &task) {
    const auto url = task->urls().first();
    if (!content.contains(url))
      return updateTask(task, DownloadTask::State::Failed, 0, 0,
                        "fixture unavailable");
    const auto body = content.value(url);
    put(QDir(task->directory()).filePath(task->fileName()), body);
    updateTask(task, DownloadTask::State::Complete, body.size(), body.size());
  }
};

struct Fixture {
  QTemporaryDir temporary;
  AppContext context;
  DotMinecraft minecraft{context};
  Downloads downloads;
  QDir root{temporary.filePath("测试根")};
  QDir source{root.filePath("instances/旧实例")};
  QDir target{root.filePath("instances/新实例")};
  QString archive = temporary.filePath("new.mrpack");
  VersionSpec current;
  const QString remote = "https://cdn.modrinth.com/data/migration/v2/new.jar";
  const QString manifestUrl =
      "https://piston-meta.mojang.com/mc/game/version_manifest_v2.json";
  const QString loaderUrl =
      "https://meta.fabricmc.net/v2/versions/loader/1.21.1/0.16.0/profile/json";
  const QString canonical = "[Managed]1.21.1-Fabric-0.16.0";
  const QByteArray client = zip({{"fixture.txt", "client"}});
  QByteArray mod = jar("new_id");
  QJsonObject deps{{"minecraft", "1.21.1"}, {"fabric-loader", "0.16.0"}};
  QMap<QString, QByteArray> overrides{{"config/tuned.toml", "pack-v2"},
                                      {"config/default.cfg", "updated"},
                                      {"config/deleted.json", "pack-v2"},
                                      {"config/new.ini", "new"},
                                      {"mods/same.jar", jar("same_id")},
                                      {"saves/World/level.dat", "pack-world"},
                                      {"options.txt", "pack-options"},
                                      {"servers.dat", "pack-server"}};

  Fixture() {
    if (!temporary.isValid())
      qFatal("Cannot create isolated test directory");
    minecraft.dotMinecraftDirectory = root;
    current.minecraftVersion = "1.20.1";
    current.forgeVersion = "47.2.0";
    put(source.filePath("zml/config.json"),
        json({{"minecraftVersion", "1.20.1"},
              {"forgeVersion", "47.2.0"},
              {"selectedJvm", "/test/old-jvm"},
              {"selectedOnlineAccount", "fixture-account"}}));
    put(source.filePath("zml/jvmArgs.json"), R"([{"arguments":["-Xmx1G"]}])");
    put(root.filePath("zml/instanceSelection.json"),
        json({{"selectedInstance", source.dirName()}}));
    QJsonObject previous;
    const QMap<QString, QByteArray> defaults{
        {"config/tuned.toml", "default"},
        {"config/default.cfg", "original"},
        {"config/deleted.json", "deleted"},
        {"config/obsolete.cfg", "obsolete"},
        {"mods/old.jar", jar("old")},
        {"mods/same.jar", jar("previous_id")}};
    for (auto it = defaults.begin(); it != defaults.end(); ++it) {
      previous.insert(
          it.key(), QJsonObject{{"size", it->size()}, {"sha512", sha512(*it)}});
      if (it.key() != "config/deleted.json")
        put(source.filePath(it.key()), *it);
    }
    put(source.filePath("config/tuned.toml"), "changed");
    put(source.filePath("defaultconfigs/custom.json"), "user");
    put(source.filePath("config/key.cfg"), "access_token=fixture-only");
    put(source.filePath("mods/local.jar"), jar("local"));
    put(source.filePath("scripts/mine.js"), "not transferred");
    put(source.filePath("saves/World/level.dat"), "old-world");
    put(source.filePath("zml/disabled-resources/saves/Other/level.dat"),
        "disabled");
    put(source.filePath("screenshots/a.png"), "photo");
    put(source.filePath("options.txt"), "personal");
    put(source.filePath("servers.dat"), "personal-server");
    put(source.filePath("zml/modpack.json"),
        json({{"name", "Demo"},
              {"schema", 1},
              {"source", "modrinth"},
              {"archiveSha512", QString(128, 'a')},
              {"version", "1.0"},
              {"dependencies",
               QJsonObject{{"minecraft", "1.20.1"}, {"forge", "47.2.0"}}},
              {"files", previous}}));
    makePack();
  }

  ~Fixture() {
    QThreadPool::globalInstance()->waitForDone();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  }

  void makePack(const QString &name = "Demo") {
    QMap<QString, QByteArray> entries;
    for (auto it = overrides.begin(); it != overrides.end(); ++it)
      entries.insert("overrides/" + it.key(), *it);
    const QJsonArray files{QJsonObject{
        {"path", "mods/new.jar"},
        {"fileSize", mod.size()},
        {"hashes", QJsonObject{{"sha1", sha1(mod)}, {"sha512", sha512(mod)}}},
        {"downloads", QJsonArray{remote}}}};
    entries.insert("modrinth.index.json", json({{"game", "minecraft"},
                                                {"formatVersion", 1},
                                                {"name", name},
                                                {"versionId", "2.0"},
                                                {"dependencies", deps},
                                                {"files", files}}));
    put(archive, zip(entries));
    downloads.content[remote] = mod;
  }

  QDir cache(const QString &name = "custom-runtime", bool managed = true) {
    const QDir slot(root.filePath("versions/" + name));
    put(slot.filePath(name + ".json"),
        json({{"id", "1.21.1"},
              {"mainClass", "fixture.Client"},
              {"javaVersion", QJsonObject{{"majorVersion", 21}}},
              {"downloads",
               QJsonObject{
                   {"client",
                    descriptor(client, "https://example.test/client.jar")}}}}));
    put(slot.filePath(name + ".jar"), client);
    put(slot.filePath("zml/version.json"), json({{"managed", managed},
                                                 {"minecraftVersion", "1.21.1"},
                                                 {"fabricVersion", "0.16.0"}}));
    return slot;
  }

  void provideRuntime() {
    const auto clientUrl = QStringLiteral("https://example.test/client.jar");
    const auto versionUrl = QStringLiteral("https://example.test/1.21.1.json");
    const auto meta =
        json({{"id", "1.21.1"},
              {"mainClass", "fixture.Client"},
              {"javaVersion", QJsonObject{{"majorVersion", 21}}},
              {"downloads",
               QJsonObject{{"client", descriptor(client, clientUrl)}}}});
    downloads.content.insert(clientUrl, client);
    downloads.content.insert(versionUrl, meta);
    downloads.content.insert(
        manifestUrl,
        json({{"versions",
               QJsonArray{QJsonObject{
                   {"id", "1.21.1"},
                   {"type", "release"},
                   {"url", versionUrl},
                   {"sha1", sha1(meta)},
                   {"releaseTime", "2025-01-01T00:00:00+00:00"}}}}}));
    downloads.content.insert(
        loaderUrl,
        json({{"id", "fabric-loader-0.16.0-1.21.1"},
              {"inheritsFrom", "1.21.1"},
              {"mainClass", "net.fabricmc.loader.impl.launch.knot.KnotClient"},
              {"libraries", QJsonArray{}}}));
  }

  migration::Request request() const {
    return {root, source, current, target.dirName(), true};
  }

  migration::Plan plan() const {
    const auto result = migration::planModrinth(request(), archive);
    if (!result)
      qFatal("Cannot preview fixture: %s", qPrintable(result.error()));
    return *result;
  }

  migration::Result<migration::Outcome>
  run(const migration::Plan &plan,
      const std::function<void(DownloadTaskPtr)> &task = {}) {
    migration::Operation operation(downloads, minecraft);
    QEventLoop loop;
    migration::Result<migration::Outcome> result =
        std::unexpected(QStringLiteral("timeout"));
    QObject::connect(&operation, &migration::Operation::succeeded, &loop,
                     [&](const auto &value) {
                       result = value;
                       loop.quit();
                     });
    QObject::connect(&operation, &migration::Operation::failed, &loop,
                     [&](const QString &error) {
                       result = std::unexpected(error);
                       loop.quit();
                     });
    if (task)
      QObject::connect(&operation, &migration::Operation::taskAdded, &loop,
                       task);
    QTimer::singleShot(0, &loop, [&] { operation.start(plan); });
    QTimer::singleShot(10000, &loop, &QEventLoop::quit);
    loop.exec();
    return result;
  }
};
} // namespace fixtures
