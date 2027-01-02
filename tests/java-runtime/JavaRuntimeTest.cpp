#include "RuntimeFixture.hpp"
#include "JavaPackage_p.hpp"
#include "AppContext/JvmScanner.hpp"
#include "Download/DownloadManager.hpp"

#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

using namespace zml::java;
using namespace JavaFixture;

// 单元测试只使用临时配置，不构造账号或钥匙串服务。完整配置及启动链另由 offline_test 覆盖。
AppContext::AppContext() : osType(QSysInfo::kernelType()), cpuArch(QSysInfo::currentCpuArchitecture()) {}
void jvmInfo::configureConfig(ArrayConfigManager<jvmInfo> &manager) {
    manager.bind("path", &jvmInfo::path);
    manager.bind("version", &jvmInfo::version);
    manager.bind("name", &jvmInfo::name);
}

namespace {
bool writeBytes(const QString &name, const QByteArray &bytes) {
    QFile file(name);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}
QByteArray readBytes(const QString &name) {
    QFile file(name);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

class Downloads final : public DownloadManager {
public:
    QList<DownloadTaskPtr> requests;
    QHash<QString, QByteArray> responses;
    bool defer = false;
    bool completeOnRefresh = false;

    void offer(const Target &target, const QByteArray &package, int security = 7, int build = 1) {
        const auto record = entry(target, package, security, build);
        responses.insert(target.manifestUrl(), manifest(record));
        responses.insert(url(record), package);
    }

    DownloadTaskPtr download(QStringList urls, QString directory, QString fileName) override {
        Q_ASSERT(QThread::currentThread() == thread());
        auto task = DownloadTaskPtr::create(urls, directory, fileName);
        requests.append(task);
        if (!defer) finish(task);
        return task;
    }

    void finish(DownloadTaskPtr task) {
        const auto found = responses.constFind(task->urls().first());
        if (found == responses.cend() || !writeBytes(QDir(task->directory()).filePath(task->fileName()), *found)) {
            updateTask(task, DownloadTask::State::Failed, 0, 0, "backend-private-value");
            return;
        }
        updateTask(task, DownloadTask::State::Complete, found->size(), found->size());
    }
    void refreshTask(const DownloadTaskPtr &task) override {
        if (completeOnRefresh) finish(task);
    }
};
} // namespace

class JavaRuntimeTest final : public QObject {
    Q_OBJECT
    AppContext context;
    Target target;
    std::unique_ptr<QTemporaryDir> temporary;

private slots:
    void init() {
        temporary = std::make_unique<QTemporaryDir>();
        QVERIFY(temporary->isValid());
        context.settings = {};
        context.jvmList.clear();
        context.launcherProfileDir = QDir(temporary->filePath("配置 文件"));
        context.javaConfig = context.launcherProfileDir.filePath("java.json");
        const auto native = targetFor(context, 21);
        QVERIFY(native);
        target = *native;
    }

    void platformSelection() {
        QCOMPARE(targetFor(0, "linux", "x86_64")->major, 8);
        QCOMPARE(targetFor(8, "linux", "AMD64")->arch, "x64");
        QCOMPARE(targetFor(11, "windows", "x64")->major, 11);
        QCOMPARE(targetFor(16, "Linux", "arm64")->major, 17);
        QCOMPARE(targetFor(17, "winnt", "ARM64")->major, 21);
        QCOMPARE(targetFor(21, "winnt", "aarch64")->manifestUrl(),
                 "https://api.adoptium.net/v3/assets/latest/21/hotspot?architecture=aarch64&image_type=jre&os=windows&vendor=eclipse");
        QCOMPARE(targetFor(24, "linux", "amd64")->major, 25);
        QCOMPARE(targetFor(26, "linux", "amd64")->major, 26);
        QCOMPARE(targetFor(21, "alpine-linux", "aarch64")->os, "alpine-linux");
        QVERIFY(!targetFor(-1, "linux", "x64"));
        QVERIFY(!targetFor(200, "linux", "x64"));
        QVERIFY(!targetFor(8, "windows", "x86"));
        QVERIFY(!targetFor(21, "darwin", "x64"));
        QVERIFY(!targetFor(21, "linux", ""));
    }

