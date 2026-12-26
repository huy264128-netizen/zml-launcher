#pragma once

#include "Download/DownloadTask.hpp"
#include <QNetworkAccessManager>
#include <QUrl>
#include <memory>

class DownloadManager;
class QTemporaryDir;

class LauncherUpdater final : public QObject {
    Q_OBJECT
public:
    enum class State { Idle, Checking, Current, Available, Downloading, Verifying, Ready, Applying, Installed, Error };
    struct Release {
        QString version, fileName;
        QUrl url;
        QByteArray sha256;
        qint64 size = 0;
        QString notes;
    };

    // 下载管理器由应用持有，比更新控制器存活更久。
    explicit LauncherUpdater(DownloadManager &downloads, QObject *parent = nullptr);
    ~LauncherUpdater() override;
    static QString installedVersion();
    static QString repository();
    static QString packageName();
    State state() const { return phase; }
    const QString &message() const { return status; }
    const Release &release() const { return latest; }
    const QString &targetPath() const { return target; }
    int progress() const { return percent; }
    void check();
    void download();
    void cancel();
    // 仅在用户确认本次校验通过的版本和目标后调用。
    void installConfirmed();
#ifdef ZML_UPDATE_TESTS
    void useLoopback(quint16 port, QString testTarget);
#endif

signals:
    void stateChanged();
    void taskAdded(DownloadTaskPtr task);

private:
    void setState(State state, const QString &message);
    void inspect(const DownloadTaskPtr &task);
    void verify();
    DownloadManager &downloads;
    QNetworkAccessManager network;
    QNetworkReply *reply = nullptr;
    State phase = State::Idle;
    QString status, target;
    Release latest;
    DownloadTaskPtr transfer;
    std::shared_ptr<QTemporaryDir> staging;
    QByteArray executable, originalHash;
    int percent = -1;
#ifdef ZML_UPDATE_TESTS
    quint16 testPort = 0;
#endif
};
