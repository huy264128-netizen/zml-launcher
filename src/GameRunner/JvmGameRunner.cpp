#include "GameRunner/JvmGameRunner.hpp"

#include <QFileInfo>

JvmGameRunner::JvmGameRunner(AppContext &context, DotMinecraft &directory,
                             Instance &gameInstance, const LaunchPlan &launchPlan,
                             QObject *parent)
    : AbstractGameRunner(context, directory, gameInstance, parent), plan(launchPlan) {
    process.setParent(this);
    killTimer.setParent(this);
    process.setProcessChannelMode(QProcess::MergedChannels);
    killTimer.setSingleShot(true);
    killTimer.setInterval(3000);
    connect(&killTimer, &QTimer::timeout, this, [this] { process.kill(); });
    connect(&process, &QProcess::started, this, [this] {
        if (stopping)
            process.terminate();
        emit processStarted(process.processId());
    });
    connect(&process, &QProcess::readyReadStandardOutput, this, [this] {
        const auto bytes = process.readAllStandardOutput();
        if (!bytes.isEmpty())
            emit sendLog(bytes);
    });
    connect(&process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        emit sendLog((QStringLiteral("JVM process: ") + process.errorString() + '\n').toUtf8());
        if (error == QProcess::FailedToStart)
            finish(-1);
    });
    connect(&process, &QProcess::finished, this,
            [this](int code, QProcess::ExitStatus status) {
        finish(status == QProcess::NormalExit ? code : -1);
    });
}

JvmGameRunner::~JvmGameRunner() {
    // runner 拥有子进程；析构时不留下仍在运行的 Java。
    disconnect(&process, nullptr, this, nullptr);
    killTimer.stop();
    if (process.state() != QProcess::NotRunning) {
        process.kill();
        process.waitForFinished(3000);
    }
}

void JvmGameRunner::launch() {
    if (active)
        return;
    active = true;
    stopping = false;

    QString program = plan.javaHome;
    if (!program.isEmpty() && QFileInfo(program).isDir()) {
#ifdef Q_OS_WIN
        program = QDir(program).filePath(QStringLiteral("bin/java.exe"));
#else
        program = QDir(program).filePath(QStringLiteral("bin/java"));
#endif
    }
    const QFileInfo executable(program);
    if (program.isEmpty() || !executable.isFile() || !executable.isExecutable()) {
        emit sendLog(QByteArrayLiteral("JVM executable is missing or not executable.\n"));
        finish(-1);
        return;
    }
    if (!plan.workingDirectory.exists()) {
        emit sendLog(QByteArrayLiteral("Game instance directory does not exist.\n"));
        finish(-1);
        return;
    }
    const auto arguments = plan.commandArguments();
    for (const auto &argument : arguments) {
        if (argument.contains(QChar::Null)) {
            emit sendLog(QByteArrayLiteral("A process argument contains an embedded NUL character.\n"));
            finish(-1);
            return;
        }
    }
    process.setProgram(executable.absoluteFilePath());
    process.setArguments(arguments);
    process.setWorkingDirectory(plan.workingDirectory.absolutePath());
    process.start();
}

void JvmGameRunner::terminate() {
    if (!active || stopping)
        return;
    stopping = true;
    process.terminate();
    killTimer.start();
}

void JvmGameRunner::finish(int exitCode) {
    if (!active)
        return;
    const auto bytes = process.readAllStandardOutput();
    if (!bytes.isEmpty())
        emit sendLog(bytes);
    killTimer.stop();
    active = false;
    stopping = false;
    emit streamFinished(exitCode);
}