    void exactTargets() {
        AppContext local;
        local.osType = "linux";
        local.cpuArch = "x86_64";
        JavaRequirement requirement(25);
        requirement.allowedMajors = {16, 21, 26};
        QCOMPARE(targetFor(local, requirement)->major, 21);
        requirement.allowedMajors = {16, 18};
        QVERIFY(!targetFor(local, requirement));
        requirement.allowedMajors = {26};
        QCOMPARE(targetFor(local, requirement)->major, 26);
        local.osType = "winnt";
        local.cpuArch = "arm64";
        requirement.allowedMajors = {17, 25};
        QCOMPARE(targetFor(local, requirement)->major, 25);
        requirement.allowedMajors = {17};
        QVERIFY(!targetFor(local, requirement));
    }

    void manifests() {
        for (const auto &platform : QList<Target>{{"linux","x64",8}, {"linux","aarch64",17},
                                                  {"windows","aarch64",21}, {"windows","x64",25}}) {
            const auto old = entry(platform, "old", 6);
            const auto newBuild = entry(platform, "new", 7, 5);
            const auto earlyBuild = entry(platform, "early", 7, 1);
            auto wrong = platform;
            wrong.arch = wrong.arch == "x64" ? "aarch64" : "x64";
            const QJsonArray list{old, entry(wrong, "wrong", 10), newBuild, earlyBuild};
            const auto parsed = parseManifest(QJsonDocument(list).toJson(), platform);
            QVERIFY(parsed);
            QCOMPARE(parsed->url, url(newBuild));
            QCOMPARE(parsed->javaVersion, version(platform, 7));
            QCOMPARE(parsed->size, 3);
            QCOMPARE(parsed->version.segmentAt(4), 5);
            QVERIFY(!parseManifest(manifest(newBuild), wrong));
        }
        const Target legacy{"windows", "x64", 8};
        const auto windows = parseManifest(manifest(entry(legacy, "package", 514)), legacy);
        QVERIFY(windows);
        QVERIFY(windows->url.endsWith("/jdk8u514-b01/OpenJDK8U-jre_x64_windows_hotspot_8u514b01.zip"));
        const Target modern{"linux", "x64", 21};
        auto record = entry(modern, "package", 13, 2);
        auto numbers = record["version"].toObject();
        numbers.insert("patch", 1);
        record.insert("version", numbers);
        const auto bytes = manifest(record).replace("21.0.13", "21.0.13.1");
        const auto patched = parseManifest(bytes, modern);
        QVERIFY(patched);
        QCOMPARE(patched->javaVersion, "21.0.13.1");
        QVERIFY(patched->url.endsWith("/jdk-21.0.13.1%2B2/OpenJDK21U-jre_x64_linux_hotspot_21.0.13.1_2.tar.gz"));
        QVERIFY(!parseManifest(QByteArray(bytes).replace("_2.tar.gz", "_1.tar.gz"), modern));
        const auto original = entry(target, "package");
        for (const auto &field : {"image_type", "jvm_impl", "os", "architecture", "heap_size", "project"}) {
            auto record = original;
            auto binary = record["binary"].toObject();
            binary.insert(field, "different");
            record.insert("binary", binary);
            QVERIFY(!parseManifest(manifest(record), target));
        }
        for (const auto &field : {"checksum", "size", "link", "name"}) {
            auto record = original;
            auto binary = record["binary"].toObject();
            auto package = binary["package"].toObject();
            package.insert(field, "invalid");
            binary.insert("package", package);
            record.insert("binary", binary);
            QVERIFY(!parseManifest(manifest(record), target));
        }
        const auto encoded = manifest(original);
        QVERIFY(!parseManifest(QByteArray(encoded).replace("https://", "http://"), target));
        QVERIFY(!parseManifest(QByteArray(encoded).replace("github.com/", "github.com.example/"), target));
        QVERIFY(!parseManifest(QByteArray(encoded).replace("adoptium/", "other/"), target));
        QVERIFY(!parseManifest(QByteArray(encoded).replace("releases/download/", "releases/download/../"), target));
        QVERIFY(!parseManifest(QByteArray(encoded).replace("eclipse", "other"), target));
        QVERIFY(!parseManifest(QByteArray(encoded).replace("\"size\":7", "\"size\":-1"), target));
        QVERIFY(!parseManifest(QByteArray(encoded).replace("\"size\":7", "\"size\":1.5"), target));
        QVERIFY(!parseManifest(QByteArray(encoded).replace("\"size\":7", "\"size\":300000000"), target));
        QVERIFY(!parseManifest("invalid", target));
        QVERIFY(!parseManifest("[]", target));
        QVERIFY(!parseManifest(QByteArray(manifestLimit + 1, 'x'), target));
    }

