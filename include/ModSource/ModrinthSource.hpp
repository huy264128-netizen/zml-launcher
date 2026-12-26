#pragma once

#include "ModSource/ModSource.hpp"
#include <QJsonDocument>
#include <QList>
#include <QNetworkAccessManager>
#include <QUrl>
#include <QUrlQuery>
#include <functional>
#include <optional>

struct ModrinthMirror {
  QString id;
  QString name;
  // API 根地址，例如 https://api.modrinth.com/v2/ 或 https://mod.mcimirror.top/modrinth/v2/。
  QUrl apiBase;
  // 可选 CDN 文件镜像根地址，例如 https://mod.mcimirror.top/；为空时不改写文件地址。
  QUrl cdnBase;
  // 改写文件地址后是否保留原官方地址作为下载回退。
  bool fallbackToOfficial = true;

  bool operator==(const ModrinthMirror &) const = default;
};

// 在创建该对象的 Qt 线程发起请求。
class ModrinthSource final : public ModSource {
public:
  // 无参构造随设置路由。显式构造或指定自定义默认镜像时使用指定端点。
  ModrinthSource();
#ifdef ZML_RESOURCE_TESTS
  static void setFixturePort(quint16 port);
#endif
  explicit ModrinthSource(ModrinthMirror mirror);

  [[nodiscard]] static ModrinthMirror officialMirror();
  [[nodiscard]] static QList<ModrinthMirror> builtinMirrors();
  [[nodiscard]] static std::optional<ModrinthMirror>
  findMirror(const QString &id);
  [[nodiscard]] static bool isValidMirror(const ModrinthMirror &mirror);

  // 线程安全的全局默认镜像配置，供新建的 ModrinthSource（含后台解算线程）继承。
  [[nodiscard]] static ModrinthMirror defaultMirror();
  static bool setDefaultMirror(ModrinthMirror mirror);
  static bool setDefaultMirrorById(const QString &id);

  [[nodiscard]] const ModrinthMirror &mirror() const { return activeMirror; }
  // 切换镜像源并清空本地请求缓存；mirror 无效时保持原状并返回 false。
  bool setMirror(ModrinthMirror mirror);
  bool setMirrorById(const QString &id);

  QFuture<std::expected<ModSearchPage, ModSourceError>>
  search(ModSearchQuery query) override;
  QFuture<std::expected<ModInfo, ModSourceError>>
  getModInfo(ModInfoQuery query) override;

  [[nodiscard]] QFuture<std::expected<QHash<QString, QString>, ModSourceError>>
  projectNames(const QStringList &ids);

  // 仅在用户主动检查整合包更新时按原始 .mrpack 的 SHA-512 查找精确发布。
  [[nodiscard]] QFuture<std::expected<ModRef, ModSourceError>>
  archiveVersion(const QString &sha512);

private:
  using Response = std::expected<QJsonDocument, ModSourceError>;
  void get(const QString &path, const QUrlQuery &query,
           std::function<void(Response)> done);
  void clearCache();

  bool followRoutes = false;
  QStringList cachedRoutes;
  ModrinthMirror activeMirror;
  QNetworkAccessManager network;
  QString cachedProjectId;
  QJsonDocument projectCache;
  QUrl versionsRequest;
  QJsonDocument versionsCache;
};
