#include "GameRunner/JvmGameRunner.hpp"

#include <QFileInfo>

JvmGameRunner::JvmGameRunner(AppContext &context, DotMinecraft &directory,
                             Instance &gameInstance, const LaunchPlan &launchPlan,
                             QObject *parent)
    : AbstractGameRunner(context, directory, gameInstance, parent), plan(launchPlan) {
    process.setParent(this);
    killTimer.setParent(this);
#ifdef ZML_SANDBOX
    process.normal.setProcessChannelMode(QProcess::MergedChannels);
#else
    process.setProcessChannelMode(QProcess::MergedChannels);
#endif
    killTimer.setSingleShot(true);
    killTimer.setInterval(3000);
    connect(&killTimer, &QTimer::timeout, this, [this] { process.kill(); });
    connect(&process, &GameProcess::started, this, [this] {
        if (stopping)
            process.terminate();
        emit processStarted(process.processId());
    });
    connect(&process, &GameProcess::readyReadStandardOutput, this, [this] {
        const auto bytes = process.readAllStandardOutput();
        if (!bytes.isEmpty())
            emit sendLog(bytes);
    });
    connect(&process, &GameProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        emit sendLog((QStringLiteral("JVM process: ") + process.errorString() + '\n').toUtf8());
        if (error == QProcess::FailedToStart)
            finish(-1);
    });
    connect(&process, &GameProcess::finished, this,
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
#ifdef ZML_SANDBOX
        if (!process.sandbox) process.normal.waitForFinished(3000);
#else
        process.waitForFinished(3000);
#endif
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
        emit sendLog(tr("找不到 JVM 可执行文件，或没有执行权限。\n").toUtf8());
        finish(-1);
        return;
    }
    if (!plan.workingDirectory.exists()) {
        emit sendLog(tr("游戏实例目录不存在。\n").toUtf8());
        finish(-1);
        return;
    }
    const auto arguments = plan.commandArguments();
    for (const auto &argument : arguments) {
        if (argument.contains(QChar::Null)) {
            emit sendLog(tr("进程参数中含有 NUL 字符。\n").toUtf8());
            finish(-1);
            return;
        }
    }
#ifdef ZML_SANDBOX
    process.sandbox = plan.sandbox;
    configureGameProcess(process.normal, plan.workingDirectory);
#else
    configureGameProcess(process, plan.workingDirectory);
#endif
    process.start(executable.absoluteFilePath(), arguments);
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