    void installReuseRepairAndUpgrade() {
        Downloads backend;
        JavaRuntimeInstaller installer(context, backend);
        QSignalSpy success(&installer, &JavaRuntimeInstaller::installed);
        QSignalSpy failures(&installer, &JavaRuntimeInstaller::failed);
        QSignalSpy tasks(&installer, &JavaRuntimeInstaller::taskAdded);
        auto entries = files(target);
#ifndef Q_OS_WIN
        entries.append(File{"jdk/legal/base/LICENSE", "license"});
        entries.append({"jdk/legal/other/LICENSE", {}, 0777, "../base/LICENSE"});
#endif
        const auto first = archiveBytes(target, entries);
        QVERIFY(!first.isEmpty());
        backend.offer(target, first);
        const auto run = [&] {
            installer.install(target.major);
            installer.install(target.major);
            QTRY_VERIFY(!installer.busy());
            QVERIFY2(failures.isEmpty(), qPrintable(failures.isEmpty() ? QString{} : failures.last().first().toString()));
        };
        run();
        QCOMPARE(success.count(), 1);
        QCOMPARE(tasks.count(), 2);
        QCOMPARE(context.jvmList.size(), 1);
        const auto original = context.jvmList.first().path;
        QCOMPARE(context.findCompatibleJvm(21)->path, original);
        std::atomic_bool cancelled = false;
        QVERIFY(verifyInstalled(original, target, cancelled));
        cancelled = true;
        QVERIFY(!verifyInstalled(original, target, cancelled));
        cancelled = false;
        QVERIFY(readBytes(context.javaConfig).contains("21.0.7"));
        QVERIFY(!QFileInfo::exists(context.launcherProfileDir.filePath("launcher.json")));
        QVERIFY(!QFileInfo::exists(context.launcherProfileDir.filePath("onlineProfiles.json")));
        QVERIFY(!updateDue(context, context.jvmList.first()));
#ifndef Q_OS_WIN
        QCOMPARE(readBytes(original.filePath("legal/other/LICENSE")), "license");
        QVERIFY(!QFileInfo(original.filePath("legal/other/LICENSE")).isSymLink());
#endif
        run();
        QCOMPARE(success.count(), 2);
        QCOMPARE(tasks.count(), 3); // 只重取清单
        QVERIFY(success.last().last().toBool());
        QCOMPARE(context.jvmList.size(), 1);
        QCOMPARE(context.jvmList.first().path, original);
        context.settings.autoUpdateJava = true;
        QVERIFY(!updateDue(context, context.jvmList.first()));
        auto previous = QJsonDocument::fromJson(readBytes(original.filePath(receiptName))).object();
        previous.insert("checked", 1);
        QVERIFY(writeBytes(original.filePath(receiptName), QJsonDocument(previous).toJson()));
        QVERIFY(updateDue(context, context.jvmList.first()));
        context.settings.preferredJava = original.absolutePath();
        QVERIFY(!updateDue(context, context.jvmList.first()));
        // 损坏类库不能命中缓存，也不能原地覆盖被其他实例指定的目录。
        QVERIFY(writeBytes(original.filePath("lib/modules"), "corrupt"));
        QVERIFY(!verifyInstalled(original, target, cancelled));
        run();
        QCOMPARE(tasks.count(), 5);
        QVERIFY(!success.last().last().toBool());
        QVERIFY(context.jvmList.first().path != original);
        QCOMPARE(readBytes(original.filePath("lib/modules")), "corrupt");
        QCOMPARE(context.settings.preferredJava, original.absolutePath());
        context.settings.preferredJava.clear();
        const auto repaired = context.jvmList.first().path;
        const auto newer = archiveBytes(target, files(target, 8));
        backend.offer(target, newer, 8);
        run();
        QCOMPARE(tasks.count(), 7);
        QCOMPARE(context.findCompatibleJvm(21)->version, "21.0.8");
        QVERIFY(repaired.exists("lib/modules"));
        const auto saved = readBytes(context.javaConfig);
        backend.offer(target, first);
        installer.install(21);
        QTRY_COMPARE(failures.count(), 1);
        QVERIFY(failures.last().first().toString().contains("降级"));
        QCOMPARE(tasks.count(), 8);
        QCOMPARE(readBytes(context.javaConfig), saved);
        QCOMPARE(context.findCompatibleJvm(21)->version, "21.0.8");
        QTRY_VERIFY(!QDir(backend.requests.last()->directory()).exists());
    }

