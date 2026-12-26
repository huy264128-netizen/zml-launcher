#pragma once

#include <QByteArray>
#include <QElapsedTimer>
#include <QObject>

class QTcpSocket;

struct ServerStatus {
    QString version;
    QString motd;
    int online = -1; // 服务器可隐藏人数。
    int maximum = -1;
    qint64 responseMs = 0;
};

// 一次由用户发起的 Java 版 Server List Ping。销毁对象即取消，不发送玩家资料。
class ServerStatusQuery final : public QObject {
    Q_OBJECT
public:
    explicit ServerStatusQuery(QObject *parent = nullptr);
    void start(const QString &address);
    void cancel();
#ifdef ZML_SERVER_TESTS
    void useLoopbackDns(quint16 port) { testDnsPort = port; }
#endif

signals:
    void succeeded(const ServerStatus &status);
    void failed(const QString &message);

private:
    void readStatus();
    void fail(const QString &message);
    QTcpSocket *socket;
    QElapsedTimer elapsed;
    QByteArray buffer;
    bool started = false;
    bool finished = false;
#ifdef ZML_SERVER_TESTS
    quint16 testDnsPort = 0;
#endif
};
