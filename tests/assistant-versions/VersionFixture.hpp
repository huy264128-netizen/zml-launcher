#pragma once
// OfflineTest 提供临时根、回环认证替身、合成游戏文件和正式页面注册。
// 只有内存下载器收到 URL。测试不会执行任何运行时、客户端或加载器。
#include "../java-runtime/RuntimeFixture.hpp"
#include "Agent/InstanceTools.hpp"
#include "GameInstance/InstanceOperations.hpp"

namespace version_test {
using namespace zml::agent;
using AssistantScenarios::applyPlan;
using AssistantScenarios::query;
using launcher_test::Scenario;
using Tools = QMap<QString, ToolSpec>;

inline QJsonObject config(const QDir &game) {
  return QJsonDocument::fromJson(read(game.filePath("zml/config.json")))
      .object();
}
inline QString jarPath(const Scenario &app) {
  return app.root.dotMinecraftDirectory.filePath(
      "versions/[Managed]1.20.4/[Managed]1.20.4.jar");
}
inline QString otherPath(const Scenario &app) {
  return app.root.dotMinecraftDirectory.filePath(
      "instances/Other/zml/config.json");
}
inline bool runtimeFixture(const QDir &dir, int major, const QString &arch) {
#ifdef Q_OS_WIN
  const auto executable = dir.filePath("bin/java.exe");
#else
  const auto executable = dir.filePath("bin/java");
#endif
  const auto release = "JAVA_VERSION=\"" + QByteArray::number(major) +
                       ".0.5\"\nOS_ARCH=\"" + arch.toUtf8() +
                       "\"\nIMPLEMENTOR=\"PRIVATE_VENDOR\"\n";
  return write(executable, "inert fixture bytes") &&
         QFile::setPermissions(executable, QFile::ReadOwner |
                                               QFile::WriteOwner |
                                               QFile::ExeOwner) &&
         write(dir.filePath("release"), release);
}
inline void rescan(Scenario &app) {
  app.context.initializeInstances(app.root);
  app.context.minecraftDirs = {app.root};
}
inline bool seed(Scenario &app) {
  auto &ctx = app.context;
  ctx.OnlineProfiles.clear();
  ctx.jvmList.clear();
  for (const auto &pair : QList<QPair<int, QString>>{{17, ctx.cpuArch},
                                                     {21, ctx.cpuArch},
                                                     {8, ctx.cpuArch},
                                                     {25, "wrong"}}) {
    const QDir home(ctx.launcherProfileDir.filePath(
        "PRIVATE_RUNTIME_" + QString::number(pair.first)));
    if (!runtimeFixture(home, pair.first, pair.second))
      return false;
    ctx.jvmList.append(jvmInfo{home, {}, {}});
  }
  app.java = ctx.jvmList.first().path.absolutePath();
  app.metadata["javaVersion"] = QJsonObject{{"majorVersion", 17}};
  if (!app.seed())
    return false;
  auto settings = config(app.game);
  settings["unknownSetting"] = "PRESERVE_THIS";
  settings["selectedOnlineAccount"] = "SYNTHETIC_ACCOUNT_ID";
  if (!write(app.game.filePath("zml/config.json"),
             QJsonDocument(settings).toJson()) ||
      !write(
          app.game.filePath("zml/jvmArgs.json"),
          R"([{"arguments":["-Xmx2048M"]},{"arguments":[],"blocked":"-XX:AlwaysPreTouch"},{"arguments":["-Dcustom=PRIVATE_JVM_VALUE"]},{"arguments":["--add-opens","java.base/java.lang=ALL-UNNAMED"]}])"))
    return false;
  rescan(app);
  return true;
}
inline Tools tools(Scenario &app, const QString &name = "Solo",
                   bool online = true) {
  Tools result;
  for (const auto &target :
       instanceTargets(app.context, {online ? &app.downloads : nullptr}))
    if (target.name == name)
      for (const auto &tool : instanceTools(target))
        result.insert(tool.name, tool);
  return result;
}
inline QJsonObject row(const QJsonObject &result, const QString &field,
                       const QJsonValue &value) {
  for (const auto &entry : result["entries"].toArray())
    if (entry.toObject()[field] == value)
      return entry.toObject();
  return {};
}
inline bool redacted(const QByteArray &data) {
  for (auto *marker : {"PRIVATE_", "SYNTHETIC_ACCOUNT_ID", "PRESERVE_THIS",
                       "mc-jwt-token", "ms-refresh-rotated", "xuid-999",
                       "https://", "/home/", "zml/config.json", "offline.jar"})
    if (data.contains(marker))
      return false;
  return true;
}

inline constexpr auto manifestUrl =
    "https://piston-meta.mojang.com/mc/game/version_manifest_v2.json";
inline constexpr auto fabricUrl = "https://meta.fabricmc.net/v2/versions";
inline constexpr auto metadataUrl =
    "https://piston-meta.mojang.com/v1/packages/test/version.json";
inline constexpr auto clientUrl =
    "https://piston-data.mojang.com/v1/objects/test/client.jar";
inline constexpr auto fabricProfile =
    "https://meta.fabricmc.net/v2/versions/loader/1.21.4/0.16.0/profile/json";
inline constexpr auto fabricJar =
    "https://maven.fabricmc.net/net/fabricmc/fabric-loader/0.16.0/"
    "fabric-loader-0.16.0.jar";
inline const QJsonObject findFabric{
    {"loader", "fabric"}, {"minecraft", "1.21.4"}, {"loaderVersion", "0.16.0"}};
inline void catalog(Scenario &app) {
  auto &data = app.downloads.payloads;
  data[clientUrl] = "client data, never executed";
  data[fabricJar] = "loader data, never executed";
  auto client = descriptor(data[clientUrl]);
  client["url"] = clientUrl;
  data[metadataUrl] =
      QJsonDocument(
          QJsonObject{{"id", "1.21.4"},
                      {"type", "release"},
                      {"mainClass", "test.Client"},
                      {"javaVersion", QJsonObject{{"majorVersion", 21}}},
                      {"downloads", QJsonObject{{"client", client}}}})
          .toJson();
  auto record = descriptor(data[metadataUrl]);
  record["id"] = "1.21.4";
  record["type"] = "release";
  record["url"] = metadataUrl;
  record["releaseTime"] = "2025-01-03T00:00:00Z";
  data[manifestUrl] =
      QJsonDocument(QJsonObject{{"versions", QJsonArray{record}}}).toJson();
  data[fabricUrl] =
      R"({"intermediary":[{"version":"1.21.4"}],"loader":[{"version":"0.16.0"},{"version":"0.15.0"}]})";
  auto library =
      descriptor(data[fabricJar],
                 "net/fabricmc/fabric-loader/0.16.0/fabric-loader-0.16.0.jar");
  library["url"] = fabricJar;
  QJsonObject item{{"name", "net.fabricmc:fabric-loader:0.16.0"},
                   {"downloads", QJsonObject{{"artifact", library}}}};
  data[fabricProfile] =
      QJsonDocument(QJsonObject{{"id", "fabric-loader-0.16.0-1.21.4"},
                                {"inheritsFrom", "1.21.4"},
                                {"mainClass", "test.FabricClient"},
                                {"libraries", QJsonArray{item}}})
          .toJson();
}
inline bool damage(Scenario &app, const QString &source = clientUrl) {
  const auto jar = jarPath(app);
  auto json = jar.chopped(4) + ".json";
  auto metadata = QJsonDocument::fromJson(read(json)).object();
  const auto original = read(jar);
  app.downloads.payloads[source] = original;
  auto client = descriptor(original);
  client["url"] = source;
  metadata["downloads"] = QJsonObject{{"client", client}};
  if (!write(json, QJsonDocument(metadata).toJson()) || !write(jar, "invalid"))
    return false;
  rescan(app);
  return true;
}
} // namespace version_test
