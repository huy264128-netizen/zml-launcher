#pragma once

#include "Agent/Model.hpp"
#include <QJsonDocument>
#include <QTcpServer>
#include <QTcpSocket>

// Strictly loopback. Keep model discovery separate from chat to make the
// settings page's debounced catalog fetch independent of test timing.
class ProviderServer final : public QTcpServer {
public:
  struct Reply {
    QByteArray payload;
    int status = 200;
    QByteArray location;
  };
  QList<Reply> replies;
  Reply catalog{R"({"data":[{"id":"mock-model"}]})"};
  QList<QByteArray> headers, catalogHeaders;
  QList<QJsonObject> requests;

  ProviderServer() {
    if (!listen(QHostAddress::LocalHost))
      qFatal("Could not listen on loopback");
    connect(this, &QTcpServer::newConnection, this, [this] {
      auto *socket = nextPendingConnection();
      connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
      connect(socket, &QTcpSocket::readyRead, this,
              [this, socket, data = QByteArray{}]() mutable {
                data += socket->readAll();
                const auto split = data.indexOf("\r\n\r\n");
                if (split < 0)
                  return;
                const auto header = data.left(split).toLower();
                int length = 0;
                for (const auto &line : header.split('\n'))
                  if (line.startsWith("content-length:"))
                    length = line.mid(15).trimmed().toInt();
                if (data.size() < split + 4 + length)
                  return;
                Reply response;
                if (header.startsWith("get ")) {
                  catalogHeaders.append(header);
                  response = catalog;
                } else {
                  headers.append(header);
                  requests.append(
                      QJsonDocument::fromJson(data.mid(split + 4, length))
                          .object());
                  if (replies.isEmpty())
                    return; // Simulate an in-flight request.
                  response = replies.takeFirst();
                }
                const auto type = header.contains("accept: text/event-stream")
                                      ? "text/event-stream"
                                      : "application/json";
                QByteArray http =
                    "HTTP/1.1 " + QByteArray::number(response.status) +
                    " Test\r\nConnection: close\r\nContent-Type: " + type +
                    "\r\nContent-Length: " +
                    QByteArray::number(response.payload.size()) + "\r\n";
                if (!response.location.isEmpty())
                  http += "Location: " + response.location + "\r\n";
                socket->write(http + "\r\n" + response.payload);
                socket->disconnectFromHost();
              });
    });
  }

  zml::agent::Model model(zml::agent::Protocol protocol =
                              zml::agent::Protocol::ChatCompletions) const {
    return {protocol, QUrl(QString("http://127.0.0.1:%1/v1").arg(serverPort())),
            "mock-model", "mock-key"};
  }
};
