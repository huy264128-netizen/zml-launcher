#include "Download/DownloadManager.hpp"
#include "GameInstance/LoaderDisplayName.hpp"
#include "VersionAssistantInternal_p.hpp"
#include <QRegularExpression>
#include <QThread>
#include <algorithm>

namespace zml::agent::detail::versions {
const QList<Loader> &loaders() {
  static const QList<Loader> table{
      {"fabric", Manifest::Fabric, &VersionSpec::fabricVersion,
       &GameInstaller::fabric, &GameInstaller::fetchFabricManifest},
      {"quilt", Manifest::Quilt, &VersionSpec::quiltVersion,
       &GameInstaller::quilt, &GameInstaller::fetchQuiltManifest},
      {"forge", Manifest::Forge, &VersionSpec::forgeVersion,
       &GameInstaller::forge, &GameInstaller::fetchForgeManifest},
      {"neoforge", Manifest::NeoForge, &VersionSpec::neoforgeVersion,
       &GameInstaller::neoforge, &GameInstaller::fetchNeoForgeManifest},
      {"cleanroomloader", Manifest::CleanroomLoader,
       &VersionSpec::cleanroomLoaderVersion, &GameInstaller::cleanroomLoader,
       &GameInstaller::fetchCleanroomLoaderManifest},
      {"liteloader", Manifest::LiteLoader, &VersionSpec::liteloaderVersion,
       &GameInstaller::liteloader, &GameInstaller::fetchLiteLoaderManifest},
      {"rift", Manifest::Rift, &VersionSpec::riftVersion, &GameInstaller::rift,
       &GameInstaller::fetchRiftManifest},
      {"optifine", Manifest::OptiFine, &VersionSpec::optifineVersion,
       &GameInstaller::optifine, &GameInstaller::fetchOptiFineManifest}};
  return table;
}

const Loader *loader(const QString &key) {
  for (const auto &row : loaders())
    if (row.key == key)
      return &row;
  return nullptr;
}

bool publicVersion(const QString &value) {
  static const QRegularExpression valid(
      QStringLiteral(R"(\A[A-Za-z0-9_][A-Za-z0-9._+-]{0,79}\z)"));
  return valid.match(value).hasMatch() && !value.contains("..") &&
         !sensitive(value);
}

namespace {
// 年份制 NeoForge 可能与 IPv4 的文本形式重合。只在安装器已解析并按游戏
// 版本配对的清单中原样显示。实例本地的自由字段始终走原有的隐私过滤。
bool listedVersion(const QString &loader, const QString &value) {
  static const QRegularExpression yearly(QStringLiteral(
      R"(\A(?:2[6-9]|[3-9]\d)\.\d{1,2}\.\d{1,3}\.\d{1,6}(?:-(?:beta|alpha\.\d{1,3}))?(?:\+(?:snapshot|pre|rc)-\d{1,3})?\z)"));
  return publicVersion(value) ||
         (loader == "neoforge" && yearly.match(value).hasMatch());
}

QString loaderLabel(const Loader &entry, const VersionSpec &spec, bool listed) {
  const auto &value = spec.*entry.field;
  return listed && listedVersion(entry.key, value) ? value : publicLabel(value);
}
} // namespace

bool trustedSource(const QUrl &url) {
  // 只检查提交给 DownloadManager 的原始来源。已有镜像策略仍由管理器执行。
  static const QSet<QString> origins{
      "piston-meta.mojang.com",   "launchermeta.mojang.com",
      "piston-data.mojang.com",   "launcher.mojang.com",
      "libraries.minecraft.net",  "resources.download.minecraft.net",
      "maven.fabricmc.net",       "meta.fabricmc.net",
      "meta.quiltmc.org",         "maven.quiltmc.org",
      "maven.minecraftforge.net", "maven.neoforged.net",
      "maven.cleanroommc.com",    "repo.maven.apache.org",
      "repo1.maven.org",          "repo.spongepowered.org",
      "bmclapi2.bangbang93.com"};
  if (!url.isValid() || url.scheme() != "https" || !url.userInfo().isEmpty() ||
      url.port(443) != 443 || url.hasFragment() || url.hasQuery() ||
      url.path().isEmpty() || url.path().contains('\\') ||
      url.path().split('/').contains(".."))
    return false;
  if (url.host() == "www.dimdev.org")
    return url.path().startsWith("/maven/org/dimdev/mixin/");
  if (url.host() == "github.com")
    return url.path().startsWith(
        "/DimensionalDevelopment/Rift/releases/download/");
  return origins.contains(url.host());
}

bool sameSpec(VersionSpec a, VersionSpec b) {
  a.managed = b.managed = false;
  return a == b;
}

QJsonObject describe(const VersionSpec &spec, bool listed) {
  QJsonObject versions;
  for (const auto &entry : loaders())
    if (!(spec.*entry.field).isEmpty())
      versions[entry.key] = loaderLabel(entry, spec, listed);
  return {{"minecraft", publicLabel(spec.minecraftVersion)},
          {"loaders", versions}};
}

QString label(const VersionSpec &spec, bool listed) {
  QStringList items{"Minecraft " + publicLabel(spec.minecraftVersion)};
  for (const auto &item : loaders())
    if (!(spec.*item.field).isEmpty())
      items.append(zml::loaderDisplayName(item.key) + " " +
                   loaderLabel(item, spec, listed));
  return items.join(" · ");
}

QString Catalog::remember(Candidate candidate) {
  QMutexLocker lock(&mutex);
  const auto id = "c" + QUuid::createUuid().toString(QUuid::Id128).left(20);
  if (rows.size() >= 160)
    rows.removeFirst();
  rows.append({id, std::move(candidate)});
  return id;
}

std::optional<Candidate> Catalog::lookup(const QString &id) {
  QMutexLocker lock(&mutex);
  for (const auto &item : std::as_const(rows))
    if (item.first == id)
      return item.second;
  return {};
}

namespace {
const QList<VanillaVersion> &group(const GameInstaller &installer,
                                   const QString &channel) {
  if (channel == "snapshot")
    return installer.snapshot;
  if (channel == "old_beta")
    return installer.old_beta;
  if (channel == "old_alpha")
    return installer.old_alpha;
  return installer.release;
}

const VanillaVersion *find(const GameInstaller &installer, const QString &id) {
  for (const auto *items : {&installer.release, &installer.snapshot,
                            &installer.old_beta, &installer.old_alpha})
    for (const auto &entry : *items)
      if (entry.id == id)
        return &entry;
  return nullptr;
}

bool trustedRelease(const VanillaVersion &entry) {
  return publicVersion(entry.id) && trustedSource(entry.url) &&
         (entry.url.host() == "piston-meta.mojang.com" ||
          entry.url.host() == "launchermeta.mojang.com") &&
         entry.sha1.size() == 40;
}

QJsonObject page(const Scope &scope, const GameInstaller &installer,
                 const QJsonObject &args) {
  const auto key = args["loader"].toString("vanilla");
  const auto id = args["minecraft"].toString();
  const auto exact = args["loaderVersion"].toString();
  const auto channel = args["channel"].toString("release");
  const auto offset = args["offset"].toInt();
  const auto *source = loader(key);
  QJsonArray rows;
  int total = 0;
  auto append = [&](const VanillaVersion &release, const QString &version) {
    if (!trustedRelease(release) ||
        (source && (!listedVersion(key, version) ||
                    (!exact.isEmpty() && exact != version))))
      return;
    if (total++ < offset || rows.size() >= 16)
      return;
    VersionSpec spec;
    spec.minecraftVersion = release.id;
    if (source)
      spec.*source->field = version;
    auto row = describe(spec, true);
    row["channel"] = release.type;
    const bool existing =
        std::ranges::any_of(scope.installed, [&](const auto &item) {
          return item.canUseForIndependentInstance() &&
                 sameSpec(item.spec, spec);
        });
    row["installed"] = existing;
    row["processor"] =
        key == "forge" || key == "neoforge" || key == "cleanroomloader";
    if (key == "optifine")
      row["manualInstallerRequired"] = true;
    else if (!scope.asVersion && !existing && scope.bind)
      row["installRef"] = scope.catalog->remember({spec, key, release});
    rows.append(row);
  };
  if (source) {
    if (const auto *release = find(installer, id)) {
      const auto &values = installer.*source->list;
      for (const auto &version : values.value(id))
        append(*release, version);
    }
  } else if (!id.isEmpty()) {
    if (const auto *release = find(installer, id);
        release && (!args.contains("channel") || channel == release->type))
      append(*release, {});
  } else {
    for (const auto &release : group(installer, channel))
      append(release, {});
  }
  QJsonObject result{{"loader", key},
                     {"entries", rows},
                     {"total", total},
                     {"compatibilityBasis", "manifest"},
                     {"canSwitch", !scope.asVersion},
                     {"previewOnly", true}};
  if (offset + rows.size() < total)
    result["nextOffset"] = offset + rows.size();
  return result;
}

// 每次查询独占安装器。停止或销毁请求会让原有清单服务撤回这组传输。
class CatalogRequest final : public QObject {
public:
  CatalogRequest(QObject *owner, Bound source, QJsonObject filter,
                 std::stop_token stop, ToolCompletion completion)
      : QObject(owner), scope(std::move(source)), args(std::move(filter)),
        token(stop), done(std::move(completion)),
        installer(new GameInstaller(*scope->downloads, this, false)),
        cancel(stop, [this] {
          QMetaObject::invokeMethod(this, &QObject::deleteLater,
                                    Qt::QueuedConnection);
        }) {}

