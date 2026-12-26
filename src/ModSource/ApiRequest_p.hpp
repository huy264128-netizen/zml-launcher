#pragma once

#include "Download/MirrorSources.hpp"
#include "IO/LimitedHttp.hpp"
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QUrlQuery>
#include <functional>

namespace zml::sources {
struct ApiEndpoint {
  QNetworkRequest request;
  bool mirror;
};

inline ApiEndpoint apiRequest(const QUrl &base, const QString &path,
                              const QUrlQuery &params, bool mirror) {
  auto url = base.resolved(QUrl(path));
  url.setQuery(params);
  auto req =
      http::request(QUrl::fromEncoded(url.toEncoded().replace("+", "%2B")));
  req.setRawHeader("User-Agent", userAgent);
  req.setRawHeader("Accept", "application/json");
  return {req, mirror};
}

using ApiDone = std::function<void(int, bool, QJsonDocument)>;

// 每个候选只试一次。官方的拒绝访问、下架和分发限制不能被镜像覆盖。
inline void send(QNetworkAccessManager &network, QList<ApiEndpoint> requests,
                 const QByteArray &body, qint64 limit, ApiDone done) {
  auto [req, mirror] = requests.takeFirst();
  if (!body.isEmpty())
    req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
  auto *reply = body.isEmpty() ? network.get(req) : network.post(req, body);
  http::receive(reply, &network, limit,
                [&network, requests = std::move(requests), body, limit, mirror,
                 done = std::move(done)](http::Response response) {
                  const auto status = response.status;
                  auto doc = QJsonDocument::fromJson(response.body);
                  if (!requests.isEmpty() &&
                      tryNext(status, response.ok() && !doc.isNull(), mirror)) {
                    send(network, requests, body, limit, done);
                    return;
                  }
                  done(status, response.ok(), std::move(doc));
                });
}
} // namespace zml::sources
