#pragma once
#include "VersionFixture.hpp"

namespace version_test {
inline QByteArray versionsXml(const QByteArray &group,
                              const QByteArray &artifact,
                              const QByteArray &value) {
  return "<metadata><groupId>" + group + "</groupId><artifactId>" + artifact +
         "</artifactId><versioning><versions><version>" + value +
         "</version></versions></versioning></metadata>";
}

inline void loaders(Scenario &app) {
  QVERIFY(seed(app));
  catalog(app);
  auto &data = app.downloads.payloads;
  const auto initial = config(app.game);
  const auto other = read(otherPath(app));
  auto release = QJsonDocument::fromJson(data[manifestUrl])
                     .object()["versions"]
                     .toArray()
                     .first()
                     .toObject();
  QJsonArray versions;
  for (const auto *game :
       {"1.20.1", "1.21.1", "1.12.2", "1.13.2", "1.21.4", "26.1.2"}) {
    release["id"] = game;
    versions.append(release);
  }
  for (int patch = 0; patch < 17; ++patch) {
    release["id"] = "1.19." + QString::number(patch);
    versions.append(release);
  }
  release["id"] = "26w04a";
  release["type"] = "snapshot";
  versions.append(release);
  data[manifestUrl] =
      QJsonDocument(QJsonObject{{"versions", versions}}).toJson();
  data["https://files.minecraftforge.net/net/minecraftforge/forge/"
       "maven-metadata.json"] = R"({"1.20.1":["1.20.1-47.1.1"]})";
  data["https://maven.neoforged.net/releases/net/neoforged/neoforge/"
       "maven-metadata.xml"] =
      versionsXml("net.neoforged", "neoforge", "26.1.2.125");
  data["https://maven.neoforged.net/releases/net/neoforged/forge/"
       "maven-metadata.xml"] =
      versionsXml("net.neoforged", "forge", "1.20.1-47.1.5");
  data["https://meta.quiltmc.org/v3/versions"] =
      R"({"game":[{"version":"1.21.1"}],"loader":[{"version":"0.28.1"}]})";
  data["https://bmclapi2.bangbang93.com/optifine/versionList"] =
      R"([{"mcversion":"1.20.1","type":"HD_U","patch":"I6"}])";
  data["https://bmclapi2.bangbang93.com/maven/com/mumfrey/liteloader/"
       "versions.json"] =
      R"({"versions":{"1.12.2":{"artefacts":{"com.mumfrey:liteloader":{"hash":{"version":"1.12.2"}}}}}})";
  data["https://api.github.com/repos/DimensionalDevelopment/Rift/"
       "releases?per_page=100"] =
      R"([{"tag_name":"v1.0.4-106","draft":false,"assets":[{"name":"Rift-1.0.4-106.jar"}]}])";
  data["https://maven.cleanroommc.com/com/cleanroommc/cleanroom/"
       "maven-metadata.xml"] =
      versionsXml("com.cleanroommc", "cleanroom", "0.3.16-alpha");
  const auto t = tools(app);
  const auto queryVersions = t["version_catalog"];
  const auto first = query(queryVersions);
  QCOMPARE(first["total"].toInt(), 23);
  QCOMPARE(first["nextOffset"].toInt(), 16);
  const auto existing = row(first, "minecraft", "1.21.1");
  QVERIFY(existing["installed"].toBool() && !existing.contains("installRef"));
  const auto rest = query(queryVersions, {{"offset", 16}});
  QCOMPARE(rest["entries"].toArray().size(), 7);
  QVERIFY(!rest.contains("nextOffset"));
  const auto snapshots = query(queryVersions, {{"channel", "snapshot"}});
  QCOMPARE(snapshots["total"].toInt(), 1);
  QVERIFY(!row(snapshots, "minecraft", "26w04a").isEmpty());
  struct Case {
    QString key, game, version;
    bool processor;
  };
  for (const auto &item :
       QList<Case>{{"fabric", "1.21.4", "0.16.0", false},
                   {"quilt", "1.21.1", "0.28.1", false},
                   {"forge", "1.20.1", "47.1.1", true},
                   {"neoforge", "26.1.2", "26.1.2.125", true},
                   {"neoforge", "1.20.1", "47.1.5", true},
                   {"cleanroomloader", "1.12.2", "0.3.16-alpha", true},
                   {"liteloader", "1.12.2", "1.12.2", false},
                   {"rift", "1.13.2", "1.0.4-106", false},
                   {"optifine", "1.20.1", "HD_U_I6", false}}) {
    const auto count = app.downloads.attempts.size();
    const auto result = query(queryVersions, {{"loader", item.key},
                                              {"minecraft", item.game},
                                              {"loaderVersion", item.version}});
    QVERIFY2(result["total"].toInt() == 1, qPrintable(item.key));
    QCOMPARE(app.downloads.attempts.size() - count,
             item.key == "neoforge" ? 3 : 2);
    QVERIFY(redacted(QJsonDocument(result).toJson()) &&
            result["previewOnly"].toBool());
    const auto pair = row(result, "minecraft", item.game);
    QCOMPARE(pair["loaders"].toObject().value(item.key).toString(),
             item.version);
    QCOMPARE(pair["processor"].toBool(), item.processor);
    if (item.key == "optifine") {
      QVERIFY(pair["manualInstallerRequired"].toBool() &&
              !pair.contains("installRef"));
      continue;
    }
    const QJsonObject install{{"action", "install"},
                              {"installRef", pair["installRef"]}};
    const auto preview = t["manage_version"].preview(install);
    QVERIFY2(preview && preview->details.contains(item.version),
             qPrintable(item.key));
    QCOMPARE(preview->details.contains("处理器"), item.processor);
    QVERIFY(!tools(app)["manage_version"].preview(install));
  }
  const auto none =
      query(queryVersions, {{"loader", "fabric"}, {"minecraft", "1.12.2"}});
  QCOMPARE(none["total"].toInt(-1), 0);
  data[fabricUrl] =
      R"({"intermediary":[{"version":"1.21.4"}],"loader":[{"version":"ACCESS_TOKEN_PRIVATE_42"}]})";
  const auto masked =
      query(queryVersions, {{"loader", "fabric"}, {"minecraft", "1.21.4"}});
  QCOMPARE(masked["total"].toInt(-1), 0);
  QVERIFY(redacted(QJsonDocument(masked).toJson()));
  QVERIFY(!app.downloads.attempts.contains(metadataUrl));
  QCOMPARE(config(app.game), initial);
  QCOMPARE(read(otherPath(app)), other);
}
} // namespace version_test
