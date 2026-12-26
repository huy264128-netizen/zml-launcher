#include "InstallVersion/GameInstaller.hpp"
#include "GameInstance/LoaderDisplayName.hpp"
#include "LegacyLoaders_p.hpp"
#include "Download/DownloadManager.hpp"

#include <QCoreApplication>
#include <QDateTime>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QFile>
#include <QPointer>
#include <QPromise>
#include <QRegularExpression>
#include <QSet>
#include <QTemporaryDir>
#include <QTimer>
#include <QXmlStreamReader>
#include <expected>
#include <functional>
#include <utility>

namespace {
template <typename T> using Result = std::expected<T, QString>;
constexpr qint64 maxManifestBytes = 16 * 1024 * 1024;
constexpr int requestTimeoutMs = 30000;

// 下载管理器持有请求对象：安装器销毁或请求超时后，后台任务仍可能写文件。
// 请求取消后仍保留临时目录，等任务真正结束再清理。
class ManifestDownload final : public QObject {
  Q_DECLARE_TR_FUNCTIONS(ManifestDownload)
public:
  using Completion = std::function<void(Result<QByteArray>)>;

  ManifestDownload(DownloadManager &manager, Completion completion)
      : QObject(&manager), manager(manager), completion(std::move(completion)), timer(this) {
    timer.setInterval(250);
    connect(&timer, &QTimer::timeout, this, [this] {
      const QPointer<ManifestDownload> guard(this);
      this->manager.refreshTask(task);
      if (guard)
        checkTask();
    });
    connect(&manager, &DownloadManager::taskChanged, this,
            [this](const DownloadTaskPtr &changed) {
      if (task && changed == task)
        checkTask();
    });
  }

  void abandon() {
    completion = {};
    if (task && !finished)
      manager.cancelTask(task);
  }

  void start(const QUrl &url, const QString &source) {
    if (!completion) {
      deleteLater();
      return;
    }
    if (!directory.isValid()) {
      finish(std::unexpected(QCoreApplication::translate("InstallVersion", "无法创建存放版本列表的临时目录。")));
      return;
    }
    const QPointer<ManifestDownload> guard(this);
    const auto created = manager.downloadFor(DownloadTask::Category::Manifest,
                               {url.toString(QUrl::FullyEncoded)}, directory.path(),
                               "manifest", tr("%1 版本列表").arg(zml::loaderDisplayName(source)));
    if (!guard) return;
    task = created;
    if (!task) {
      finish(std::unexpected(QCoreApplication::translate("InstallVersion", "无法创建下载版本列表的任务，请检查下载服务。")));
      return;
    }
    elapsed.start();
    timer.start();
    if (!completion)
      manager.cancelTask(task);
    if (guard) checkTask(); // 支持在 download() 返回前已完成或失败的后端。
  }

private:
  DownloadManager &manager;
  Completion completion;
  QTemporaryDir directory;
  DownloadTaskPtr task;
  QTimer timer;
  bool finished = false;
  QElapsedTimer elapsed;
  qint64 spent = 0;
  bool suspended = false;

  void finish(Result<QByteArray> result) {
    if (finished)
      return;
    finished = true;
    timer.stop();
    deleteLater();
    auto callback = std::exchange(completion, {});
    if (callback)
      callback(std::move(result));
  }

