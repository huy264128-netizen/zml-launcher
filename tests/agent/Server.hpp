#pragma once
#include "Agent/Model.hpp"
#include <QJsonDocument>
#include <QTcpServer>
#include <QTcpSocket>

namespace {
using namespace zml::agent;
class Server : public QTcpServer {
public:
  QList<QByteArray> replies, headers, bodies;
  QByteArray status = "200 OK";
  QList<QJsonObject> requests;

  Server() {
    connect(this, &QTcpServer::newConnection, this, [this] {
      auto *socket = nextPendingConnection();
      connect(socket, &QTcpSocket::readyRead, this,
              [this, socket, data = QByteArray{}]() mutable {
                data += socket->readAll();
                auto pos = data.indexOf("\r\n\r\n");
                if (pos < 0)
                  return;
                auto header = data.left(pos).toLower();
                int length = 0;
                for (auto line : header.split('\n'))
                  if (line.startsWith("content-length:"))
                    length = line.mid(15).trimmed().toInt();
                if (data.size() < pos + 4 + length)
                  return;
                headers.append(header);
                bodies.append(data.mid(pos + 4, length));
                requests.append(
                    QJsonDocument::fromJson(data.mid(pos + 4)).object());
                if (replies.isEmpty())
                  return;
                auto body = replies.takeFirst();
                socket->write(
                    "HTTP/1.1 " + status + "\r\nConnection: close\r\nContent-Type: "
                    "application/json\r\nContent-Length: " +
                    QByteArray::number(body.size()) + "\r\n\r\n" + body);
                socket->disconnectFromHost();
              });
    });
  }
  Model model(Protocol protocol = Protocol::Responses) {
    return {protocol, QUrl(QString("http://127.0.0.1:%1/v1").arg(serverPort())),
            "test", "dummy"};
  }
};
} // namespace
