#pragma once

#include "ModSource/ModSource.hpp"
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QUrlQuery>
#include <functional>

// 会话密钥只经请求头传给官方 API，不传给镜像或下载器。
class CurseForgeSource final : public ModSource {
public:
  static bool setSessionKey(QByteArray key);
  static bool configured(); // 仅表示已设置会话密钥。
  static bool available(); // 已启用免密钥镜像或可使用官方源。
#ifdef ZML_RESOURCE_TESTS
  // 仅测试目标可把带模拟密钥的请求送往本机夹具。
  static void setFixturePort(quint16 port);
#endif

  QFuture<std::expected<ModSearchPage, ModSourceError>>
  search(ModSearchQuery query) override;
  QFuture<std::expected<ModInfo, ModSourceError>>
  getModInfo(ModInfoQuery query) override;

  // 一批至多 50 对项目/文件，按输入顺序返回。任何缺失或不匹配均失败。
  QFuture<std::expected<QList<ModInfo>, ModSourceError>>
  pinnedFiles(QList<ModRef> refs);

private:
  using Response = std::expected<QJsonObject, ModSourceError>;
  void request(const QString &path, const QUrlQuery &params,
               std::function<void(Response)> done,
               const QJsonObject &body = {});
  QNetworkAccessManager network;
};