  void checkTask() {
    if (finished || !task)
      return;
    const auto delta = elapsed.restart();
    if (!suspended)
      spent += delta;
    suspended = task->excludesStallTimeout();
    if (!task->isTerminal() && completion && spent >= requestTimeoutMs) {
      auto callback = std::exchange(completion, {});
      manager.cancelTask(task);
      return callback(std::unexpected(QCoreApplication::translate("InstallVersion", "获取版本列表超时，请检查网络连接后重试。")));
    }
    switch (task->state()) {
    case DownloadTask::State::Complete: {
      QFile file(directory.filePath("manifest"));
      if (!file.open(QIODevice::ReadOnly)) {
        finish(std::unexpected(QCoreApplication::translate("InstallVersion", "无法读取下载的版本列表：%1").arg(file.errorString())));
        return;
      }
      if (file.size() > maxManifestBytes) {
        file.close();
        finish(std::unexpected(QCoreApplication::translate("InstallVersion", "版本列表超过 16 MiB 的大小限制。")));
        return;
      }
      auto bytes = file.read(maxManifestBytes + 1);
      if (file.error() != QFileDevice::NoError || bytes.size() > maxManifestBytes) {
        file.close();
        finish(std::unexpected(QCoreApplication::translate("InstallVersion", "无法读取版本列表，或文件超过 16 MiB。")));
        return;
      }
      // 先关闭文件再发信号，槽函数可能同步销毁 DownloadManager。
      file.close();
      finish(std::move(bytes));
      return;
    }
    case DownloadTask::State::Failed:
      finish(std::unexpected(task->error().isEmpty()
                                 ? QCoreApplication::translate("InstallVersion", "版本列表下载失败，请检查网络连接和镜像源设置。") : task->error()));
      return;
    case DownloadTask::State::Removed:
      finish(std::unexpected(QCoreApplication::translate("InstallVersion", "版本列表的下载任务已被移除，请重新刷新列表。")));
      return;
    default: return;
    }
  }
};

Result<QJsonDocument> parseJson(const QByteArray &data) {
  QJsonParseError error;
  auto document = QJsonDocument::fromJson(data, &error);
  if (error.error != QJsonParseError::NoError)
    return std::unexpected(QCoreApplication::translate("InstallVersion", "无法解析版本列表中的 JSON 数据：%1").arg(error.errorString()));
  return document;
}

struct VanillaLists {
  QList<VanillaVersion> release, snapshot, oldBeta, oldAlpha;
};

Result<QStringList> parseMavenVersions(const QByteArray &data, const QString &expectedGroup,
                                       const QStringList &expectedArtifacts) {
  QXmlStreamReader xml(data);
  if (!xml.readNextStartElement() || xml.name() != u"metadata")
    return std::unexpected(QCoreApplication::translate("InstallVersion", "Maven 版本列表中缺少必要的信息。"));
  QString group, artifact;
  QStringList result;
  bool foundVersions = false;
  while (xml.readNextStartElement()) {
    if (xml.name() == u"groupId")
      group = xml.readElementText();
    else if (xml.name() == u"artifactId")
      artifact = xml.readElementText();
    else if (xml.name() == u"versioning") {
      while (xml.readNextStartElement()) {
        if (xml.name() != u"versions") {
          xml.skipCurrentElement();
          continue;
        }
        foundVersions = true;
        while (xml.readNextStartElement()) {
          if (xml.name() != u"version") {
            xml.skipCurrentElement();
            continue;
          }
          const auto version = xml.readElementText().trimmed();
          if (version.isEmpty())
            return std::unexpected(QCoreApplication::translate("InstallVersion", "Maven 版本列表中有空的版本号。"));
          result.append(version);
        }
      }
    } else {
      xml.skipCurrentElement();
    }
  }
  // 继续读取以识别截断的 XML 或根元素后的非法内容。
  while (!xml.atEnd())
    xml.readNext();
  if (xml.hasError())
    return std::unexpected(QCoreApplication::translate("InstallVersion", "无法解析 Maven 版本列表：%1").arg(xml.errorString()));
  if (group != expectedGroup || !expectedArtifacts.contains(artifact) || !foundVersions)
    return std::unexpected(QCoreApplication::translate("InstallVersion", "Maven 版本列表格式不符合预期。"));
  result.removeDuplicates();
  return result;
}

// 返回 {Minecraft 版本, 加载器版本}。仅按官方 Maven 版本号的前缀规则分组。
Result<QPair<QString, QString>> neoForgeVersion(const QString &version) {
  static const QRegularExpression legacy(QStringLiteral(R"(^(1\.20\.1)-(.+)$)"));
  // 官方旧 forge artifact 中也存在未带 MC 前缀的 47.1.82。
  static const QRegularExpression bareLegacy(QStringLiteral(R"(^47\.1\.\d+$)"));
  static const QRegularExpression classic(QStringLiteral(R"(^(2[01])\.(\d+)\.\d+(?:-beta)?$)"));
  static const QRegularExpression yearly(QStringLiteral(
      R"(^(\d{2,})\.(\d+)\.(\d+)\.\d+(?:-(?:beta|alpha\.\d+))?(?:\+((?:snapshot|pre|rc)-\d+))?$)"));
  static const QRegularExpression special(QStringLiteral(R"(^0\.([A-Za-z0-9_-]+)\.\d+(?:-beta)?$)"));
  if (const auto match = legacy.match(version); match.hasMatch())
    return QPair{match.captured(1), match.captured(2)};
  if (bareLegacy.match(version).hasMatch())
    return QPair{QStringLiteral("1.20.1"), version};
  if (const auto match = classic.match(version); match.hasMatch()) {
    auto minecraftVersion = "1." + match.captured(1);
    if (match.captured(2).toInt() != 0)
      minecraftVersion += '.' + match.captured(2);
    return QPair{minecraftVersion, version};
  }
  if (const auto match = yearly.match(version); match.hasMatch() && match.captured(1).toInt() >= 26) {
    auto minecraftVersion = match.captured(1) + '.' + match.captured(2);
    if (match.captured(3).toInt() != 0)
      minecraftVersion += '.' + match.captured(3);
    if (!match.captured(4).isEmpty())
      minecraftVersion += '-' + match.captured(4);
    return QPair{minecraftVersion, version};
  }
  if (const auto match = special.match(version); match.hasMatch())
    return QPair{match.captured(1), version};
  return std::unexpected(QCoreApplication::translate("InstallVersion", "无法根据 NeoForge 版本号 %1 判断对应的 Minecraft 版本。").arg(version));
}

using LoaderVersions = QHash<QString, QStringList>;

Result<QJsonObject> parseObject(const QByteArray &data) {
  auto document = parseJson(data);
  if (!document)
    return std::unexpected(document.error());
  if (!document->isObject())
    return std::unexpected(QCoreApplication::translate("InstallVersion", "版本列表格式无效，应为 JSON 对象。"));
  return document->object();
}

Result<QJsonArray> parseArray(const QByteArray &data) {
  auto document = parseJson(data);
  if (!document)
    return std::unexpected(document.error());
  if (!document->isArray())
    return std::unexpected(QCoreApplication::translate("InstallVersion", "版本列表格式无效，应为 JSON 数组。"));
  return document->array();
}

} // namespace

