#include "GameRunner/JniProcessGameRunner.hpp"
#include "../FixtureAccount.hpp"
#include "GameRunner/JniGameRunner.hpp"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>
#include <QtEndian>

// 测试无需访问用户配置或 Keychain。
AppContext::AppContext() {}

class JniGameRunnerTest : public QObject {
    Q_OBJECT
    AppContext context;
    DotMinecraft minecraft{context};
    Instance instance{context};
    QTemporaryDir directory;
    QByteArray output;

    QStringList options() const { return {"-cp", "classes with spaces"}; }
    LaunchPlan makePlan(const QStringList &jvm, const QString &main, const QStringList &game) const {
        return {instance.selectedJvm, instance.directory, jvm, main, game, {}, {}};
    }
    void record(AbstractGameRunner &runner) {
        connect(&runner, &AbstractGameRunner::sendLog, this,
                [this](const QByteArray &bytes) { output += bytes; });
    }
private slots:
    void initTestCase() {
        QVERIFY(directory.isValid());
        QVERIFY(QDir(directory.path()).mkpath("classes with spaces"));
        QVERIFY(QFile::copy(QStringLiteral(ZML_TEST_CLASSES "/RunnerFixture.class"),
                           directory.filePath("classes with spaces/RunnerFixture.class")));
        QVERIFY(QFile::copy(QStringLiteral(ZML_TEST_CLASSES "/RunnerFixture.class"),
                           directory.filePath("RunnerFixture.class")));
        instance.directory = QDir(directory.path());
        instance.selectedJvm = qEnvironmentVariable("ZML_TEST_JAVA_HOME", ZML_TEST_JAVA_HOME);
    }

    void host() {
        JniProcessGameRunner waiting(context, minecraft, instance, makePlan(options(), "RunnerFixture", {"wait"}));
        record(waiting);
        QSignalSpy stopped(&waiting, &AbstractGameRunner::streamFinished);
        waiting.launch();
        QTRY_VERIFY_WITH_TIMEOUT(output.contains("MAIN_READY"), 10000);
        JniProcessGameRunner other(context, minecraft, instance, makePlan(options(), "RunnerFixture", {"exit", "-7"}));
        record(other);
        QSignalSpy done(&other, &AbstractGameRunner::streamFinished);
        for (int i = 1; i <= 2; ++i) {
            other.launch();
            other.launch();
            QTRY_COMPARE_WITH_TIMEOUT(done.count(), i, 10000);
            QCOMPARE(done.last().first().toInt(), -7);
        }
        QVERIFY(stopped.isEmpty());
        waiting.terminate();
        QTRY_COMPARE_WITH_TIMEOUT(stopped.count(), 1, 5000);
        QCOMPARE(stopped.first().first().toInt(), -1);
        QVERIFY(output.contains("MAIN_INTERRUPTED"));
    }