    void rejectBadPackages() {
        Downloads backend;
        JavaRuntimeInstaller installer(context, backend);
        QSignalSpy failures(&installer, &JavaRuntimeInstaller::failed);
        QSignalSpy success(&installer, &JavaRuntimeInstaller::installed);
        const auto expectFailure = [&](QByteArray bytes, QByteArray body = {}) {
            QVERIFY(!bytes.isEmpty());
            backend.offer(target, bytes);
            if (!body.isEmpty()) backend.responses[url(entry(target, bytes))] = body;
            installer.install(target.major);
            QTRY_COMPARE(failures.count(), 1);
            QVERIFY(!failures.takeFirst().first().toString().isEmpty());
            QVERIFY(!installer.busy());
            QVERIFY(success.isEmpty());
            QVERIFY(context.jvmList.isEmpty());
            QVERIFY(!QFileInfo::exists(context.javaConfig));
            QTRY_VERIFY(!QDir(backend.requests.last()->directory()).exists());
            QVERIFY(runtimeRoot(context).entryList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden).isEmpty());
        };
        const auto valid = archiveBytes(target, files(target));
        expectFailure(valid, valid.first(valid.size() - 2));
        expectFailure(valid, QByteArray(valid.size(), 'x'));
        expectFailure("wrong archive");
        for (auto name : {"jdk/../escape", "../escape", "/absolute/path", "jdk/C:/escape", "jdk/a\\b",
                          "jdk/nul.txt", "jdk/dir./file", "jdk/.zml-runtime.json", "other/file", "jdk/RELEASE"}) {
            auto items = files(target);
            items.append(File{name, "invalid"});
            expectFailure(archiveBytes(target, items));
        }
        for (auto link : {"../../../escape", "/etc/invalid", "../unknown"}) {
            auto items = files(target);
            items.append({"jdk/legal/link", {}, 0777, link});
            expectFailure(archiveBytes(target, items));
        }
        auto items = files(target);
        items.removeLast();
        expectFailure(archiveBytes(target, items));
        items = files(target);
        items[0].bytes.replace("OS_ARCH=\"", "OS_ARCH=\"bad");
        expectFailure(archiveBytes(target, items));
        items = files(target);
        items[0].bytes.replace("OS_NAME=\"", "OS_NAME=\"bad");
        expectFailure(archiveBytes(target, items));
        items = files(target);
        items[1].bytes.clear();
        expectFailure(archiveBytes(target, items));
        items = files(target);
        items[0].bytes.replace("JAVA_VERSION=\"21.0.7\"", "JAVA_VERSION=21.0.7");
        expectFailure(archiveBytes(target, items));
        items = files(target);
        items[0].bytes.append("JAVA_VERSION=\"21.0.1\"\n");
        expectFailure(archiveBytes(target, items));
        expectFailure(archiveBytes(target, files(target, 8)));
        QVERIFY(!QFileInfo::exists(temporary->filePath("escape")));
    }

