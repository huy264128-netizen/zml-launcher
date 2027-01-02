#include "VersionAssistantInternal_p.hpp"
#include <QFileInfo>
#include <QJsonDocument>

namespace zml::agent::detail::versions {
namespace {
constexpr qint64 MiB = 1024 * 1024;

QByteArray identity(const FileIdentity &id) {
  return QByteArray::number(qulonglong(id[0])) + ':' +
         QByteArray::number(qulonglong(id[1])) + ':' +
         QByteArray::number(qulonglong(id[2]));
}

bool folderIsSafe(const QString &path, bool optional = false) {
  const QFileInfo item(path);
  return !item.isSymLink() && !item.isJunction() &&
         ((optional && !item.exists()) ||
          (item.isDir() && directoryIdentity(item.filesystemFilePath())));
}

// 先校验文件身份，后读取，摘要和 inode 都用于确认后的复核。
std::optional<QByteArray> read(const QString &path, QByteArray &stamp,
                               qint64 limit, bool optional = false) {
  const QFileInfo file(path);
  if (file.isSymLink() || file.isJunction())
    return {};
  if (optional && !file.exists()) {
    stamp.append(" absent ");
    return QByteArray{};
  }
  const auto id = regularFileIdentity(file.filesystemFilePath());
  if (!id || file.size() <= 0 || file.size() > limit ||
      hardLinkCount(file.filesystemFilePath()) != 1u)
    return {};
  QFile input(path);
  if (!input.open(QIODevice::ReadOnly))
    return {};
  auto bytes = input.read(limit + 1);
  if (bytes.size() != file.size() || input.error() != QFileDevice::NoError ||
      id != regularFileIdentity(file.filesystemFilePath()) ||
      hardLinkCount(file.filesystemFilePath()) != 1u)
    return {};
  stamp += identity(*id) + ':' + digest(bytes).toLatin1();
  return bytes;
}

bool component(const QString &name) {
  return !name.isEmpty() && name != "." && name != ".." &&
         !name.contains('/') && !name.contains('\\') && !name.contains(':') &&
         !name.contains(QChar::Null);
}

bool matches(const Scope &scope, const QJsonObject &config) {
  if ((config.contains("selectedJvm") && !config["selectedJvm"].isString()) ||
      (config.contains("useGraalVM") && !config["useGraalVM"].isBool()) ||
      config["selectedJvm"].toString() != scope.selectedJvm ||
      config["useGraalVM"].toBool() != scope.native)
    return false;
  if (scope.asVersion)
    return true;
  if (config["mmcPatchHash"].toString() != scope.required.mmcPatchHash ||
      config["minecraftVersion"].toString() != scope.required.minecraftVersion)
    return false;
  for (const auto &entry : loaders()) {
    const auto field = entry.key == "cleanroomloader"
                           ? QStringLiteral("cleanroomLoaderVersion")
                           : entry.key + "Version";
    if ((config.contains(field) && !config[field].isString()) ||
        config[field].toString() != scope.required.*entry.field)
      return false;
  }
  return true;
}

// loadJson 已负责解析和合并。这里只限定元数据的读取范围，并绑定整个继承链。
// 不允许将其他非托管实例的 JAR 作为当前实例的写入目标。
struct Chain {
  QString stamp;
  QSet<QString> jars;
};

std::optional<Chain> chain(const Scope &scope, const Version &version) {
  const QDir versions(scope.root.filePath("versions"));
  if (!scope.valid() || !folderIsSafe(versions.absolutePath()) ||
      !version.directory.isAbsolute() ||
      version.directory.absolutePath() !=
          versions.filePath(version.directory.dirName()))
    return {};
  auto name = version.directory.dirName();
  Chain result;
  QByteArray stamp;
  qint64 budget = 32 * MiB;
  for (int depth = 0; depth < 64; ++depth) {
    if (!component(name))
      return {};
    const QDir dir(versions.filePath(name));
    const auto file = dir.filePath(name + ".jar");
    if (result.jars.contains(file) || !folderIsSafe(dir.absolutePath()) ||
        !folderIsSafe(dir.filePath("zml"), true))
      return {};
    const auto id =
        directoryIdentity(QFileInfo(dir.absolutePath()).filesystemFilePath());
    if (!id)
      return {};
    stamp += identity(*id);
    auto json = read(dir.filePath(name + ".json"), stamp,
                     std::min<qint64>(16 * MiB, budget));
    auto meta = read(dir.filePath("zml/version.json"), stamp, 64 * 1024, true);
    if (!json || !meta)
      return {};
    budget -= json->size();
    const bool selectedInstance =
        scope.asVersion && dir.absolutePath() == scope.folder.path;
    const bool managed =
        QJsonDocument::fromJson(*meta).object()["managed"].toBool();
    if (managed == selectedInstance)
      return {};
    result.jars.insert(file);
    const auto object = QJsonDocument::fromJson(*json).object();
    if (object.isEmpty())
      return {};
    if (!object.contains("inheritsFrom")) {
      result.stamp = scope.ref(stamp);
      return result;
    }
    name = object["inheritsFrom"].toString();
  }
  return {};
}

QString category(VersionInstallFile::Kind kind) {
  using enum VersionInstallFile::Kind;
  switch (kind) {
  case Client:
    return "client";
  case Library:
    return "library";
  case Native:
    return "native";
  case AssetIndex:
    return "assetIndex";
  case Logging:
    return "logging";
  case Asset:
    return "asset";
  }
  return {};
}
} // namespace

bool Scope::valid() const {
  return component(name) && folder.valid() && root.isAbsolute() &&
         directoryIdentity(
             QFileInfo(root.absolutePath()).filesystemFilePath()) == rootId &&
         folder.path ==
             root.filePath((asVersion ? "versions/" : "instances/") + name) &&
         folder.allows("zml", true) &&
         folderIsSafe(root.filePath("zml"), true) &&
         folderIsSafe(root.filePath("versions"), true) &&
         folderIsSafe(root.filePath("instances"), true);
}

QString Scope::ref(const QByteArray &bytes) const {
  return digest(identity(rootId) + '/' + identity(*folder.id) + '/' + bytes)
      .left(20);
}

std::optional<Settings> readSettings(const Scope &scope) {
  if (!scope.valid() || !scope.folder.allows("zml/config.json") ||
      !scope.folder.allows("zml/jvmArgs.json") ||
      !scope.folder.allows("zml/instance-id.json"))
    return {};
  const QDir game(scope.folder.path);
  const auto directory =
      directoryIdentity(QFileInfo(game.filePath("zml")).filesystemFilePath());
  if (!directory &&
      (!scope.asVersion || QFileInfo::exists(game.filePath("zml"))))
    return {};
  // 导入的版本绑定实例在首次保存前可以没有 zml 或 config.json。
  // 只接受该实例本身的版本文件，拒绝已改为托管存储的目录。
  QByteArray stamp;
  if (scope.asVersion) {
    QByteArray marker;
    const auto meta =
        read(game.filePath("zml/version.json"), marker, 64 * 1024, true);
    if (!meta || !read(game.filePath(scope.name + ".json"), stamp, 16 * MiB))
      return {};
    const auto doc = QJsonDocument::fromJson(*meta);
    const auto managed = doc.object().value("managed");
    if (!meta->isEmpty() &&
        (!doc.isObject() || (!managed.isUndefined() && managed != false)))
      return {};
  }
  auto configBytes =
      read(game.filePath("zml/config.json"), stamp, MiB, scope.asVersion);
  auto jvmBytes = read(game.filePath("zml/jvmArgs.json"), stamp, MiB, true);
  if (!configBytes || !jvmBytes ||
      !read(game.filePath("zml/instance-id.json"), stamp, 4096, true) ||
      !zml::instances::instanceId(game))
    return {};
  const auto config = QJsonDocument::fromJson(*configBytes);
  const auto jvm = QJsonDocument::fromJson(*jvmBytes);
  if ((!configBytes->isEmpty() && !config.isObject()) ||
      !matches(scope, config.object()) ||
      (!jvmBytes->isEmpty() && !jvm.isArray()) ||
      jvm.array().size() != scope.jvm.size())
    return {};
  const auto arguments = jvm.array();
  for (qsizetype i = 0; i < arguments.size(); ++i) {
    const auto item = arguments[i].toObject();
    if (item["blocked"].toString() != scope.jvm.at(i).blocked ||
        item["arguments"] !=
        QJsonArray::fromStringList(scope.jvm.at(i).arguments))
      return {};
  }
  if (!scope.valid())
    return {};
  return Settings{scope.ref(stamp),
                  directory ? std::optional(*directory) : std::nullopt,
                  config.object(), arguments};
}

std::optional<QString> javaListStamp(const Scope &scope) {
  const QFileInfo folder(scope.profile.absolutePath());
  if (!scope.profileId || folder.isSymLink() || folder.isJunction() ||
      directoryIdentity(folder.filesystemFilePath()) != *scope.profileId ||
      !folderIsSafe(scope.profile.filePath("runtimes"), true))
    return {};
  QByteArray stamp = identity(*scope.profileId);
  const auto list = read(scope.profile.filePath("java.json"), stamp, MiB, true);
  if (!list || (!list->isEmpty() && !QJsonDocument::fromJson(*list).isArray()))
    return {};
  return scope.ref(stamp);
}

std::optional<LocalVersion> inspectVersion(const Scope &scope,
                                           const Version &version) {
  const auto files = chain(scope, version);
  if (!files || !version.isLoaded())
    return {};
  Version fresh(version.appContext.get());
  fresh.directory = version.directory;
  if (!fresh.loadJson() || fresh.spec != version.spec || fresh.enableLibOverride != version.enableLibOverride ||
      fresh.javaRequirement().allowedMajors != version.javaRequirement().allowedMajors ||
      version.resolvedJson() != fresh.resolvedJson())
    return {};
  const auto plan = fresh.installationPlan(scope.root);
  if (!plan)
    return {};
  for (const auto &file : plan->files) {
    const auto relative = scope.root.relativeFilePath(file.path);
    const auto components = relative.split('/');
    if ((file.kind == VersionInstallFile::Kind::Client
             ? !files->jars.contains(file.path)
             : !(relative.startsWith("libraries/") ||
                 (fresh.enableLibOverride && relative.startsWith("versions/" + fresh.directory.dirName() + "/libraries/")) ||
                 relative.startsWith("assets/"))) ||
        !std::ranges::all_of(components, component))
      return {};
    auto dir = scope.root;
    for (const auto &part : components) {
      const QFileInfo item(dir, part);
      if (item.isJunction() || item.isSymLink())
        return {};
      dir = QDir(item.absoluteFilePath());
    }
    const QFileInfo dest(file.path);
    if (dest.exists() && hardLinkCount(dest.filesystemFilePath()) != 1u)
      return {};
  }
  const auto again = chain(scope, fresh);
  if (!again || again->stamp != files->stamp)
    return {};
  return LocalVersion{std::move(fresh), files->stamp};
}

std::optional<LocalVersion> resolve(const Scope &scope, const QString &ref,
                                    std::stop_token token) {
  if (scope.asVersion || !ref.startsWith('v') || ref.size() != 21)
    return {};
  QSet<VersionSpec> seen;
  for (const auto &item : scope.installed) {
    if (token.stop_requested())
      return {};
    if (!item.canUseForIndependentInstance() || seen.contains(item.spec))
      continue;
    seen.insert(item.spec);
    if (auto entry = inspectVersion(scope, item);
        entry && "v" + entry->stamp == ref)
      return entry;
  }
  return {};
}

QJsonObject repairPlan(const Scope &scope, const LocalVersion &version,
                       std::stop_token token) {
  if (!sameSpec(scope.required, version.version.spec) ||
      (!scope.asVersion && !version.version.canUseForIndependentInstance()) ||
      (scope.asVersion &&
       version.version.directory.absolutePath() != scope.folder.path))
    return stale();
  const auto files = version.version.installationPlan(scope.root);
  if (!files)
    return stale();
  QJsonObject kinds;
  QSet<QString> seen;
  int blocked = 0;
  for (const auto &file : files->files) {
    if (!file.url.isEmpty() && !trustedSource(file.url))
      ++blocked;
    if (seen.contains(file.path))
      continue;
    seen.insert(file.path);
    const auto name = category(file.kind);
    kinds[name] = kinds.value(name).toInt() + 1;
  }
  auto canceled = std::make_shared<std::atomic_bool>(false);
  std::stop_callback stop(token, [canceled] { *canceled = true; });
  auto check =
      GameInstaller::checkInstallation(scope.root, version.version, canceled);
  if (!check || token.stop_requested() || !scope.valid())
    return stale();
  kinds["asset"] = std::max<qint64>(0, check->total - seen.size());
  QJsonObject result = describe(version.version.spec);
  result["filesByKind"] = kinds;
  result["total"] = check->total;
  result["missingOrInvalid"] = check->invalid;
  result["localClientMismatch"] = check->localClientMismatch;
  result["repairCandidates"] = check->repairCandidates();
  result["unavailable"] = check->unavailable;
  result["blockedSources"] = blocked;
  result["assetIndexMissing"] = check->assetIndexMissing;
  result["sharedCache"] = true;
  result["previewOnly"] = true;
  result["canRepair"] = check->repairCandidates() > 0 && !check->unavailable && !blocked &&
                        scope.bind != nullptr;
  return result;
}
} // namespace zml::agent::detail::versions
