#pragma once
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QTimer>
#include <cstring>

namespace zml::storage::testing {
struct Response {
    int status;
    QByteArray body;
    QList<QNetworkReply::RawHeaderPair> headers{};
};

class Reply final : public QNetworkReply {
    QByteArray body;
public:
    Reply(const QNetworkRequest &req, Response answer, QObject *parent)
        : QNetworkReply(parent), body(std::move(answer.body)) {
        setRequest(req);
        setUrl(req.url());
        setAttribute(QNetworkRequest::HttpStatusCodeAttribute, answer.status);
        for (auto &[name, value] : answer.headers) {
            setRawHeader(name, value);
            if (name == "Location") setAttribute(QNetworkRequest::RedirectionTargetAttribute, QUrl::fromEncoded(value));
        }
        if (answer.status >= 400) setError(ContentAccessDenied, "do-not-expose");
        open(ReadOnly | Unbuffered);
        QTimer::singleShot(0, this, [this] {
            if (isFinished()) return;
            emit readyRead();
            if (isFinished()) return;
            setFinished(true);
            emit finished();
        });
    }
    qint64 bytesAvailable() const override { return body.size() + QIODevice::bytesAvailable(); }
    void abort() override {
        if (isFinished()) return;
        setError(OperationCanceledError, "aborted");
        setFinished(true);
        emit finished();
    }
    qint64 readData(char *target, qint64 max) override {
        if (body.isEmpty()) return -1;
        const auto size = qMin(max, body.size());
        std::memcpy(target, body.constData(), size);
        body.remove(0, size);
        return size;
    }
};

class MockNetwork final : public QNetworkAccessManager {
public:
    QList<Response> answers;
    QList<QNetworkRequest> requests;
    QList<QByteArray> bodies;
    QList<Operation> methods;

    QNetworkReply *createRequest(Operation op, const QNetworkRequest &request, QIODevice *body) override {
        requests << request;
        methods << op;
        bodies << (body ? body->readAll() : QByteArray{});
        return new Reply(request, answers.isEmpty() ? Response{500, {}} : answers.takeFirst(), this);
    }
};
} // namespace zml::storage::testing