  void start(const QString &key) {
    connect(scope->downloads, &QObject::destroyed, this,
            [this] { finish(false); });
    if (!token.stop_requested())
      loadCatalog(*installer, key, [this](bool ok) { finish(ok); });
  }

private:
  Bound scope;
  QJsonObject args;
  std::stop_token token;
  ToolCompletion done;
  GameInstaller *installer;
  std::stop_callback<std::function<void()>> cancel;

  void finish(bool ok) {
    if (!done)
      return;
    const auto callback = std::exchange(done, {});
    deleteLater();
    if (token.stop_requested())
      return;
    if (!scope->valid())
      return callback(stale());
    if (!ok || !scope->downloads)
      return callback(error(QCoreApplication::translate(
          "Agent", "版本清单不可用，请检查下载中心后重试。")));
    callback(page(*scope, *installer, args));
  }
};
} // namespace

void loadCatalog(GameInstaller &installer, const QString &key,
                 std::function<void(bool)> done) {
  const auto *source = loader(key);
  auto finish = std::make_shared<decltype(done)>(std::move(done));
  QObject::connect(&installer, &GameInstaller::manifestFetchFailed, &installer,
                   [finish] {
                     if (*finish)
                       std::exchange(*finish, {})(false);
                   });
  QObject::connect(
      &installer, &GameInstaller::ready, &installer,
      [&installer, source, finish] {
        if (*finish &&
            installer.completedManifests.test(GameInstaller::Vanilla) &&
            (!source || installer.completedManifests.test(source->type)))
          std::exchange(*finish, {})(true);
      });
  installer.fetchVanillaManifest();
  if (source)
    (installer.*source->fetch)();
}

bool stillListed(const GameInstaller &installer, const Candidate &target) {
  const auto *release = find(installer, target.spec.minecraftVersion);
  if (!release || !trustedRelease(*release) ||
      release->type != target.release.type ||
      release->url != target.release.url ||
      release->sha1 != target.release.sha1)
    return false;
  const auto *source = loader(target.loader);
  return source ? (installer.*source->list)
                      .value(release->id)
                      .contains(target.spec.*source->field)
                : target.loader == "vanilla";
}

ToolSpec catalogTool(Bound scope) {
  QStringList choices{"vanilla"};
  for (const auto &item : loaders())
    choices.append(item.key);
  return {
      "version_catalog",
      QCoreApplication::translate("Agent", "查询 Minecraft 和加载器版本"),
      QStringLiteral("批准联网后按启动器清单查版本，不安装。原版默认正式版。"
                     "指定加载器时按 minecraft 精确匹配，默认本实例版本。"
                     "清单兼容不保证模组或存档兼容。installRef 仅供本轮安装，"
                     "installed 为真请用 version_options 查询本地版本。"),
      QCoreApplication::translate("Agent",
                                  "查找与这个 Minecraft 版本匹配的加载器。"),
      {{"loader", QStringLiteral("默认 vanilla"), ChoiceField{choices}},
       {"minecraft", QStringLiteral("准确的 Minecraft 版本号"), TextField{80}},
       {"loaderVersion", QStringLiteral("可选，精确匹配加载器版本"),
        TextField{80}},
       {"channel", QStringLiteral("仅原版列表可选"),
        ChoiceField{{"release", "snapshot", "old_beta", "old_alpha"}}},
       offsetField()},
      {},
      {},
      [scope](QObject *owner, QJsonObject args, std::stop_token token,
              ToolCompletion done) {
        const auto key = args["loader"].toString("vanilla");
        if (key != "vanilla" && !args.contains("minecraft"))
          args["minecraft"] = scope->required.minecraftVersion;
        if ((args.contains("minecraft") &&
             !publicVersion(args["minecraft"].toString())) ||
            (key != "vanilla" && args.contains("channel")) ||
            (args.contains("loaderVersion") &&
             (key == "vanilla" ||
              !listedVersion(key, args["loaderVersion"].toString()))))
          return done(invalid());
        if (!scope->valid() || !scope->downloads ||
            scope->downloads->thread() != QThread::currentThread() ||
            owner->thread() != QThread::currentThread())
          return done(unavailable());
        auto *request = new CatalogRequest(owner, scope, std::move(args), token,
                                           std::move(done));
        request->start(key);
      }};
}
} // namespace zml::agent::detail::versions
