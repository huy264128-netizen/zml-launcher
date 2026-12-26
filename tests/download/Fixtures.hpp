#pragma once

#include "Download/DownloadManager.hpp"
#include <QHostAddress>
#include <QRegularExpression>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QUrl>

class FakeDownloads : public DownloadManager {
public:
  using DownloadManager::registerTask;
  using DownloadManager::updateTask;

  DownloadTaskPtr download(QStringList urls, QString directory,
                           QString name) override {
    auto task = DownloadTaskPtr::create(urls, directory, name);
    registerTask(task);
    return task;
  }

  void refreshTask(const DownloadTaskPtr &) override { ++polls; }

  int polls = 0;
  bool reject = false;
  bool controls = true;
  bool supports(Action) const override { return controls; }
  bool perform(const DownloadTaskPtr &task, Action action) override {
    if (reject)
      return false;
    using State = DownloadTask::State;
    const auto state = action == Action::Cancel  ? State::Removed
                       : action == Action::Pause ? State::Paused
                                                 : State::Active;
    updateTask(task, state, task->completedBytes(), task->totalBytes());
    return true;
  }
};

// 提供慢速、Range、空文件、无 Content-Length、错误和切换恢复的本地 HTTP 服务。
class HttpFixture : public QTcpServer {
public:
  HttpFixture() {
    connect(this, &QTcpServer::newConnection, this, [this] {
      while (hasPendingConnections()) {
        auto *socket = nextPendingConnection();
        connect(socket, &QTcpSocket::disconnected, socket,
                &QObject::deleteLater);
        connect(
            socket, &QTcpSocket::readyRead, socket,
            [this, socket, request = QByteArray{}, handled = false]() mutable {
              request += socket->readAll();
              if (handled || !request.contains("\r\n\r\n"))
                return;
              handled = true;
              respond(socket, request);
            });
      }
    });
  }
  QString url(const QString &path) const {
    return QStringLiteral("http://127.0.0.1:%1/%2").arg(serverPort()).arg(path);
  }

  bool recovered = false;
  QHash<QString, int> requests;
  const QByteArray quick{"test file\n"};
  const QByteArray slow = QByteArray(1536 * 1024, 'x');

private:
  void respond(QTcpSocket *socket, const QByteArray &request) {
    const QString path =
        QUrl::fromEncoded(request.split(' ').value(1)).path().mid(1);
    ++requests[path];
    if (path == "missing" || (path == "recover" && !recovered)) {
      socket->write("HTTP/1.1 404 Not Found\r\nContent-Length: "
                    "0\r\nConnection: close\r\n\r\n");
      socket->disconnectFromHost();
      return;
    }
    if (path == "truncated") {
      socket->write("HTTP/1.1 200 OK\r\nContent-Length: 100\r\nConnection: "
                    "close\r\n\r\nshort");
      socket->disconnectFromHost();
      return;
    }
    const bool delayed = path.startsWith("slow");
    const auto payload = delayed           ? slow
                         : path == "empty" ? QByteArray{}
                                           : quick;
    const auto range = QRegularExpression("(?i)Range: bytes=(\\d+)-(\\d*)")
                           .match(QString::fromLatin1(request));
    qint64 offset = 0, end = payload.size();
    QByteArray response;
    if (range.hasMatch()) {
      offset = range.captured(1).toLongLong();
      if (!range.captured(2).isEmpty())
        end = qMin(end, range.captured(2).toLongLong() + 1);
      response = "HTTP/1.1 206 Partial Content\r\nContent-Range: bytes " +
                 QByteArray::number(offset) + "-" +
                 QByteArray::number(end - 1) + "/" +
                 QByteArray::number(payload.size()) + "\r\n";
    } else {
      response = "HTTP/1.1 200 OK\r\n";
    }
    if (path != "unknown")
      response +=
          "Content-Length: " + QByteArray::number(end - offset) + "\r\n";
    response += "Accept-Ranges: bytes\r\nConnection: close\r\n\r\n";
    socket->write(response);
    if (!delayed) {
      socket->write(payload.mid(offset, end - offset));
      socket->disconnectFromHost();
      return;
    }
    auto *timer = new QTimer(socket);
    connect(timer, &QTimer::timeout, socket,
            [socket, timer, offset, end, payload]() mutable {
              const auto chunk = qMin<qint64>(8192, end - offset);
              if (chunk <= 0 ||
                  socket->write(payload.mid(offset, chunk)) != chunk) {
                timer->stop();
                socket->disconnectFromHost();
                return;
              }
              offset += chunk;
            });
    timer->start(15);
  }
};