GameInstaller::GameInstaller(DownloadManager &manager, QObject *parent, bool fetchAllManifests)
    : QObject(parent), downloadManager(manager) {
  if (!fetchAllManifests)
    return;
  fetchVanillaManifest();
  fetchForgeManifest();
  fetchNeoForgeManifest();
  fetchFabricManifest();
  fetchOptiFineManifest();
  fetchLiteLoaderManifest();
  fetchRiftManifest();
  fetchCleanroomLoaderManifest();
  fetchQuiltManifest();
}

QFuture<GameInstaller::ManifestResult> GameInstaller::fetchManifest(
    const QString &source, const QList<QUrl> &urls) {
  Q_ASSERT(!pendingRequests.contains(source));
  Q_ASSERT(!urls.isEmpty());
  struct Batch {
    qsizetype remaining = 0;
    bool finished = false;
    QList<QByteArray> bodies;
    QPromise<ManifestResult> promise;
  };
  auto batch = QSharedPointer<Batch>::create();
  batch->remaining = urls.size();
  batch->bodies.resize(urls.size());
  batch->promise.start();
  auto future = batch->promise.future();
  auto *operation = new QObject(this);
  pendingRequests.insert(source, operation);
  connect(operation, &QObject::destroyed, this, [this, source, operation] {
    if (pendingRequests.value(source) == operation)
      pendingRequests.remove(source);
  });
  const QPointer<GameInstaller> guard(this);
  const QPointer<QObject> operationGuard(operation);
  for (qsizetype i = 0; i < urls.size(); ++i) {
    auto *download = new ManifestDownload(downloadManager,
            [guard, batch, operationGuard, source, i](Result<QByteArray> result) {
      if (batch->finished)
        return;
      if (result) {
        batch->bodies[i] = std::move(*result);
        if (--batch->remaining != 0)
          return;
      }
      batch->finished = true;
      // 在返回结果前释放在途标记，后续处理可以立即重试。
      if (guard)
        guard->pendingRequests.remove(source);
      if (operationGuard)
        operationGuard->deleteLater();
      if (result)
        batch->promise.addResult(ManifestResult(std::move(batch->bodies)));
      else
        batch->promise.addResult(ManifestResult(std::unexpected(result.error())));
      batch->promise.finish();
    });
    connect(operation, &QObject::destroyed, download, &ManifestDownload::abandon);
    QTimer::singleShot(0, download, [download, url = urls[i], source] { download->start(url, source); });
  }
  return future;
}

