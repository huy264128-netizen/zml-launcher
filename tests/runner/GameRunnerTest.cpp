#include "GameRunner/JvmGameRunner.hpp"

#include <QCoreApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>
#include <cstdio>
#ifndef Q_OS_WIN
#include <csignal>
#endif

// 此测试只需上下文引用，避免真实配置和 Keychain 的读写。
AppContext::AppContext() {}

static LaunchPlan makePlan(const Instance &instance, const QStringList &arguments = {}) {
    return {instance.selectedJvm, instance.directory, arguments, {}, {}, {}, {}};
}

class GameRunnerTest : public QObject {
    Q_OBJECT
private slots:
    void argumentsAndRestart() {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        QDir dir(root.path());
        QVERIFY(dir.mkpath(QStringLiteral("java home 空格/bin")));
        QVERIFY(dir.mkpath(QStringLiteral("game 空格")));
#ifdef Q_OS_WIN
        const auto java = dir.filePath(QStringLiteral("java home 空格/bin/java.exe"));
#else
        const auto java = dir.filePath(QStringLiteral("java home 空格/bin/java"));
#endif
        QVERIFY(QFile::copy(QCoreApplication::applicationFilePath(), java));
        AppContext context;
        DotMinecraft minecraft(context);
        Instance instance(context);
        instance.selectedJvm = dir.filePath(QStringLiteral("java home 空格"));
        instance.directory = QDir(dir.filePath(QStringLiteral("game 空格")));
        const QStringList payload = {"-cp", "path with spaces/中文.jar", "", "a\"b", "trailing\\", "$HOME;literal"};
        JvmGameRunner runner(context, minecraft, instance,
                             makePlan(instance, QStringList{"--runner-helper"} + payload));
        const auto expectedCwd = instance.directory.absolutePath();
        instance.selectedJvm.clear();
        instance.directory = QDir(dir.filePath("missing")); // Runner 使用计划快照。
        QSignalSpy done(&runner, &AbstractGameRunner::streamFinished);
        QByteArray output;
        connect(&runner, &AbstractGameRunner::sendLog, this,
                [&](const QByteArray &bytes) { output += bytes; });
        for (int run = 0; run < 2; ++run) {
            output.clear();
            runner.launch();
            runner.launch(); // 活动期间不得额外启动一个进程。
            QTRY_COMPARE_WITH_TIMEOUT(done.count(), run + 1, 5000);
            QCOMPARE(done.at(run).at(0).toInt(), 7);
            QVERIFY(output.contains("stderr-marker"));
            const auto line = output.mid(output.indexOf("{REPORT}") + 8).split('\n').first();
            const auto report = QJsonDocument::fromJson(line).object();
            QCOMPARE(report.value("args").toArray(), QJsonArray::fromStringList(payload));
            QCOMPARE(report.value("cwd").toString(), expectedCwd);
        }
    }

    void invalidConfiguration() {
        AppContext context;
        DotMinecraft minecraft(context);
        Instance instance(context);
        JvmGameRunner runner(context, minecraft, instance, makePlan(instance));
        QSignalSpy done(&runner, &AbstractGameRunner::streamFinished);
        QSignalSpy logs(&runner, &AbstractGameRunner::sendLog);
        runner.launch();
        QCOMPARE(done.count(), 1);
        QCOMPARE(done.first().first().toInt(), -1);
        QVERIFY(!logs.isEmpty());
        QTemporaryDir root;
        instance.selectedJvm = QCoreApplication::applicationFilePath();
        instance.directory = QDir(root.filePath("missing"));
        JvmGameRunner missingDirectory(context, minecraft, instance, makePlan(instance));
        QSignalSpy missingDone(&missingDirectory, &AbstractGameRunner::streamFinished);
        missingDirectory.launch();
        QCOMPARE(missingDone.count(), 1);
        QCOMPARE(missingDone.first().first().toInt(), -1);
    }

    void terminateWhileStarting() {
        AppContext context;
        DotMinecraft minecraft(context);
        Instance instance(context);
        instance.selectedJvm = QCoreApplication::applicationFilePath();
        JvmGameRunner runner(context, minecraft, instance, makePlan(instance, {"--runner-helper", "--wait"}));
        QSignalSpy done(&runner, &AbstractGameRunner::streamFinished);
        runner.terminate();
        runner.launch();
        runner.terminate();
        runner.terminate();
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 7000);
        QTest::qWait(100);
        QCOMPARE(done.count(), 1);
    }

#ifndef Q_OS_WIN
    void failedToStart() {
        QTemporaryDir root;
        QFile executable(root.filePath("broken-java"));
        QVERIFY(executable.open(QIODevice::WriteOnly));
        executable.write("#!/nonexistent-zml-test/interpreter\n");
        executable.close();
        QVERIFY(executable.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        AppContext context;
        DotMinecraft minecraft(context);
        Instance instance(context);
        instance.selectedJvm = executable.fileName();
        JvmGameRunner runner(context, minecraft, instance, makePlan(instance));
        QSignalSpy done(&runner, &AbstractGameRunner::streamFinished);
        runner.launch();
        QTRY_COMPARE(done.count(), 1);
        QCOMPARE(done.first().first().toInt(), -1);
        runner.launch();
        QTRY_COMPARE(done.count(), 2);
    }

    void forceKill() {
        AppContext context;
        DotMinecraft minecraft(context);
        Instance instance(context);
        instance.selectedJvm = QCoreApplication::applicationFilePath();
        JvmGameRunner runner(context, minecraft, instance, makePlan(instance, {"--runner-helper", "--wait"}));
        QSignalSpy done(&runner, &AbstractGameRunner::streamFinished);
        QByteArray output;
        connect(&runner, &AbstractGameRunner::sendLog, this,
                [&](const QByteArray &bytes) { output += bytes; });
        runner.launch();
        QTRY_VERIFY(output.contains("ready"));
        runner.terminate();
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 7000);
        QCOMPARE(done.first().first().toInt(), -1);
    }
#endif

    void realJava() {
        const auto java = QStandardPaths::findExecutable("java");
        if (java.isEmpty())
            QSKIP("Java is not installed");
        AppContext context;
        DotMinecraft minecraft(context);
        Instance instance(context);
        instance.selectedJvm = java;
        JvmGameRunner runner(context, minecraft, instance, makePlan(instance, {"-version"}));
        QSignalSpy done(&runner, &AbstractGameRunner::streamFinished);
        QByteArray output;
        connect(&runner, &AbstractGameRunner::sendLog, this,
                [&](const QByteArray &bytes) { output += bytes; });
        runner.launch();
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 5000);
        QCOMPARE(done.first().first().toInt(), 0);
        QVERIFY(output.contains("version"));
    }
};

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    if (app.arguments().value(1) == "--runner-helper") {
        if (app.arguments().contains("--wait")) {
#ifndef Q_OS_WIN
            std::signal(SIGTERM, SIG_IGN);
#endif
            std::fprintf(stdout, "ready\n");
            std::fflush(stdout);
            return app.exec();
        }
        const auto report = QJsonDocument(QJsonObject{
            {"args", QJsonArray::fromStringList(app.arguments().mid(2))},
            {"cwd", QDir::currentPath()}}).toJson(QJsonDocument::Compact);
        std::fprintf(stdout, "{REPORT}%s\n", report.constData());
        std::fprintf(stderr, "stderr-marker\n");
        return 7;
    }
    GameRunnerTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "GameRunnerTest.moc"
