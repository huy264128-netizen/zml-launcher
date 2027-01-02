#include "JavaPackage_p.hpp"
#include "AppContext/JvmScanner.hpp"

#include <QCoreApplication>
#include <QDateTime>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QSysInfo>
#include <QUrl>
#include <QUuid>
#include <algorithm>

namespace zml::java {
namespace {
bool validHash(const QByteArray &hash) {
    return hash.size() == 64 && QByteArray::fromHex(hash).toHex() == hash;
}

QString releaseVersion(const QVersionNumber &version) {
    if (version.majorVersion() == 8) return QStringLiteral("1.8.0_%1").arg(version.microVersion());
    return QVersionNumber{version.majorVersion(), version.minorVersion(), version.microVersion(),
                          version.segmentAt(3)}.normalized().toString();
}

QJsonObject receipt(const QDir &home) {
    const QFileInfo file(home.filePath(receiptName));
    QFile input(file.filePath());
    if (!file.isFile() || file.isSymLink() || file.size() > 4096 || !input.open(QIODevice::ReadOnly))
        return {};
    return QJsonDocument::fromJson(input.read(4096)).object();
}

std::optional<Package> candidate(const QJsonObject &entry, const Target &target) {
    const auto binary = entry.value("binary").toObject();
    const auto version = entry.value("version").toObject();
    if (entry.value("vendor") != "eclipse" || version.value("major").toInt() != target.major ||
        binary.value("os") != target.os || binary.value("architecture") != target.arch ||
        binary.value("image_type") != "jre" || binary.value("jvm_impl") != "hotspot" ||
        binary.value("heap_size") != "normal" || binary.value("project") != "jdk")
        return {};

    const int minor = version.value("minor").toInt(-1);
    const int security = version.value("security").toInt(-1);
    const int patch = version.contains("patch") ? version.value("patch").toInt(-1) : 0;
    const int build = version.value("build").toInt(-1);
    for (const auto n : {minor, security, patch, build})
        if (n < 0 || n > 999999) return {};
    if (target.major == 8 && (minor || patch)) return {};
    const QVersionNumber number{target.major, minor, security, patch, build};
    const auto javaVersion = releaseVersion(number);
    const auto tag = entry.value("release_name").toString();
    const auto expectedTag = target.major == 8 ? QStringLiteral("jdk8u%1-b%2").arg(security).arg(build, 2, 10, QChar('0'))
        : QStringLiteral("jdk-%1+%2").arg(javaVersion).arg(build);
    if (tag != expectedTag) return {};

    const auto archive = binary.value("package").toObject();
    const auto name = archive.value("name").toString();
    const auto extension = target.os == "windows" ? QStringLiteral(".zip") : QStringLiteral(".tar.gz");
    const auto prefix = QStringLiteral("OpenJDK%1U-jre_%2_%3_hotspot_").arg(target.major).arg(target.arch, target.os);
    const auto packageVersion = target.major == 8 ? expectedTag.mid(3).remove('-')
        : javaVersion + '_' + QString::number(build);
    if (name != prefix + packageVersion + extension) return {};
    // 不使用清单中的任意地址，也不把远端文件名当作本地相对路径。
    const auto link = archive.value("link").toString();
    const auto base = QStringLiteral("https://github.com/adoptium/temurin%1-binaries/releases/download/").arg(target.major);
    if (link != base + QString::fromLatin1(QUrl::toPercentEncoding(tag)) + '/' + name &&
        link != base + tag + '/' + name)
        return {};
    const auto sha = archive.value("checksum").toString().toLatin1().toLower();
    const auto size = archive.value("size").toInteger(-1);
    if (!validHash(sha) || size < 1 || size > packageLimit) return {};
    return Package{target, link, javaVersion, number, sha, size};
}
} // namespace

QString Target::key() const {
    return QStringLiteral("temurin-%1-%2-%3").arg(os, arch).arg(major);
}

QString Target::manifestUrl() const {
    return QStringLiteral("https://api.adoptium.net/v3/assets/latest/%1/hotspot?"
                          "architecture=%2&image_type=jre&os=%3&vendor=eclipse").arg(major).arg(arch, os);
}

Result<Target> targetFor(int minimum, QString os, const QString &arch) {
    os = os.toLower();
    if (os == "winnt") os = QStringLiteral("windows");
    const auto native = JvmScanner::canonicalArch(arch);
    if ((os != "linux" && os != "alpine-linux" && os != "windows") ||
        (native != "x86_64" && native != "aarch64"))
        return std::unexpected(QCoreApplication::translate("JavaRuntime", "暂不提供 %1 / %2 的自动安装，请手动添加匹配的 Java。").arg(os, arch));
    if (minimum < 0 || minimum > 99)
        return std::unexpected(QCoreApplication::translate("JavaRuntime", "Java 主版本号无效。"));
    if (os == "windows" && native == "aarch64") minimum = std::max(minimum, 21);
    for (const int lts : {8, 11, 17, 21, 25}) {
        if (minimum <= lts) { minimum = lts; break; }
    }
    return Target{os, native == "x86_64" ? QStringLiteral("x64") : native, minimum};
}

Result<Target> targetFor(const AppContext &context, int minimum) {
    const auto os = context.osType == "linux" && QSysInfo::productType() == "alpine"
        ? QStringLiteral("alpine-linux") : context.osType;
    return targetFor(minimum, os, context.cpuArch);
}

Result<Target> targetFor(const AppContext &context, const JavaRequirement &requirement) {
    if (!requirement.exact()) return targetFor(context, requirement.first());
    for (int major : requirement.allowedMajors) {
        const auto candidate = targetFor(context, major);
        // 常规最低版本会向上取整到 LTS 或平台下限。精确集合禁止安装集合外的版本。
        if (candidate && candidate->major == major) return candidate;
    }
    return std::unexpected(QCoreApplication::translate("JavaRuntime",
        "当前平台无法自动安装所需的 Java %1，请在「设置 → Java 运行时」手动添加。").arg(requirement.label()));
}

QDir runtimeRoot(const AppContext &context) {
    return QDir(context.launcherProfileDir.absoluteFilePath("runtimes"));
}

bool updateDue(const AppContext &context, const jvmInfo &runtime) {
    if (!context.settings.autoUpdateJava || (!context.settings.preferredJava.isEmpty() &&
        QDir(context.settings.preferredJava).canonicalPath() == runtime.path.canonicalPath()))
        return false;
    const auto target = targetFor(context, JvmScanner::parseMajorVersion(runtime.version));
    const auto root = runtimeRoot(context);
    const QFileInfo path(runtime.path.absolutePath());
    if (!target || !path.fileName().startsWith(target->key() + '-') || path.isSymLink() || path.isJunction() ||
        path.dir().canonicalPath() != root.canonicalPath())
        return false;
    const auto marker = receipt(runtime.path);
    if (marker.value("target") != target->key() || !validHash(marker.value("sha256").toString().toLatin1()))
        return false;
    const auto last = marker.value("checked").toInteger();
    const auto now = QDateTime::currentSecsSinceEpoch();
    return last <= 0 || now < last || now - last >= 24 * 60 * 60;
}

bool verifyInstalled(const QDir &home, const Target &target, const std::atomic_bool &cancelled) {
    const QFileInfo directory(home.absolutePath());
    if (cancelled || directory.isSymLink() || directory.isJunction() ||
        !directory.fileName().startsWith(target.key() + '-'))
        return false;
    const auto marker = receipt(home);
    const auto number = marker.value("version").toString();
    const auto version = QVersionNumber::fromString(number);
    const auto expected = marker.value("treeHash").toString().toLatin1();
    if (marker.value("target") != target.key() || !validHash(marker.value("sha256").toString().toLatin1()) ||
        version.segmentCount() != 5 || version.toString() != number || version.majorVersion() != target.major ||
        !validHash(expected))
        return false;
    const auto digest = verifyHome(home, target, releaseVersion(version), cancelled);
    return digest && *digest == expected;
}

Result<Package> parseManifest(const QByteArray &json, const Target &target) {
    if (json.isEmpty() || json.size() > manifestLimit)
        return std::unexpected(QCoreApplication::translate("JavaRuntime", "Java 清单为空或超过 1 MiB。"));
    const auto doc = QJsonDocument::fromJson(json);
    if (!doc.isArray())
        return std::unexpected(QCoreApplication::translate("JavaRuntime", "Java 清单不是有效的 JSON 数组。"));
    std::optional<Package> best;
    const auto list = doc.array();
    for (const auto &item : list) {
        auto package = candidate(item.toObject(), target);
        if (package && (!best || package->version > best->version)) best = std::move(package);
    }
    if (!best)
        return std::unexpected(QCoreApplication::translate("JavaRuntime", "清单中没有符合 %1 / %2 的可信 Java %3 安装包，请检查网络或手动添加 Java。")
                               .arg(target.os, target.arch).arg(target.major));
    return *best;
}

Result<std::optional<Installation>> checkInstalled(const QDir &root, const Package &package,
                                                   const Cancellation &cancelled) {
    const auto entries = root.entryInfoList({package.target.key() + "-*"},
        QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks);
    std::optional<Installation> match;
    for (const auto &entry : entries) {
        if (*cancelled) return std::unexpected(QCoreApplication::translate("JavaRuntime", "Java 校验已取消。"));
        if (entry.isJunction() || entry.isSymLink()) continue;
        const QDir home(entry.absoluteFilePath());
        const auto previous = receipt(home);
        if (previous.value("target") != package.target.key()) continue;
        const auto previousVersion = QVersionNumber::fromString(previous.value("version").toString());
        if (previousVersion > package.version && JvmScanner::inspect(home))
            return std::unexpected(QCoreApplication::translate("JavaRuntime", "已有更高版本的托管 Java，已拒绝降级。"));
        if (match || previousVersion != package.version ||
            previous.value("sha256").toString().toLatin1() != package.sha256)
            continue;
        const auto expected = previous.value("treeHash").toString().toLatin1();
        if (!validHash(expected)) continue;
        const auto checked = verifyHome(home, package.target, package.javaVersion, *cancelled);
        if (checked && *checked == expected) match = Installation{home, expected, true};
    }
    return match;
}

Result<void> publish(const QDir &root, const Package &package, Installation &installation,
                     const Cancellation &cancelled) {
    const QJsonObject record{{"target", package.target.key()}, {"version", package.version.toString()},
        {"sha256", QString::fromLatin1(package.sha256)}, {"treeHash", QString::fromLatin1(installation.treeHash)},
        {"checked", QDateTime::currentSecsSinceEpoch()}};
    const auto bytes = QJsonDocument(record).toJson(QJsonDocument::Compact);
    QSaveFile marker(installation.home.filePath(receiptName));
    if (*cancelled || !marker.open(QIODevice::WriteOnly) || marker.write(bytes) != bytes.size() || !marker.commit())
        return std::unexpected(QCoreApplication::translate("JavaRuntime", "无法保存 Java 安装记录。"));
    if (!installation.reused) {
        // 同一文件系统内只做目录重命名，不替换可能仍在使用或被手动指定的旧安装。
        const auto name = package.target.key() + '-' + package.version.toString() + '-' +
                          QUuid::createUuid().toString(QUuid::Id128).left(12);
        const auto destination = root.filePath(name);
        if (*cancelled || !QDir().rename(installation.home.absolutePath(), destination))
            return std::unexpected(QCoreApplication::translate("JavaRuntime", "无法将 Java 安装到目标文件夹，请检查写入权限。"));
        installation.home = QDir(destination);
    }
    return {};
}
} // namespace zml::java