void GameInstaller::fetchVanillaManifest() {
  if (pendingRequests.contains("vanilla"))
    return;
  completedManifests.reset(Vanilla);
  fetchManifest("vanilla", {QUrl("https://piston-meta.mojang.com/mc/game/version_manifest_v2.json")})
      .then([](ManifestResult bodies) -> Result<VanillaLists> {
    if (!bodies)
      return std::unexpected(bodies.error());
    const auto &data = bodies->first();
    const auto document = parseJson(data);
    if (!document)
      return std::unexpected(document.error());
    if (!document->isObject() || !document->object().value("versions").isArray())
      return std::unexpected(QCoreApplication::translate("InstallVersion", "下载的文件中缺少 Minecraft 原版版本列表。"));

    VanillaLists result;
    QSet<QString> ids;
    static const QRegularExpression sha1Pattern(QStringLiteral("^[0-9a-fA-F]{40}$"));
    const auto versions = document->object().value("versions").toArray();
    if (versions.isEmpty())
      return std::unexpected(QCoreApplication::translate("InstallVersion", "Minecraft 原版版本列表为空。"));
    for (const auto &value : versions) {
      const auto entry = value.toObject();
      VanillaVersion version{entry.value("id").toString(), entry.value("type").toString(),
                             QUrl(entry.value("url").toString()),
                             entry.value("sha1").toString(),
                             entry.value("releaseTime").toString()};
      if (version.id.isEmpty() || ids.contains(version.id) ||
          !version.url.isValid() || version.url.scheme() != "https" ||
          version.url.host().isEmpty() || !sha1Pattern.match(version.sha1).hasMatch() ||
          !QDateTime::fromString(version.releaseTime, Qt::ISODate).isValid())
        return std::unexpected(QCoreApplication::translate("InstallVersion", "Minecraft 原版版本列表中有无效记录。"));
      ids.insert(version.id);
      if (version.type == "release")
        result.release.append(version);
      else if (version.type == "snapshot")
        result.snapshot.append(version);
      else if (version.type == "old_beta")
        result.oldBeta.append(version);
      else if (version.type == "old_alpha")
        result.oldAlpha.append(version);
      else
        return std::unexpected(QCoreApplication::translate("InstallVersion", "无法识别 Minecraft 版本类型：%1").arg(version.type));
    }
    return result;
  }).then(this, [this](Result<VanillaLists> parsed) {
    if (!parsed) {
      emit manifestFetchFailed("vanilla", parsed.error());
      return;
    }
    release = std::move(parsed->release);
    snapshot = std::move(parsed->snapshot);
    old_beta = std::move(parsed->oldBeta);
    old_alpha = std::move(parsed->oldAlpha);
    completedManifests.set(Vanilla);
    emit ready(Vanilla);
  });
}