    void hostPackets() {
        const auto text = QStringLiteral("中文😀\nZML1").repeated(12000);
        JniProcessGameRunner runner(context, minecraft, instance,
            makePlan(options(), "RunnerFixture", {"pipes", text}));
        record(runner);
        QSignalSpy done(&runner, &AbstractGameRunner::streamFinished);
        runner.launch();
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 10000);
        QCOMPARE(done.first().first().toInt(), 0);
        QVERIFY(output.contains("native-ZML1abcd"));
        output.replace("native-ZML1abcd", "");
        QVERIFY(output.contains(text.toUtf8()));
    }

    void hostControl() {
        const auto json = QJsonDocument(QJsonObject{{"java", instance.selectedJvm},
            {"main", "RunnerFixture"}, {"jvm", QJsonArray::fromStringList(options())},
            {"game", QJsonArray{"wait"}}}).toJson(QJsonDocument::Compact);
        QByteArray launch(5, '\1');
        qToLittleEndian(quint32(json.size() + 5), launch.data());
        launch += json;
        const auto stop = QByteArray::fromHex("0500000002");
        for (int split : {4, 5}) {
            QProcess child;
            child.setWorkingDirectory(directory.path());
            child.start(QCoreApplication::applicationFilePath(), {"--jni-worker"});
            QVERIFY(child.waitForStarted());
            child.write(launch + stop.left(split));
            if (split == 4) {
                QVERIFY(child.waitForReadyRead(5000));
                QVERIFY(!child.waitForFinished(250));
                child.write(stop.mid(split));
            }
            QVERIFY(child.waitForFinished(5000));
            QCOMPARE(child.exitStatus(), QProcess::NormalExit);
            QCOMPARE(child.exitCode(), 0);
            const auto reply = child.readAllStandardOutput();
            const auto stopped = QByteArray::fromHex("0900000004ffffffff");
            if (split == stop.size()) {
                // 完整的 Stop 随 Launch 到达时，不能再运行游戏或输出启动日志。
                QCOMPARE(reply, stopped);
            } else {
                QVERIFY(reply.contains("MAIN_READY"));
                QVERIFY(reply.endsWith(stopped));
            }
        }
    }

    void hostInvalid() {
        for (const char *hex : {"03000000", "ffffffff", "0500000002", "09000000017b"}) {
            QProcess child;
            child.start(QCoreApplication::applicationFilePath(), {"--jni-worker"});
            child.write(QByteArray::fromHex(hex));
            child.closeWriteChannel();
            QVERIFY(child.waitForFinished(5000));
            QCOMPARE(child.exitStatus(), QProcess::NormalExit);
            QCOMPARE(child.exitCode(), 2);
            QVERIFY(child.readAllStandardOutput().isEmpty());
        }
    }

    void monitoring() {
        JniProcessGameRunner runner(context, minecraft, instance,
            makePlan(options(), "RunnerFixture", {"wait"}));
        QSignalSpy metrics(&runner, &JniProcessGameRunner::metricsUpdated);
        QSignalSpy snapshots(&runner, &JniProcessGameRunner::threadSnapshotReady);
        QSignalSpy done(&runner, &AbstractGameRunner::streamFinished);
        record(runner);
        QVERIFY(!runner.requestThreadSnapshot());
        runner.launch();
        QTRY_VERIFY_WITH_TIMEOUT(output.contains("MAIN_READY"), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(metrics.size() >= 2, 5000);
        const auto sample = metrics.last().first().toJsonObject();
        QVERIFY(sample["jvmti"].toBool());
        QVERIFY(sample["heapUsed"].toInteger(-1) >= 0);
        QVERIFY(sample["heapCommitted"].toInteger() > 0);
        QVERIFY(sample["heapCommitted"].toInteger() >= sample["heapUsed"].toInteger());
        QVERIFY(sample["uptimeMs"].toInteger() > metrics.first().first().toJsonObject()["uptimeMs"].toInteger());
        QVERIFY(sample["threads"].toInt() > 0);
        QVERIFY(sample["loadedClasses"].toInt() > 0);
        QVERIFY(sample.contains("gcTimeMs"));
        for (int n = 1; n <= 2; ++n) {
            QVERIFY(runner.requestThreadSnapshot());
            QVERIFY(!runner.requestThreadSnapshot());
            QTRY_COMPARE_WITH_TIMEOUT(snapshots.size(), n, 5000);
            const auto snapshot = snapshots.last().first().toJsonObject();
            QVERIFY2(!snapshot.contains("error"), qPrintable(snapshot["error"].toString()));
            bool found = false;
            for (const auto &thread : snapshot["threads"].toArray()) {
                auto item = thread.toObject();
                if (item["name"] != "ZML game main") continue;
                QVERIFY(item["frames"].toArray().contains("RunnerFixture.main"));
                QCOMPARE(item["state"].toString(), "TIMED_WAITING");
                found = true;
            }
            QVERIFY(found);
        }
        runner.terminate();
        QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 5000);
        QVERIFY(output.contains("MAIN_INTERRUPTED"));
        QVERIFY(!runner.requestThreadSnapshot());
    }

    void hostTimeout() {
        JniProcessGameRunner runner(context, minecraft, instance, makePlan(options(), "RunnerFixture", {"ignore-stop"}));
        record(runner);
        QSignalSpy done(&runner, &AbstractGameRunner::streamFinished);
        runner.launch();
        QTRY_VERIFY_WITH_TIMEOUT(output.contains("WAITING_FOR_KILL"), 10000);
        runner.terminate();
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 6000);
        QCOMPARE(done.first().first().toInt(), -1);
        QVERIFY(output.contains("IGNORED_STOP"));
    }

    void normal() {
        const QString originalCwd = QDir::currentPath();
        const QStringList args = {"normal", "", "path with spaces", QString::fromUtf8("中文😀"),
                                   QString(QChar::Null) + "embedded", "quote\"and\\slash"};
        QVERIFY(QDir(directory.path()).mkpath("versions/test"));
        const QDir versionDirectory(directory.filePath("versions/test"));
        QVERIFY(QFile::copy(QStringLiteral(ZML_TEST_JAR), versionDirectory.filePath("test.jar")));
        QJsonArray game;
        for (const auto &arg : args)
            game.append(arg);
        QFile metadata(versionDirectory.filePath("test.json"));
        QVERIFY(metadata.open(QIODevice::WriteOnly));
        metadata.write(QJsonDocument(QJsonObject{{"id", "test"}, {"mainClass", "RunnerFixture"},
            {"arguments", QJsonObject{{"game", game}}}}).toJson());
        metadata.close();
        Version version(context);
        version.directory = versionDirectory;
        QVERIFY(version.loadJson());
        LaunchContext launch;
        launch.minecraftDirectory = QDir(directory.path());
        launch.gameDirectory = instance.directory;
        launch.javaHome = instance.selectedJvm;
        launch.account = FixtureAccount::make("Test");
        auto prepared = version.prepareLaunch(launch);
        QVERIFY2(prepared.has_value(), prepared ? "" : qPrintable(prepared.error().message));
        JniGameRunner runner(context, minecraft, instance, *prepared);
        // Runner 持有快照及临时目录生命周期，不再依赖输入计划或实例配置。
        prepared->nativeWorkspace.reset();
        instance.selectedJvm.clear();
        record(runner);
        QSignalSpy done(&runner, &AbstractGameRunner::streamFinished);
        runner.launch();
        runner.launch();
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 10000);
        QCOMPARE(done.first().first().toInt(), 0);
        QVERIFY2(output.contains("stderr-marker"), output.constData());
        QVERIFY(output.contains("contextLoader=true"));
        QVERIFY(output.contains(("cwd=" + directory.path()).toUtf8()));
        for (const auto &arg : args.mid(1))
            QVERIFY(output.contains(("arg[" + arg + "]").toUtf8()));
        QCOMPARE(QDir::currentPath(), originalCwd);
        runner.launch();
        QCOMPARE(done.count(), 2);
        QCOMPARE(done.last().first().toInt(), -1);
        JniGameRunner second(context, minecraft, instance, makePlan(options(), "RunnerFixture", {"normal"}));
        QSignalSpy secondDone(&second, &AbstractGameRunner::streamFinished);
        second.launch();
        QCOMPARE(secondDone.count(), 1);
        QCOMPARE(secondDone.first().first().toInt(), -1);
    }

    void exception() {
        JniGameRunner runner(context, minecraft, instance, makePlan(options(), "RunnerFixture", {"exception"}));
        record(runner);
        QSignalSpy done(&runner, &AbstractGameRunner::streamFinished);
        runner.launch();
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 10000);
        QCOMPARE(done.first().first().toInt(), -1);
        QVERIFY(output.contains(QString::fromUtf8("fixture failure 中文").toUtf8()));
        QVERIFY(output.contains("RunnerFixture.main"));
    }

    void missingClass() {
        JniGameRunner runner(context, minecraft, instance, makePlan(options(), "MissingGameClass", {}));
        record(runner);
        QSignalSpy done(&runner, &AbstractGameRunner::streamFinished);
        runner.launch();
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 10000);
        QCOMPARE(done.first().first().toInt(), -1);
        QVERIFY(output.contains("ClassNotFoundException"));
    }

    void cooperativeStop() {
        JniGameRunner runner(context, minecraft, instance, makePlan(options(), "RunnerFixture", {"wait"}));
        record(runner);
        QSignalSpy done(&runner, &AbstractGameRunner::streamFinished);
        runner.launch();
        QTRY_VERIFY_WITH_TIMEOUT(output.contains("MAIN_READY") && output.contains("CHILD_READY"), 10000);
        runner.terminate();
        runner.terminate();
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 10000);
        QCOMPARE(done.first().first().toInt(), -1);
        QVERIFY(output.contains("MAIN_INTERRUPTED"));
        QVERIFY(output.contains("CHILD_INTERRUPTED"));
    }

    void backgroundThreads() {
        JniGameRunner runner(context, minecraft, instance, makePlan(options(), "RunnerFixture", {"background"}));
        record(runner);
        QSignalSpy done(&runner, &AbstractGameRunner::streamFinished);
        QElapsedTimer elapsed;
        elapsed.start();
        runner.launch();
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 10000);
        QCOMPARE(done.first().first().toInt(), 0);
        QVERIFY(output.contains("MAIN_RETURNED"));
        QVERIFY(output.contains("BACKGROUND_DONE"));
        QVERIFY(elapsed.elapsed() >= 250);
    }

    void stopAfterMainReturns() {
        JniGameRunner runner(context, minecraft, instance, makePlan(options(), "RunnerFixture", {"background-wait"}));
        record(runner);
        QSignalSpy done(&runner, &AbstractGameRunner::streamFinished);
        runner.launch();
        QTRY_VERIFY_WITH_TIMEOUT(output.contains("CHILD_READY") && output.contains("MAIN_READY"), 10000);
        QTest::qWait(100);
        QCOMPARE(done.count(), 0);
        runner.terminate();
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 10000);
        QCOMPARE(done.first().first().toInt(), -1);
        QVERIFY(output.contains("CHILD_INTERRUPTED"));
    }

    void invalidOptions() {
        JniGameRunner runner(context, minecraft, instance, makePlan({"-XX:ZmlNonexistentOption"}, "RunnerFixture", {}));
        record(runner);
        QSignalSpy done(&runner, &AbstractGameRunner::streamFinished);
        runner.launch();
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 10000);
        QCOMPARE(done.first().first().toInt(), -1);
        QVERIFY(output.contains("JNI_CreateJavaVM failed"));
    }

    void validation() {
        JniGameRunner runner(context, minecraft, instance, makePlan({"-cp"}, "RunnerFixture", {}));
        QSignalSpy done(&runner, &AbstractGameRunner::streamFinished);
        runner.terminate();
        runner.launch();
        QCOMPARE(done.count(), 1);
        QCOMPARE(done.first().first().toInt(), -1);
        // 参数校验失败不消耗 JVM 创建权。
        // 未指定 classpath 时默认查找实例目录，而不是启动器的 cwd。
        JniGameRunner valid(context, minecraft, instance, makePlan({}, "RunnerFixture", {"normal"}));
        QSignalSpy validDone(&valid, &AbstractGameRunner::streamFinished);
        valid.launch();
        QTRY_COMPARE_WITH_TIMEOUT(validDone.count(), 1, 10000);
        QCOMPARE(validDone.first().first().toInt(), 0);
    }

    void destruction() {
        auto plan = makePlan(options(), "RunnerFixture", {"wait-hold"});
        plan.nativeWorkspace = std::make_shared<QTemporaryDir>(directory.filePath("lease-XXXXXX"));
        QVERIFY(plan.nativeWorkspace->isValid());
        const auto nativePath = plan.nativeWorkspace->path();
        auto *runner = new JniGameRunner(context, minecraft, instance, plan);
        plan.nativeWorkspace.reset();
        record(*runner);
        runner->launch();
        QTRY_VERIFY_WITH_TIMEOUT(output.contains("MAIN_READY") && output.contains("CHILD_READY"), 10000);
        QElapsedTimer elapsed;
        elapsed.start();
        delete runner;
        QVERIFY(elapsed.elapsed() < 1000);
        QVERIFY(QFileInfo::exists(nativePath));
        QTRY_VERIFY_WITH_TIMEOUT(!QFileInfo::exists(nativePath), 5000);
    }

    void systemExit() {
        QProcess child;
        child.start(QCoreApplication::applicationFilePath(), {"systemExitChild"});
        QVERIFY(child.waitForFinished(15000));
        QCOMPARE(child.exitStatus(), QProcess::NormalExit);
        QCOMPARE(child.exitCode(), 0);
        QVERIFY(child.readAllStandardOutput().contains("GUARD_HOST_ALIVE 23"));
    }

    void systemExitChild() {
        JniGameRunner runner(context, minecraft, instance, makePlan(options(), "RunnerFixture", {"exit"}));
        record(runner);
        QSignalSpy done(&runner, &AbstractGameRunner::streamFinished);
        runner.launch();
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 10000);
        QCOMPARE(done.first().first().toInt(), 23);
        QVERIFY(output.contains("EXIT_FINALLY"));
        QCOMPARE(output.count("SHUTDOWN_HOOK"), 1);
        QVERIFY(!output.contains("UNEXPECTED_AFTER_EXIT"));
        QVERIFY(!output.contains("java.lang.ThreadDeath"));
        qInfo("GUARD_HOST_ALIVE 23");
    }

    void guardedExit_data() {
        QTest::addColumn<QStringList>("arguments");
        QTest::addColumn<int>("code");
        QTest::newRow("zero") << QStringList{"exit", "0"} << 0;
        QTest::newRow("negative") << QStringList{"exit", "-7"} << -7;
        QTest::newRow("runtime") << QStringList{"runtime-exit"} << 29;
        QTest::newRow("halt") << QStringList{"halt"} << 31;
        QTest::newRow("background") << QStringList{"background-exit"} << 42;
        QTest::newRow("workers") << QStringList{"exit-with-workers"} << 35;
        QTest::newRow("first-wins") << QStringList{"two-exits"} << 13;
    }

    void guardedExit() {
        QProcess child;
        child.start(QCoreApplication::applicationFilePath(),
                    {"guardedExitChild:" + QString::fromLatin1(QTest::currentDataTag())});
        QVERIFY(child.waitForFinished(15000));
        QCOMPARE(child.exitStatus(), QProcess::NormalExit);
        const auto stdoutBytes = child.readAllStandardOutput();
        const auto stderrBytes = child.readAllStandardError();
        QVERIFY2(child.exitCode() == 0, (stdoutBytes + stderrBytes).constData());
        QVERIFY(stdoutBytes.contains("GUARD_HOST_ALIVE"));
    }

    void guardedExitChild_data() { guardedExit_data(); }

    void guardedExitChild() {
        QFETCH(QStringList, arguments);
        QFETCH(int, code);
        JniGameRunner runner(context, minecraft, instance, makePlan(options(), "RunnerFixture", arguments));
        record(runner);
        QSignalSpy done(&runner, &AbstractGameRunner::streamFinished);
        runner.launch();
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 10000);
        QCOMPARE(done.first().first().toInt(), code);
        QVERIFY(output.contains("intercepted Java exit request"));
        QVERIFY(!output.contains("UNEXPECTED_AFTER_EXIT"));
        if (arguments.first() == "halt") QCOMPARE(output.count("SHUTDOWN_HOOK"), 1);
        if (arguments.first() == "exit-with-workers") QVERIFY(output.contains("EXIT_WORKER_INTERRUPTED"));
        // JVM 已销毁，Qt 事件循环仍能继续工作。
        bool delivered = false;
        QTimer::singleShot(0, this, [&] { delivered = true; });
        QTRY_VERIFY(delivered);
        qInfo("GUARD_HOST_ALIVE");
    }
};

int main(int argc, char *argv[]) {
    if (JniProcessGameRunner::isHost(argc, argv))
        return JniProcessGameRunner::runHost(argc, argv);
    QCoreApplication app(argc, argv);
    JniGameRunnerTest test;
    return QTest::qExec(&test, argc, argv);
}
#include "JniGameRunnerTest.moc"
