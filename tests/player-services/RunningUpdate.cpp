#include "ReleasePackage_p.hpp"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QTemporaryDir>
#include <cstdio>

namespace {
#ifdef Q_OS_WIN
constexpr auto program = "zml.exe";
constexpr auto fixture = "update_fixture.exe";
#else
constexpr auto program = "zml";
constexpr auto fixture = "update_fixture";
#endif

QByteArray read(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

// 对构建目录内的实际 ZIP 做只读兼容性检查，不执行包中程序。
int verifyPackage(const QDir &build) {
    zml::updates::Release release;
    release.fileName = LauncherUpdater::packageName();
    release.version = QString::fromLatin1(read(build.filePath("zml-version.txt")).trimmed());
    QFile file(build.filePath(release.fileName));
    QCryptographicHash sum(QCryptographicHash::Sha256);
    if (release.version.isEmpty() || !file.open(QIODevice::ReadOnly) || !sum.addData(&file)) return 9;
    release.size = file.size();
    release.sha256 = sum.result();
    file.close();
    const auto result = zml::updates::prepare(release, file.fileName(), QCoreApplication::applicationFilePath());
    if (!result) {
        std::fprintf(stderr, "%s\n", result.error().toUtf8().constData());
        return 10;
    }
    if (result->executable != read(build.filePath(program))) return 11;
    std::puts("Local package accepted and extracted program matches the build.");
    return 0;
}

// 只在本测试自己的临时副本中验证真实运行文件的锁定、备份和替换。
int replaceCopy() {
    const auto target = QCoreApplication::applicationFilePath();
    const QDir directory = QFileInfo(target).dir();
    if (QFileInfo(target).fileName() != program || !directory.dirName().startsWith("zml-running-") ||
        QFileInfo(directory.absolutePath()).dir() != QDir::temp()) return 2;
    const auto before = read(target);
    const auto after = read(directory.filePath(fixture));
    if (before.isEmpty() || after.isEmpty()) return 3;
    const auto result = zml::updates::install(target, {after, QCryptographicHash::hash(before, QCryptographicHash::Sha256)});
    if (!result) {
        std::fprintf(stderr, "%s\n", result.error().toUtf8().constData());
        return 4;
    }
    if (read(*result) != before || read(target) != after) return 5;
    return 0;
}
}

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    if (app.arguments().size() == 3 && app.arguments().at(1) == "--verify-package")
        return verifyPackage(QDir(app.arguments().at(2)));
    if (app.arguments().size() == 2 && app.arguments().at(1) == "--replace-test-copy") return replaceCopy();
    if (app.arguments().size() != 1) return 1;
    QTemporaryDir temp(QDir::temp().filePath("zml-running-XXXXXX"));
    const auto target = temp.filePath(program);
    if (!temp.isValid() || !QFile::copy(app.applicationFilePath(), target) ||
        !QFile::setPermissions(target, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner) ||
        !QFile::copy(QDir(app.applicationDirPath()).filePath(fixture), temp.filePath(fixture))) return 6;
    QProcess test;
    test.setProcessChannelMode(QProcess::ForwardedErrorChannel);
    test.start(target, {"--replace-test-copy"});
    if (!test.waitForFinished(20000) || test.exitStatus() != QProcess::NormalExit || test.exitCode() != 0) {
        std::fprintf(stderr, "Running replacement failed (%d): %s\n", test.exitCode(), qPrintable(test.errorString()));
        return test.exitCode() ? test.exitCode() : 7;
    }
    test.start(target);
    if (!test.waitForFinished(10000) || test.exitStatus() != QProcess::NormalExit || test.exitCode() != 0 ||
        test.readAllStandardOutput().trimmed() != "ZML update fixture 1.3.0") return 8;
    std::puts("Running copy replaced, original backup verified and new program launched.");
    return 0;
}
