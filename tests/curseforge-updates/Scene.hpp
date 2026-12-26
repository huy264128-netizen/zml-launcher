#pragma once

#include "../modupdates/Fixture.hpp"
#include "../resources/MockApi.hpp"
#include "InstallVersion/PackImport.hpp"
#include "ModSource/CurseForgeSource.hpp"
#include "ModUpdate/CurseForgeUpdates.hpp"
#include <QUrlQuery>
#include <QtConcurrentRun>

namespace cfTest {
using namespace ModUpdate;
using Channel = ModRelease::Channel;

template <class Function> auto worker(Function function) {
  const auto future = QtConcurrent::run(std::move(function));
  if (!QTest::qWaitFor([&] { return future.isFinished(); }, 15000))
    qFatal("CurseForge worker timed out");
  return future.result();
}

inline QJsonObject dep(int project, int relation = 3) {
  return {{"modId", project}, {"relationType", relation}};
}
inline QJsonObject pin(int project, int file, bool required = true) {
  return {{"projectID", project}, {"fileID", file}, {"required", required}};
}
inline QJsonObject manifest(QString version, QJsonArray files) {
  const QJsonObject loader{{"id", "fabric-0.16"}, {"primary", true}};
  const QJsonObject runtime{{"version", "1.21"},
                            {"modLoaders", QJsonArray{loader}}};
  return {{"manifestType", "minecraftModpack"},
          {"manifestVersion", 1},
          {"name", "示例包"},
          {"version", version},
          {"overrides", "custom"},
          {"minecraft", runtime},
          {"files", files}};
}

class Scene : public fixture::Fixture {
public:
  MockApi api;
  QMap<int, QJsonObject> mods, files;
  QMap<int, QByteArray> bytes;
  int pageSize = 20;
  int tasks = 0;
  int callbacks = 0;
  bool wrongThread = false;

  explicit Scene(bool separateIndex = false) : Fixture(separateIndex) {
    if (!temp.isValid() || !api.listen(QHostAddress::LocalHost))
      qFatal("Cannot initialize temporary instance or local mock server");
    CurseForgeSource::setFixturePort(api.serverPort());
    if (!CurseForgeSource::setSessionKey("mock-token"))
      qFatal("Mock credential rejected");
    api.respond = [this](const MockApi::Request &request) {
      return reply(request);
    };
  }
  ~Scene() {
    CurseForgeSource::setSessionKey({});
    CurseForgeSource::setFixturePort(0);
  }

  QJsonDocument reply(const MockApi::Request &req) const {
    const auto path = req.url.path();
    QJsonArray rows;
    QJsonObject response;
    if (req.method == "POST") {
      const bool wantFiles = path == "/v1/mods/files";
      const auto ids =
          req.body.value(wantFiles ? "fileIds" : "modIds").toArray();
      // 故意倒序，不能依赖服务端响应顺序。
      for (const auto &id : ids) {
        const auto &map = wantFiles ? files : mods;
        if (map.contains(id.toInt()))
          rows.prepend(map.value(id.toInt()));
      }
    } else {
      const auto parts = path.split('/');
      const int project = parts.value(3).toInt();
      if (parts.size() == 4)
        return QJsonDocument(QJsonObject{{"data", mods.value(project)}});
      if (parts.size() == 6)
        return QJsonDocument(
            QJsonObject{{"data", files.value(parts.last().toInt())}});
      const int index = QUrlQuery(req.url).queryItemValue("index").toInt();
      int count = 0;
      for (const auto &file : files)
        if (file["modId"].toInt() == project && count++ >= index &&
            rows.size() < pageSize)
          rows.append(file);
      response["pagination"] = QJsonObject{{"index", index},
                                           {"totalCount", count},
                                           {"resultCount", rows.size()}};
    }
    response["data"] = rows;
    return QJsonDocument(response);
  }
  QString path(const QString &relative) const {
    return t.instance.filePath(relative);
  }
  QByteArray read(const QString &relative) const {
    return fixture::read(path(relative));
  }
  QString url(int file) const {
    return files.value(file)["downloadUrl"].toString();
  }
  void addFile(int project, int id, QString name, QJsonArray deps = {},
               int kind = 6, QByteArray payload = {}) {
    auto mod = MockApi::project(kind);
    mod["id"] = project;
    mod["name"] = "Demo " + QString::number(project);
    mods[project] = mod;
    if (payload.isEmpty())
      payload = kind == 6
                    ? fixture::jar("test" + QString::number(project),
                                   QString::number(id))
                    : fixture::zip({{"pack.mcmeta", QByteArray::number(id)}});
    auto file = MockApi::file(name, payload, "1.21");
    file["gameVersions"] = QJsonArray{"1.21", "Fabric"};
    file["modId"] = project;
    file["id"] = id;
    file["fileDate"] =
        QDateTime::fromSecsSinceEpoch(1700000000 + id, QTimeZone::UTC)
            .toString(Qt::ISODateWithMs);
    file["downloadUrl"] = "https://mediafilez.forgecdn.net/fixture/" +
                          QString::number(id) + "/asset";
    file["dependencies"] = deps;
    files[id] = file;
    bytes[id] = payload;
    downloads.payloads[url(id)] = payload;
  }

