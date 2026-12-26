#pragma once

#include <QNetworkReply>
#include <QTimer>
#include <utility>

// 仅用于驻留内存的小型 API 响应。文件安装仍通过 DownloadManager。
namespace zml::http {
inline void cancel(QNetworkReply *&reply, QObject *owner) {
    if (!reply) return;
    auto *pending = std::exchange(reply, nullptr);
    pending->disconnect(owner);
    pending->abort();
    pending->deleteLater();
}

inline QNetworkRequest request(const QUrl &url) {
    QNetworkRequest req(url);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    req.setAttribute(QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);
    req.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    req.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    req.setTransferTimeout(15000);
    req.setRawHeader("User-Agent", "ZML-Launcher");
    return req;
}

struct Response {
    int status;
    QByteArray body;
    QNetworkReply::NetworkError error;
    bool tooLarge;

    bool ok() const {
        return !tooLarge && error == QNetworkReply::NoError && status >= 200 && status < 300;
    }
};

template<typename Callback>
void receive(QNetworkReply *reply, QObject *owner, qint64 limit, Callback done) {
    reply->setReadBufferSize(limit + 1);
    QObject::connect(reply, &QNetworkReply::readyRead, reply, [reply, limit] {
        if (reply->bytesAvailable() > limit) reply->abort();
    });
    // 传输超时只限制连续无数据的时间，另设一次请求的总时限。
    QTimer::singleShot(25000, reply, [reply] {
        if (reply->isRunning()) reply->abort();
    });
    QObject::connect(reply, &QNetworkReply::finished, owner, [reply, limit, done = std::move(done)] {
        reply->deleteLater();
        Response response{reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(),
            {}, reply->error(), reply->bytesAvailable() > limit};
        if (response.ok()) {
            response.body = reply->read(limit + 1);
            response.tooLarge = response.body.size() > limit;
        }
        done(response);
    });
}
}