void GameInstaller::fetchForgeManifest() {
  if (pendingRequests.contains("forge"))
    return;
  completedManifests.reset(Forge);
  fetchManifest("forge", {QUrl("https://files.minecraftforge.net/net/minecraftforge/forge/maven-metadata.json")})
      .then([](ManifestResult bodies) -> Result<LoaderVersions> {
    if (!bodies)
      return std::unexpected(bodies.error());
    const auto &data = bodies->first();
    auto root = parseObject(data);
    if (!root)
      return std::unexpected(root.error());
    LoaderVersions result;
    for (auto it = root->begin(); it != root->end(); ++it) {
      if (it.key().isEmpty() || !it.value().isArray())
        return std::unexpected(QCoreApplication::translate("InstallVersion", "Forge 版本列表格式无效。"));
      const auto prefix = it.key() + '-';
      QStringList versions;
      for (const auto &value : it.value().toArray()) {
        const auto coordinate = value.toString();
        if (!coordinate.startsWith(prefix) || coordinate.size() == prefix.size())
          return std::unexpected(QCoreApplication::translate("InstallVersion", "Forge 版本列表中的版本编号无效。"));
        versions.append(coordinate.mid(prefix.size()));
      }
      result.insert(it.key(), std::move(versions));
    }
    return result;
  }).then(this, [this](Result<LoaderVersions> parsed) {
    if (!parsed) {
      emit manifestFetchFailed("forge", parsed.error());
      return;
    }
    for (auto &versions : *parsed)
      versions.removeDuplicates();
    forge = std::move(*parsed);
    completedManifests.set(Forge);
    emit ready(Forge);
  });
}

void GameInstaller::fetchNeoForgeManifest() {
  if (pendingRequests.contains("neoforge"))
    return;
  completedManifests.reset(NeoForge);
  // 官方 1.20.1 与后续版本分在两个 artifact，固定获取两份完整 XML。
  fetchManifest("neoforge", {QUrl("https://maven.neoforged.net/releases/net/neoforged/neoforge/maven-metadata.xml"),
                 QUrl("https://maven.neoforged.net/releases/net/neoforged/forge/maven-metadata.xml")})
      .then([](ManifestResult bodies) -> Result<LoaderVersions> {
    if (!bodies)
      return std::unexpected(bodies.error());
    LoaderVersions result;
    for (const auto &data : *bodies) {
      auto versions = parseMavenVersions(data, "net.neoforged", {"neoforge", "forge"});
      if (!versions)
        return std::unexpected(versions.error());
      for (const auto &version : *versions) {
        auto mapped = neoForgeVersion(version);
        if (!mapped)
          return std::unexpected(mapped.error());
        result[mapped->first].append(mapped->second);
      }
    }
    return result;
  }).then(this, [this](Result<LoaderVersions> parsed) {
    if (!parsed) {
      emit manifestFetchFailed("neoforge", parsed.error());
      return;
    }
    for (auto &versions : *parsed)
      versions.removeDuplicates();
    neoforge = std::move(*parsed);
    completedManifests.set(NeoForge);
    emit ready(NeoForge);
  });
}

void GameInstaller::fetchFabricManifest() { fetchMetaManifest(Fabric); }
void GameInstaller::fetchQuiltManifest() { fetchMetaManifest(Quilt); }

