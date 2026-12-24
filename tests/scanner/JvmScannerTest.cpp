#include "AppContext/JvmScanner.hpp"

#include <QFile>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest>
#include <algorithm>

// 不读写用户配置；scanner 测试只用到内存列表。
AppContext::AppContext() {}

namespace {
bool makeHome(const QString &path, const QByteArray &release) {
    const QDir home(path);
    if (!home.mkpath("bin"))
        return false;
#ifdef Q_OS_WIN
    QFile java(home.filePath("bin/java.exe"));
#else
    QFile java(home.filePath("bin/java"));
#endif
    if (!java.open(QIODevice::WriteOnly))
        return false;
    java.write("This file must never be executed by the scanner.\n");
    java.close();
    if (!java.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner))
        return false;
    QFile metadata(home.filePath("release"));
    return metadata.open(QIODevice::WriteOnly) && metadata.write(release) == release.size();
}
}

class JvmScannerTest : public QObject {
    Q_OBJECT
private slots:
    void discoverAndDeduplicate() {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const auto home = root.filePath("jdk 中文 21");
        QVERIFY(makeHome(home, "JAVA_VERSION=\"21.0.2\"\r\nIMPLEMENTOR=\"Example Vendor\"\r\n"));
        const auto legacy = root.filePath("jdk8");
        QVERIFY(makeHome(legacy, "JAVA_VERSION=\"1.8.0_402\"\n"));
        QVERIFY(makeHome(root.filePath("nested/deeper/jdk"), "JAVA_VERSION=\"26\"\n"));
        QStringList paths{root.path(), home, root.path(), "", root.filePath("missing")};
#ifndef Q_OS_WIN
        const auto alias = root.filePath("default-java");
        QVERIFY(QFile::link(home, alias));
        paths.append(alias);
#endif
        const auto found = JvmScanner::scan(paths);
        QCOMPARE(found.size(), 2);
        const auto jdk21 = std::find_if(found.begin(), found.end(), [](const jvmInfo &info) {
            return info.version == "21.0.2";
        });
        QVERIFY(jdk21 != found.end());
        QCOMPARE(jdk21->path.path(), QDir(home).canonicalPath());
        QCOMPARE(jdk21->name, QStringLiteral("Example Vendor 21.0.2"));
        const auto jdk8 = std::find_if(found.begin(), found.end(), [](const jvmInfo &info) {
            return info.version == "1.8.0_402";
        });
        QVERIFY(jdk8 != found.end());
        QCOMPARE(jdk8->name, QStringLiteral("jdk8"));
    }

    void rejectIncompleteInstallations() {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        QVERIFY(makeHome(root.filePath("no-version"), "IMPLEMENTOR=\"vendor\"\n"));
        QVERIFY(makeHome(root.filePath("empty-version"), "JAVA_VERSION=\"\"\n"));
        QVERIFY(makeHome(root.filePath("no-release"), "JAVA_VERSION=\"21\"\n"));
        QVERIFY(QFile::remove(root.filePath("no-release/release")));
        QVERIFY(QDir(root.path()).mkpath("not-java/bin"));
        QVERIFY(JvmScanner::scan({root.path()}).isEmpty());
    }

    void selectGraalVMForBuild() {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const auto ordinary = root.filePath("ordinary");
        const auto older = root.filePath("graal17");
        const auto compatible = root.filePath("graal21");
        const auto otherArch = root.filePath("arm");
        const auto preferred = root.filePath("graal25");
        QVERIFY(makeHome(ordinary, "JAVA_VERSION=\"21\"\n"));
        QVERIFY(makeHome(older, "JAVA_VERSION=\"17\"\n"));
        QVERIFY(makeHome(compatible, "JAVA_VERSION=\"21\"\nOS_ARCH=\"amd64\"\n"));
        QVERIFY(makeHome(otherArch, "JAVA_VERSION=\"21\"\nOS_ARCH=\"aarch64\"\n"));
        QVERIFY(makeHome(preferred, "JAVA_VERSION=\"25\"\n"));
#ifdef Q_OS_WIN
        const QString java = "/bin/java.exe", builder = "/bin/native-image.exe", agent = "/bin/native-image-agent.dll";
#else
        const QString java = "/bin/java", builder = "/bin/native-image", agent = "/lib/libnative-image-agent.so";
#endif
        for (const auto &home : {older, compatible, preferred, otherArch}) {
            QVERIFY(QFile::copy(home + java, home + builder));
            QVERIFY(JvmScanner::nativeImageBuilder(QDir(home)).isEmpty());
            QVERIFY(QDir().mkpath(QFileInfo(home + agent).absolutePath()));
            QVERIFY(QFile::copy(home + java, home + agent));
        }
        const auto savedGraal = qgetenv("GRAALVM_HOME");
        const auto savedJava = qgetenv("JAVA_HOME");
        const auto restore = qScopeGuard([&] {
            if (savedGraal.isNull()) qunsetenv("GRAALVM_HOME"); else qputenv("GRAALVM_HOME", savedGraal);
            if (savedJava.isNull()) qunsetenv("JAVA_HOME"); else qputenv("JAVA_HOME", savedJava);
        });
        qunsetenv("GRAALVM_HOME");
        qunsetenv("JAVA_HOME");
        AppContext context;
        context.cpuArch = "x86_64";
        context.settings.scanJavaOnStartup = false;
        context.settings.preferredJava = otherArch;
        context.jvmList = JvmScanner::scan({root.path()});
        const GraalVMSearch snapshot(context, ordinary);
        context.jvmList.clear();
        const auto best = snapshot.find(21);
        QVERIFY(best);
        QCOMPARE(best->path.canonicalPath(), QDir(compatible).canonicalPath());
        QVERIFY(!GraalVMSearch(context, older).find(21));
        qputenv("GRAALVM_HOME", compatible.toLocal8Bit());
        const auto fromEnvironment = GraalVMSearch(context, ordinary).find(21);
        QVERIFY(fromEnvironment);
        QCOMPARE(fromEnvironment->path.canonicalPath(), QDir(compatible).canonicalPath());
        context.settings.preferredJava = preferred;
        const auto global = GraalVMSearch(context, ordinary).find(21);
        QVERIFY(global);
        QCOMPARE(global->path.canonicalPath(), QDir(preferred).canonicalPath());
        const auto specific = GraalVMSearch(context, compatible + java).find(21);
        QVERIFY(specific);
        QCOMPARE(specific->path.canonicalPath(), QDir(compatible).canonicalPath());
        QVERIFY(QFile::remove(compatible + agent));
        QVERIFY(!snapshot.find(26));
        const auto fallback = snapshot.find(21);
        QVERIFY(fallback);
        QCOMPARE(fallback->path.canonicalPath(), QDir(preferred).canonicalPath());
    }

    void mergeSystemScan() {
        AppContext context;
        QTemporaryDir custom;
        context.jvmList.append({QDir(custom.path()), "custom", "Manual Java"});
        const auto found = JvmScanner::scan();
        context.scanJvm();
        QCOMPARE(context.jvmList.size(), found.size() + 1);
        QCOMPARE(context.jvmList.first().name, QStringLiteral("Manual Java"));
        context.scanJvm();
        QCOMPARE(context.jvmList.size(), found.size() + 1);
        for (const auto &info : found) {
            QVERIFY(!info.version.isEmpty());
            QVERIFY(!info.path.canonicalPath().isEmpty());
        }
    }
};

QTEST_GUILESS_MAIN(JvmScannerTest)
#include "JvmScannerTest.moc"
