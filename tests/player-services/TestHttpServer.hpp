#pragma once

#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QUrl>
#include <functional>

struct ApiRequest {
    QByteArray method, path, headers, body;
};

struct ApiResponse {
    int code = 200;
    QByteArray body;
    QByteArray type = "application/json";
    QByteArray headers;
    int delay = 0;
};

class TestHttpServer final : public QTcpServer {
public:
    QList<ApiRequest> requests;
    std::function<ApiResponse(const ApiRequest &)> respond;

    QUrl url(const QString &path) const {
        return QUrl(QString("http://127.0.0.1:%1").arg(serverPort()) + path);
    }

    TestHttpServer() {
        connect(this, &QTcpServer::newConnection, this, [this] {
            while (auto *socket = nextPendingConnection()) {
                connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
                connect(socket, &QTcpSocket::readyRead, socket, [this, socket, buffer = QByteArray()]() mutable {
                    buffer += socket->readAll();
                    const auto split = buffer.indexOf("\r\n\r\n");
                    if (split < 0) return;
                    const auto header = buffer.left(split);
                    int size = 0;
                    for (const auto &line : header.split('\n'))
                        if (line.toLower().startsWith("content-length:")) size = line.mid(15).trimmed().toInt();
                    if (buffer.size() < split + 4 + size) return;
                    const auto line = header.split('\n').first().split(' ');
                    requests.append({line.at(0), line.at(1), header, buffer.mid(split + 4, size)});
                    const ApiResponse response = respond(requests.last());
                    const auto data = "HTTP/1.1 " + QByteArray::number(response.code) +
                        " Mock\r\nContent-Type: " + response.type + "\r\nConnection: close\r\n" +
                        response.headers + "Content-Length: " + QByteArray::number(response.body.size()) +
                        "\r\n\r\n" + response.body;
                    QTimer::singleShot(response.delay, socket, [socket, data] {
                        socket->write(data);
                        socket->disconnectFromHost();
                    });
                });
            }
        });
    }
};
