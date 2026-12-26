#pragma once

#include <QImage>
#include <QNetworkAccessManager>
#include <expected>

struct LaunchAccount;

// 不持有 Profile 或刷新令牌，每次操作只使用调用方刚取得的已验证快照。
class SkinService final : public QObject {
    Q_OBJECT
public:
    using QObject::QObject;
    ~SkinService() override { cancel(); }
    static constexpr qint64 maxPngSize = 256 * 1024;
    static std::expected<QImage, QString> decode(const QByteArray &png);
    void load(const LaunchAccount &account);
    void upload(const LaunchAccount &account, const QImage &image, bool slim);
    void reset(const LaunchAccount &account);
    void cancel();
#ifdef ZML_AUTH_TESTS
    void useLoopback(quint16 port) { testPort = port; }
#endif

signals:
    void loaded(const QImage &image, bool slim);
    void changed(bool wasReset);
    void failed(const QString &message);

private:
    enum class Operation { Read, Upload, Reset };
    void send(Operation operation, const LaunchAccount &account, const QByteArray &png = {}, bool slim = false);
    void loadTexture(const QJsonObject &profile);
    QUrl endpoint(const QString &host, const QString &path) const;
    QNetworkAccessManager network;
    QNetworkReply *reply = nullptr;
#ifdef ZML_AUTH_TESTS
    quint16 testPort = 0;
#endif
};