    void windowsZipAndLegacyJava() {
        for (const auto &platform : QList<Target>{{"windows", "x64", 8}, {"windows","aarch64",21},
                                                  {"linux", "x64", 8}, {"linux", "aarch64", 17}}) {
            QTemporaryDir stage;
            QVERIFY(stage.isValid());
            const auto bytes = archiveBytes(platform, files(platform, 402));
            const auto package = parseManifest(manifest(entry(platform, bytes, 402)), platform);
            QVERIFY(package);
            const bool windows = platform.os == "windows";
            QVERIFY(writeBytes(stage.filePath(windows ? "runtime.zip" : "runtime.tar.gz"), bytes));
            const auto result = unpack(QDir(stage.path()), *package, std::make_shared<std::atomic_bool>(false));
            QCOMPARE(readBytes(stage.filePath(windows ? "home/bin/java.exe" : "home/bin/java")), "fixture");
            // 非当前系统的可执行文件不会被本机 JvmScanner 接受。
#ifdef Q_OS_WIN
            QCOMPARE(bool(result), windows);
#else
            QCOMPARE(bool(result), !windows);
#endif
        }
    }

    void cancellationAndLifetime() {
        Downloads backend;
        backend.defer = true;
        backend.offer(target, archiveBytes(target, files(target)));
        JavaRuntimeInstaller installer(context, backend), concurrent(context, backend);
        QSignalSpy successes(&installer, &JavaRuntimeInstaller::installed);
        QSignalSpy failed(&concurrent, &JavaRuntimeInstaller::failed);
        installer.install(21);
        QTRY_COMPARE(backend.requests.size(), 1);
        concurrent.install(21);
        QTRY_COMPARE(failed.size(), 1);
        QCOMPARE(backend.requests.size(), 1);
        backend.finish(backend.requests.first());
        QTRY_COMPARE(backend.requests.size(), 2);
        const auto path = backend.requests.last()->directory();
        installer.cancel();
        QVERIFY(!installer.busy());
        QVERIFY(QDir(path).exists());
        backend.finish(backend.requests.last());
        QTRY_VERIFY(!QDir(path).exists());
        QCOMPARE(successes.count(), 0);
        QVERIFY(!QFile::exists(context.javaConfig));

        auto owner = std::make_unique<JavaRuntimeInstaller>(context, backend);
        owner->install(21);
        QTRY_COMPARE(backend.requests.size(), 3);
        const auto second = backend.requests.last()->directory();
        owner.reset();
        QVERIFY(QDir(second).exists());
        backend.finish(backend.requests.last());
        QTRY_VERIFY(!QDir(second).exists());
        QCOMPARE(backend.requests.size(), 3);
        QVERIFY(context.jvmList.isEmpty());
        backend.completeOnRefresh = true;
        installer.install(21);
        QTRY_COMPARE(successes.count(), 1);
    }

    void errorsAndRecovery() {
        Downloads backend;
        JavaRuntimeInstaller installer(context, backend);
        QSignalSpy failures(&installer, &JavaRuntimeInstaller::failed);
        QSignalSpy successes(&installer, &JavaRuntimeInstaller::installed);
        installer.install(21);
        QTRY_COMPARE(failures.size(), 1);
        QVERIFY(!failures.first().first().toString().contains("backend-private-value"));
        backend.offer(target, archiveBytes(target, files(target)));
        const auto path = context.javaConfig;
        context.javaConfig = context.launcherProfileDir.absolutePath(); // 模拟配置无法写入
        installer.install(21);
        QTRY_COMPARE(failures.size(), 2);
        QVERIFY(context.jvmList.isEmpty());
        QVERIFY(!QFile::exists(path));
        context.javaConfig = path;
        installer.install(21);
        QTRY_COMPARE(successes.size(), 1);
        QVERIFY(successes.first().last().toBool());
        QVERIFY(QFile::exists(path));
        QCOMPARE(backend.requests.size(), 4);
    }

#ifndef Q_OS_WIN
    void rejectSymlinkRoot() {
        Downloads backend;
        JavaRuntimeInstaller installer(context, backend);
        QSignalSpy failures(&installer, &JavaRuntimeInstaller::failed);
        QTemporaryDir outside;
        QVERIFY(context.launcherProfileDir.mkpath("."));
        QVERIFY(QFile::link(outside.path(), runtimeRoot(context).absolutePath()));
        installer.install(21);
        QTRY_COMPARE(failures.count(), 1);
        QVERIFY(backend.requests.isEmpty());
        QVERIFY(QDir(outside.path()).isEmpty());
    }
#endif
};
QTEST_GUILESS_MAIN(JavaRuntimeTest)
#include "JavaRuntimeTest.moc"
