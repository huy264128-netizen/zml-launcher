#pragma once
#include <QProcess>
#ifndef ZML_SANDBOX
using GameProcess = QProcess;
#else
#include <QTimer>
#include <memory>
#include <expected>
struct LaunchPlan;
struct LaunchAccount;
class AppContext;
class Instance;
struct SandboxSession;
int sandboxHelper();
std::expected<void, QString> prepareSandbox(LaunchPlan &, AppContext &, const Instance &, const LaunchAccount &, QStringList &);

// QProcess and the native sandbox pipes both implement the runner's byte stream.
class GameProcess final : public QIODevice {
    Q_OBJECT
public:
    GameProcess();
    ~GameProcess() override;
    QProcess normal;
    std::shared_ptr<SandboxSession> sandbox;
    void start(const QString &, const QStringList &);
    void kill();
    void terminate();
    void closeWriteChannel();
    QProcess::ProcessState state() const;
    qint64 processId() const;
    QByteArray readAllStandardError();
    QByteArray readAllStandardOutput();
    bool isSequential() const override { return true; }
    qint64 bytesAvailable() const override;
signals:
    void started();
    void readyReadStandardError();
    void readyReadStandardOutput();
    void errorOccurred(QProcess::ProcessError);
    void finished(int, QProcess::ExitStatus);
private:
    qint64 readData(char *, qint64) override;
    qint64 writeData(const char *, qint64) override;
    void poll();
    QTimer timer;
    QByteArray out, err, pending;
    bool closing = false;
};
#endif