  bool installFile(int id, bool shared = false) {
    const auto file = files.value(id);
    const auto name = file["fileName"].toString();
    const auto project = QString::number(file["modId"].toInt());
    const auto input = temp.filePath("input/" + name);
    if (!fixture::write(input, bytes.value(id)))
      return false;
    const auto descriptor = fixture::file(name, bytes.value(id), url(id));
    const ModRef ref{"curseforge", project, QString::number(id)};
    const auto result = t.library().install(
        ref, descriptor, instanceModDirectory(t.instance, true), input);
    if (!result ||
        (shared && !t.library().install(ref, descriptor,
                                        instanceModDirectory(peer, true))))
      return false;
    t.index.rebuild();
    t.index.ready().waitForFinished();
    for (auto rec : t.index.records()) {
      if (rec.fileName != name)
        continue;
      rec.sourceId = ref.sourceId;
      rec.projectId = ref.projectId;
      rec.releaseId = ref.releaseId;
      rec.libraryEntry = result->entryName;
      return t.index.upsert(rec).has_value();
    }
    return false;
  }

  QString archive(const QJsonObject &data,
                  const QMap<QString, QByteArray> &overrides = {},
                  bool jsonOnly = false) {
    const auto file = temp.filePath(data["version"].toString() +
                                    (jsonOnly ? ".json" : ".zip"));
    const auto manifest = QJsonDocument(data).toJson();
    QMap<QString, QByteArray> contents{{"manifest.json", manifest}};
    for (auto it = overrides.begin(); it != overrides.end(); ++it)
      contents.insert("custom/" + it.key(), it.value());
    if (!fixture::write(file, jsonOnly ? manifest : fixture::zip(contents)))
      qFatal("Cannot prepare simulated pack");
    return file;
  }

  // 走现有导入解析、共享库和来源登记接口，只用内存响应填充下载暂存文件。
  std::shared_ptr<Modpack> linkedPack(const QString &file,
                                      bool optional = false) {
    auto opened = PackImport::open(file, t.root);
    if (!opened || !opened->prepare(t.library(), optional))
      return {};
    for (const auto &item : opened->pack->files)
      if (!fixture::write(item.path,
                          downloads.payloads.value(item.url.toString())))
        return {};
    if (!opened->linkFiles(t.library()))
      return {};
    return opened->pack;
  }

  bool importOriginal(const QString &file, bool optional = false) {
    const auto pack = linkedPack(file, optional);
    if (!pack)
      return false;
    const auto &game = pack->game;
    for (const auto &entry :
         game.entryList(QDir::AllEntries | QDir::NoDotAndDotDot))
      if (!QDir().rename(game.filePath(entry), path(entry)))
        return false;
    t.index.rebuild();
    t.index.ready().waitForFinished();
    return PackImport::recordOrigins(t.instance, pack->updateManifest, t.index,
                                     t.library())
        .has_value();
  }

  Catalog check(Channel channel = Channel::Stable,
                IndexMode mode = IndexMode::Refresh) {
    return worker([=, target = t] {
      return checkSourceMods(target, curseForge(), channel, mode);
    });
  }
  SourcePlan plan(const Catalog &catalog,
                  const QMap<QString, QString> &selected) {
    return worker(
        [=] { return planSourceMods(catalog, selected, curseForge()); });
  }
  SourcePlan packPlan(const QString &file, bool associate = false,
                      OptionalFiles optional = OptionalFiles::KeepInstalled) {
    return worker([=, target = t] {
      return associate ? associateCurseForgePack(target, file, optional)
                       : planCurseForgePack(target, file, optional);
    });
  }
  QString applyPlan(const SourcePlan &plan, Cancellation cancel = {}) {
    std::optional<Result<void>> result;
    plan.apply(
        downloads,
        [&](const DownloadTaskPtr &task) {
          ++tasks;
          wrongThread |=
              !task || downloads.thread() != QThread::currentThread();
        },
        [&](Result<void> status) {
          ++callbacks;
          wrongThread |= downloads.thread() != QThread::currentThread();
          result = std::move(status);
        },
        cancel);
    if (!QTest::qWaitFor([&] { return result.has_value(); }, 15000))
      qFatal("CurseForge apply timed out");
    return *result ? QString{} : result->error();
  }
};
} // namespace cfTest