void GameInstaller::fetchMetaManifest(ManifestType type) {
  const bool isQuilt = type == Quilt;
  const QString source = isQuilt ? "quilt" : "fabric";
  if (pendingRequests.contains(source))
    return;
  completedManifests.reset(type);
  const QUrl url(isQuilt ? "https://meta.quiltmc.org/v3/versions"
                         : "https://meta.fabricmc.net/v2/versions");
  fetchManifest(source, {url})
      .then([isQuilt](ManifestResult bodies) -> Result<LoaderVersions> {
    if (!bodies)
      return std::unexpected(bodies.error());
    const auto &data = bodies->first();
    auto root = parseObject(data);
    if (!root)
      return std::unexpected(root.error());
    // Quilt 的 game 也包含不再提供 hashed 映射的版本。
    const auto games = root->value(isQuilt ? "game" : "intermediary");
    if (!games.isArray() || !root->value("loader").isArray())
      return std::unexpected(QCoreApplication::translate("InstallVersion", "加载器信息中缺少 Minecraft 或加载器版本列表。"));
    QStringList versions;
    for (const auto &value : root->value("loader").toArray()) {
      const auto version = value.toObject().value("version").toString();
      if (version.isEmpty())
        return std::unexpected(QCoreApplication::translate("InstallVersion", "加载器版本号无效。"));
      versions.append(version);
    }
    versions.removeDuplicates();
    LoaderVersions result;
    for (const auto &value : games.toArray()) {
      const auto minecraftVersion = value.toObject().value("version").toString();
      if (minecraftVersion.isEmpty())
        return std::unexpected(QCoreApplication::translate("InstallVersion", "加载器列表中有无效的 Minecraft 版本号。"));
      result.insert(minecraftVersion, versions);
    }
    return result;
  }).then(this, [this, source, type](Result<LoaderVersions> parsed) {
    if (!parsed) {
      emit manifestFetchFailed(source, parsed.error());
      return;
    }
    (type == Quilt ? quilt : fabric) = std::move(*parsed);
    completedManifests.set(type);
    emit ready(type);
  });
}

void GameInstaller::fetchOptiFineManifest() {
  if (pendingRequests.contains("optifine"))
    return;
  completedManifests.reset(OptiFine);
  fetchManifest("optifine", {QUrl("https://bmclapi2.bangbang93.com/optifine/versionList")})
      .then([](ManifestResult bodies) -> Result<LoaderVersions> {
    if (!bodies)
      return std::unexpected(bodies.error());
    const auto &data = bodies->first();
    auto entries = parseArray(data);
    if (!entries)
      return std::unexpected(entries.error());
    LoaderVersions result;
    for (const auto &value : *entries) {
      const auto entry = value.toObject();
      const auto minecraftVersion = entry.value("mcversion").toString();
      const auto type = entry.value("type").toString();
      const auto patch = entry.value("patch").toString();
      if (minecraftVersion.isEmpty() || type.isEmpty() || patch.isEmpty())
        return std::unexpected(QCoreApplication::translate("InstallVersion", "OptiFine 版本列表中有无效记录。"));
      result[minecraftVersion].append(type + '_' + patch);
    }
    return result;
  }).then(this, [this](Result<LoaderVersions> parsed) {
    if (!parsed) {
      emit manifestFetchFailed("optifine", parsed.error());
      return;
    }
    for (auto &versions : *parsed)
      versions.removeDuplicates();
    optifine = std::move(*parsed);
    completedManifests.set(OptiFine);
    emit ready(OptiFine);
  });
}

void GameInstaller::fetchLiteLoaderManifest() {
  if (pendingRequests.contains("liteloader"))
    return;
  completedManifests.reset(LiteLoader);
  fetchManifest("liteloader", {QUrl(LegacyLoaders::liteManifest)})
      .then([](ManifestResult bodies) -> Result<LoaderVersions> {
    if (!bodies)
      return std::unexpected(bodies.error());
    const auto &data = bodies->first();
    auto root = parseObject(data);
    if (!root)
      return std::unexpected(root.error());
    if (!root->value("versions").isObject())
      return std::unexpected(QCoreApplication::translate("InstallVersion", "下载的文件中缺少 LiteLoader 版本列表。"));
    LoaderVersions result;
    const auto versions = root->value("versions").toObject();
    for (auto entryIt = versions.begin(); entryIt != versions.end(); ++entryIt) {
      if (entryIt.key().isEmpty() || !entryIt.value().isObject())
        return std::unexpected(QCoreApplication::translate("InstallVersion", "LiteLoader 列表中的 Minecraft 版本信息无效。"));
      const auto entry = entryIt.value().toObject();
      bool foundStream = false;
      QStringList buildsForGame;
      for (const auto &streamName : {"artefacts", "snapshots"}) {
        if (!entry.contains(streamName))
          continue;
        const auto stream = entry.value(streamName).toObject();
        if (!stream.value("com.mumfrey:liteloader").isObject())
          return std::unexpected(QCoreApplication::translate("InstallVersion", "LiteLoader 缺少安装文件信息。"));
        foundStream = true;
        const auto builds = stream.value("com.mumfrey:liteloader").toObject();
        for (auto it = builds.begin(); it != builds.end(); ++it) {
          const auto version = it.value().toObject().value("version").toString();
          if (version.isEmpty())
            return std::unexpected(QCoreApplication::translate("InstallVersion", "LiteLoader 构建版本无效。"));
          buildsForGame.append(version);
        }
      }
      if (!foundStream)
        return std::unexpected(QCoreApplication::translate("InstallVersion", "LiteLoader 版本列表缺少正式版或快照版信息。"));
      result.insert(entryIt.key(), std::move(buildsForGame));
    }
    return result;
  }).then(this, [this](Result<LoaderVersions> parsed) {
    if (!parsed) {
      emit manifestFetchFailed("liteloader", parsed.error());
      return;
    }
    for (auto &versions : *parsed)
      versions.removeDuplicates();
    liteloader = std::move(*parsed);
    completedManifests.set(LiteLoader);
    emit ready(LiteLoader);
  });
}

