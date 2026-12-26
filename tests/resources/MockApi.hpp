#pragma once

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTcpServer>
#include <QTcpSocket>
#include <QUrl>
#include <functional>

// 只监听回环地址。保留密钥是否匹配的结果，不记录请求头。
class MockApi : public QTcpServer {
public:
  struct Request {
    QByteArray method;
    QUrl url;
    QJsonObject body;
    bool keyMatches;
  };
  QList<Request> received;
  int status = 200;
  std::function<QJsonDocument(const Request &)> respond;
  MockApi() {
    connect(this, &QTcpServer::newConnection, this, [this] {
      while (auto *socket = nextPendingConnection()) {
        connect(socket, &QTcpSocket::disconnected, socket,
                &QObject::deleteLater);
        connect(socket, &QTcpSocket::readyRead, this,
                [this, socket, pending = QByteArray{}]() mutable {
                  pending.append(socket->readAll());
                  const int sep = pending.indexOf("\r\n\r\n");
                  if (sep < 0)
                    return;
                  const auto lines = pending.left(sep).split('\n');
                  int length = 0;
                  bool key = false;
                  for (auto line : lines) {
                    line = line.trimmed().toLower();
                    if (line.startsWith("content-length:"))
                      length = line.mid(15).trimmed().toInt();
                    if (line == "x-api-key: mock-token")
                      key = true;
                  }
                  const auto body = pending.mid(sep + 4);
                  if (body.size() < length)
                    return;
                  const auto first = lines.first().split(' ');
                  const Request req{
                      first.value(0), QUrl::fromEncoded(first.value(1)),
                      QJsonDocument::fromJson(body).object(), key};
                  received.append(req);
                  const auto data =
                      respond ? respond(req).toJson(QJsonDocument::Compact)
                              : QByteArray("{}");
                  const auto location =
                      status == 302 ? "Location: /forbidden\r\n" : "";
                  socket->write("HTTP/1.1 " + QByteArray::number(status) +
                                " Test\r\n" + location +
                                "Content-Type: application/json\r\nConnection: "
                                "close\r\nContent-Length: " +
                                QByteArray::number(data.size()) + "\r\n\r\n" +
                                data);
                  socket->disconnectFromHost();
                });
      }
    });
  }
  static QJsonObject project(int type = 6) {
    return {{"id", 81},
            {"gameId", 432},
            {"classId", type},
            {"name", "Project"},
            {"summary", "Fixture"},
            {"isAvailable", true},
            {"allowModDistribution", true},
            {"links",
             QJsonObject{
                 {"websiteUrl",
                  "https://www.curseforge.com/minecraft/mc-mods/fixture"}}}};
  }
  static QJsonObject file(QString name = "demo.jar", QByteArray data = "test",
                          QString minecraft = "1.21.1") {
    const auto hash =
        QCryptographicHash::hash(data, QCryptographicHash::Sha1).toHex();
    return {
        {"id", 93},
        {"gameId", 432},
        {"modId", 81},
        {"fileName", name},
        {"displayName", "Release"},
        {"isAvailable", true},
        {"releaseType", 1},
        {"fileStatus", 4},
        {"fileLength", data.size()},
        {"gameVersions", QJsonArray{minecraft, "Quilt"}},
        {"hashes", QJsonArray{QJsonObject{
                       {"algo", 1}, {"value", QString::fromLatin1(hash)}}}},
        {"downloadUrl", "https://mediafilez.forgecdn.net/files/1/2/" + name},
        {"dependencies", QJsonArray{}}};
  }
  static QJsonDocument curse(const Request &request, QJsonObject mod,
                             QJsonObject artifact) {
    const auto path = request.url.path();
    QJsonValue data;
    if (path == "/v1/mods/81")
      data = mod;
    else if (path == "/v1/mods/search" || path == "/v1/mods")
      data = QJsonArray{mod};
    else if (path == "/v1/mods/81/files" || path == "/v1/mods/files")
      data = QJsonArray{artifact};
    else if (path == "/v1/mods/81/files/93")
      data = artifact;
    return QJsonDocument(QJsonObject{
        {"data", data}, {"pagination", QJsonObject{{"totalCount", 3}}}});
  }
};
