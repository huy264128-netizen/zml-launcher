#include "Download/DownloadManager.hpp"
#include "Download/MirrorSources.hpp"
#include "IO/LimitedHttp.hpp"
#include <QEventLoop>
#include <QNetworkAccessManager>
#include <QThread>

std::expected<DownloadRange, QString>
DownloadManager::readRange(QNetworkAccessManager &network, const QUrl &url,
                           qint64 first, qint64 last) {
  if (network.thread() != QThread::currentThread() || !url.isValid() ||
      url.scheme() != "https" || !url.userInfo().isEmpty() || first < 0 ||
      last < first || last - first >= 4 * 1024 * 1024)
    return std::unexpected(tr("无效的文件分段请求。"));
  auto request = zml::http::request(url);
  const auto span = QByteArray::number(first) + '-' + QByteArray::number(last);
  request.setRawHeader("Range", "bytes=" + span);
  request.setRawHeader("Accept-Encoding", "identity");
  request.setRawHeader("User-Agent", zml::sources::userAgent);
  QEventLoop loop;
  auto *reply = network.get(request);
  QObject::connect(reply, &QNetworkReply::metaDataChanged, &loop, [reply] {
    const int code =
        reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (code && code != 206 && reply->isRunning())
      reply->abort(); // 拒绝忽略 Range 的整包响应。
  });
  std::expected<DownloadRange, QString> result =
      std::unexpected(tr("来源未返回有效的文件分段。"));
  zml::http::receive(
      reply, &loop, last - first + 1, [&](zml::http::Response response) {
        const auto range = reply->rawHeader("Content-Range");
        const auto prefix = "bytes " + span + '/';
        bool ok = false;
        const auto total = range.mid(prefix.size()).toLongLong(&ok);
        const auto encoding = reply->rawHeader("Content-Encoding").toLower();
        if (response.ok() && response.status == 206 &&
            (encoding.isEmpty() || encoding == "identity") && ok &&
            total > last && range == prefix + QByteArray::number(total) &&
            response.body.size() == last - first + 1)
          result = DownloadRange{std::move(response.body), total,
                                 reply->rawHeader("ETag")};
        loop.quit();
      });
  loop.exec();
  return result;
}
