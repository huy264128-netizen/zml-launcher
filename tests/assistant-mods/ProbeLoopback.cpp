#include "Download/DownloadManager.hpp"
#include "ModLibrary/ModProbe.hpp"
#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkRequest>
#include <QTemporaryDir>
#include <cstdio>

// 仅在这个测试进程中将固定的 HTTPS 入口送往本机 HTTP 替身。
// 生产的来源检查、Range 请求、响应解析和缓存均不改动。
class Loopback final : public QNetworkAccessManager {
public:
  explicit Loopback(quint16 port)
      : endpoint(QStringLiteral("https://127.0.0.1:%1/same.jar").arg(port)) {
    setProxy(QNetworkProxy::NoProxy);
  }
  const QUrl endpoint;

private:
  QNetworkReply *createRequest(Operation op, const QNetworkRequest &request,
                               QIODevice *data) override {
    if (op != GetOperation || request.url() != endpoint || data)
      qFatal("Unexpected fixture request");
    auto redirected = request;
    auto url = endpoint;
    url.setScheme("http");
    redirected.setUrl(url);
    return QNetworkAccessManager::createRequest(op, redirected, nullptr);
  }
};

int main(int argc, char **argv) {
  QCoreApplication app(argc, argv);
  const auto args = app.arguments();
  const auto port = args.value(1).toUShort();
  const auto home = QDir::homePath();
  if (!port || args.size() != 3 ||
      qEnvironmentVariable("XDG_CACHE_HOME") != home + "/cache" ||
      !QFileInfo::exists(home + "/.zml-probe-test"))
    return 2;
  Loopback network(port);
  ModFile file;
  file.fileName = "same.jar";
  file.size = -1;
  file.urls = {network.endpoint};
  if (args.at(2) != "-")
    file.hashes.insert("sha512", args.at(2));
  QTemporaryDir root;
  QFile input;
  if (!root.isValid() || !input.open(stdin, QIODevice::ReadOnly))
    return 3;
  const auto local = input.read(1024 * 1024);
  if (!local.isEmpty()) {
    QFile jar(root.filePath("mods/local.jar"));
    if (!QDir(root.path()).mkpath("mods") || !jar.open(QIODevice::WriteOnly) ||
        jar.write(local) != local.size())
      return 4;
  }
  ModHashIndex index;
  index.initialize(QDir(root.path()), {});
  const auto probe = probeMod(file, index, [&](const QUrl &url, qint64 first,
                                              qint64 last) {
    return DownloadManager::readRange(network, url, first, last);
  });
  QJsonObject result{{"ok", bool(probe)}};
  if (probe) {
    QJsonArray dependencies;
    for (const auto &entry : probe->metadata.relations)
      dependencies.append(entry.id);
    result["dependencies"] = dependencies;
    result["local"] = probe->local;
  }
  std::puts(QJsonDocument(result).toJson(QJsonDocument::Compact).constData());
  return 0;
}