void GameInstaller::fetchRiftManifest() {
  if (pendingRequests.contains("rift"))
    return;
  completedManifests.reset(Rift);
  fetchManifest("rift", {QUrl("https://api.github.com/repos/DimensionalDevelopment/Rift/releases?per_page=100")})
      .then([](ManifestResult bodies) -> Result<LoaderVersions> {
    if (!bodies)
      return std::unexpected(bodies.error());
    const auto &data = bodies->first();
    auto entries = parseArray(data);
    if (!entries)
      return std::unexpected(entries.error());
    LoaderVersions result;
    for (const auto &value : *entries) {
      const auto entry = value.toObject();
      if (!entry.value("draft").isBool() || !entry.value("assets").isArray() ||
          entry.value("tag_name").toString().isEmpty())
        return std::unexpected(QCoreApplication::translate("InstallVersion", "Rift 版本信息无效。"));
      if (entry.value("draft").toBool())
        continue;
      auto version = entry.value("tag_name").toString();
      if (version.startsWith('v'))
        version.remove(0, 1);
      const auto jarName = "Rift-" + version + ".jar";
      for (const auto &asset : entry.value("assets").toArray()) {
        if (asset.toObject().value("name").toString() == jarName) {
          result[LegacyLoaders::riftMinecraft(version)].append(version);
          break;
        }
      }
    }
    return result;
  }).then(this, [this](Result<LoaderVersions> parsed) {
    if (!parsed) {
      emit manifestFetchFailed("rift", parsed.error());
      return;
    }
    for (auto &versions : *parsed)
      versions.removeDuplicates();
    rift = std::move(*parsed);
    completedManifests.set(Rift);
    emit ready(Rift);
  });
}

void GameInstaller::fetchCleanroomLoaderManifest() {
  if (pendingRequests.contains("cleanroomLoader"))
    return;
  completedManifests.reset(CleanroomLoader);
  fetchManifest("cleanroomLoader", {QUrl("https://maven.cleanroommc.com/com/cleanroommc/cleanroom/maven-metadata.xml")})
      .then([](ManifestResult bodies) -> Result<LoaderVersions> {
    if (!bodies)
      return std::unexpected(bodies.error());
    const auto &data = bodies->first();
    auto versions = parseMavenVersions(data, "com.cleanroommc", {"cleanroom"});
    if (!versions)
      return std::unexpected(versions.error());
    return LoaderVersions{{"1.12.2", std::move(*versions)}};
  }).then(this, [this](Result<LoaderVersions> parsed) {
    if (!parsed) {
      emit manifestFetchFailed("cleanroomLoader", parsed.error());
      return;
    }
    for (auto &versions : *parsed)
      versions.removeDuplicates();
    cleanroomLoader = std::move(*parsed);
    completedManifests.set(CleanroomLoader);
    emit ready(CleanroomLoader);
  });
}
