#pragma once

#include <QMap>
#include <QMutex>
#include <QStringList>
#include <QUrl>
#include <optional>

// 仅在传输时替换已知的公共地址。安装记录、整合包和分发校验仍使用原始 URL。
namespace zml::sources {
enum class Platform {
  Minecraft,
  Assets,
  Libraries,
  Forge,
  NeoForge,
  Fabric,
  Quilt,
  Modrinth,
  CurseForge
};

struct Service {
  Platform platform;
  const char *id;
  const char *mirror;
  const char *officialHost;
};

inline constexpr Service services[] = {
    {Platform::Minecraft, "minecraft", "bmclapi", "piston-meta.mojang.com"},
    {Platform::Assets, "assets", "bmclapi", "resources.download.minecraft.net"},
    {Platform::Libraries, "libraries", "bmclapi", "libraries.minecraft.net"},
    {Platform::Forge, "forge", "bmclapi", "maven.minecraftforge.net"},
    {Platform::NeoForge, "neoforge", "bmclapi", "maven.neoforged.net"},
    {Platform::Fabric, "fabric", "bmclapi", "meta.fabricmc.net"},
    {Platform::Quilt, "quilt", "bmclapi", "meta.quiltmc.org"},
    {Platform::Modrinth, "modrinth", "mcim", "api.modrinth.com"},
    {Platform::CurseForge, "curseforge", "mcim", "api.curseforge.com"}};

inline constexpr auto mcimHost = "mod.mcimirror.top";
inline constexpr auto bmclHost = "bmclapi2.bangbang93.com";

inline QUrl apiBase(Platform platform, bool mirror) {
  if (platform != Platform::Modrinth && platform != Platform::CurseForge)
    return {};
  const auto &service = services[static_cast<int>(platform)];
  const auto base = QStringLiteral("https://") + (mirror ? mcimHost : service.officialHost);
  if (platform == Platform::Modrinth)
    return QUrl(base + (mirror ? "/modrinth/v2/" : "/v2/"));
  return QUrl(base + (mirror ? "/curseforge/v1/" : "/v1/"));
}

inline constexpr auto userAgent =
    "ZML-Launcher/1 (https://github.com/huy264128-netizen/zml-launcher)";

// 每次提交新请求时取快照，后台解算不持有任何 GUI 或配置对象。
class Routes {
public:
  static QStringList enabled(Platform platform) {
    QMutexLocker lock(&mutex);
    return active.value(platform, {"official"});
  }

  static bool setEnabled(Platform platform, const QStringList &ids) {
    const auto &service = services[static_cast<int>(platform)];
    if (ids.isEmpty() || ids.size() > 2 ||
        ids.count("official") + ids.count(service.mirror) != ids.size() ||
        ids.count("official") > 1 || ids.count(service.mirror) > 1)
      return false;
    QMutexLocker lock(&mutex);
    active.insert(platform, ids);
    return true;
  }

private:
  inline static QMap<Platform, QStringList> active;
  inline static QMutex mutex;
};

inline bool tryNext(int status, bool valid, bool mirror) {
  return !status || status == 408 || status == 429 || status >= 500 ||
         (mirror && status == 404) || (status == 200 && !valid);
}

struct Target {
  Platform platform;
  QString mirror;
};

inline std::optional<Target> target(const QUrl &url) {
  // 不把签名链接、凭据或非标准端口的请求转给第三方。
  if (!url.isValid() || url.scheme() != "https" || url.port(443) != 443 ||
      !url.userInfo().isEmpty() || url.hasQuery() || url.hasFragment())
    return {};
  const auto host = url.host();
  const auto path = url.path(QUrl::FullyEncoded);
  static const QString mcim = QStringLiteral("https://") + mcimHost;
  static const QString bmcl = QStringLiteral("https://") + bmclHost;
  if (host == "cdn.modrinth.com")
    return Target{Platform::Modrinth, mcim + path};
  // MCIM 不支持替换 mediafilez.forgecdn.net。
  if (host == "edge.forgecdn.net")
    return Target{Platform::CurseForge, mcim + path};
  if (host == "piston-meta.mojang.com" || host == "piston-data.mojang.com" ||
      host == "launchermeta.mojang.com" || host == "launcher.mojang.com")
    return Target{Platform::Minecraft, bmcl + path};
  if (host == "resources.download.minecraft.net")
    return Target{Platform::Assets, bmcl + "/assets" + path};
  if (host == "libraries.minecraft.net")
    return Target{Platform::Libraries, bmcl + "/maven" + path};
  if (host == "maven.minecraftforge.net")
    return Target{Platform::Forge, bmcl + "/maven" + path};
  if (host == "files.minecraftforge.net" && path.startsWith("/maven/"))
    return Target{Platform::Forge, bmcl + path};
  if (host == "maven.neoforged.net" &&
      path.startsWith("/releases/net/neoforged/"))
    return Target{Platform::NeoForge,
                  bmcl + "/maven" +
                      path.sliced(QStringView(u"/releases").size())};
  if (host == "meta.fabricmc.net")
    return Target{Platform::Fabric, bmcl + "/fabric-meta" + path};
  if (host == "maven.fabricmc.net")
    return Target{Platform::Fabric, bmcl + "/maven" + path};
  if (host == "meta.quiltmc.org")
    return Target{Platform::Quilt, bmcl + "/quilt-meta" + path};
  if (host == "maven.quiltmc.org" && path.startsWith("/repository/release/"))
    return Target{Platform::Quilt,
                  bmcl + "/maven" +
                      path.sliced(QStringView(u"/repository/release").size())};
  return {};
}

inline QStringList fileUrls(const QStringList &originals) {
  QStringList result;
  for (const auto &value : originals) {
    const auto match = target(QUrl(value, QUrl::StrictMode));
    if (!match) {
      result.append(value);
      continue;
    }
    const auto ids = Routes::enabled(match->platform);
    for (const auto &id : ids)
      result.append(id == "official" ? value : match->mirror);
  }
  result.removeDuplicates();
  return result;
}
} // namespace zml::sources
