#include "LegacyLoaders_p.hpp"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QRegularExpression>

namespace LegacyLoaders {
namespace {
const auto liteTweaker = QStringLiteral("com.mumfrey.liteloader.launch.LiteLoaderTweaker");
const auto riftTweaker = QStringLiteral("org.dimdev.riftloader.launch.RiftLoaderClientTweaker");
const auto earlyRiftTweaker = QStringLiteral("org.dimdev.riftloader.launch.RiftLoaderTweaker");

Result<QString> digest(const QString &path, QCryptographicHash::Algorithm algorithm) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() <= 0 || file.size() > 256 * 1024 * 1024 ||
        QFileInfo(path).isSymLink())
        return std::unexpected(QCoreApplication::translate("InstallVersion", "无法读取加载器文件或文件过大。"));
    QCryptographicHash hash(algorithm);
    if (!hash.addData(&file)) return std::unexpected(file.errorString());
    return QString::fromLatin1(hash.result().toHex());
}

Result<QJsonObject> artifact(const QString &coordinate, const QString &path, const QUrl &url) {
    auto relative = ForgeInstall::artifactPath(coordinate);
    if (!relative) return std::unexpected(relative.error());
    auto sha1 = digest(path, QCryptographicHash::Sha1);
    if (!sha1) return std::unexpected(sha1.error());
    QJsonObject download{{"path", *relative}, {"url", url.toString()}, {"sha1", *sha1}, {"size", QFileInfo(path).size()}};
    return QJsonObject{{"name", coordinate}, {"downloads", QJsonObject{{"artifact", download}}}};
}

Result<Package> launchWrapper(const QString &coordinate, const QString &path, const QUrl &url,
                              const QString &tweaker, QJsonArray libraries) {
    const auto entry = ForgeInstall::zipEntry(path, QString(tweaker).replace('.', '/') + ".class");
    if (!entry || entry->isEmpty()) return std::unexpected(QCoreApplication::translate("InstallVersion", "加载器缺少客户端 Tweaker。"));
    auto jar = artifact(coordinate, path, url);
    if (!jar) return std::unexpected(jar.error());
    libraries.prepend(*jar);
    Package result;
    result.legacyArtifact = coordinate;
    result.legacyFile = path;
    result.launch = {{"id", coordinate.section(':', 1, 1) + '-' + coordinate.section(':', 2, 2)},
                     {"mainClass", "net.minecraft.launchwrapper.Launch"},
                     {"arguments", QJsonObject{{"game", QJsonArray{"--tweakClass", tweaker}}}},
                     {"libraries", libraries}};
    return result;
}

// 只使用各加载器声明的已知依赖坐标，旧版清单中的 HTTP 仓库统一改用 HTTPS。
Result<QJsonArray> dependencies(const QJsonArray &libraries, bool rift) {
    QJsonArray result;
    bool wrapper = false;
    for (const auto &entry : libraries) {
        const auto name = entry.toObject()["name"].toString();
        const auto module = name.section(':', 0, 1);
        if (rift && (module == "org.dimdev:rift" || module == "com.github.Chocohead:Rift")) continue;
        if (!ForgeInstall::artifactPath(name)) return std::unexpected(QCoreApplication::translate("InstallVersion", "无效的加载器依赖坐标。"));
        QJsonObject library{{"name", name}};
        if (module == "net.minecraft:launchwrapper") {
            wrapper = true;
        } else if (module.startsWith("org.ow2.asm:") || module == "net.sf.jopt-simple:jopt-simple") {
            library.insert("url", "https://repo.maven.apache.org/maven2/");
        } else if (rift && module == "org.dimdev:mixin") {
            library.insert("url", "https://www.dimdev.org/maven/");
        } else {
            return std::unexpected(QCoreApplication::translate("InstallVersion", "无法识别加载器依赖 %1。").arg(name));
        }
        result.append(library);
    }
    if (!wrapper) return std::unexpected(QCoreApplication::translate("InstallVersion", "清单缺少 LaunchWrapper。"));
    return result;
}
}

Result<QPair<QJsonObject, QUrl>> findLiteBuild(const QJsonObject &manifest, const QString &minecraft, const QString &id) {
    const auto game = manifest["versions"].toObject()[minecraft].toObject();
    for (const auto *stream : {"artefacts", "snapshots"}) {
        const auto builds = game[stream].toObject()["com.mumfrey:liteloader"].toObject();
        for (const auto &entry : builds) {
            const auto build = entry.toObject();
            if (build["version"] != id) continue;
            static const QRegularExpression md5(QStringLiteral("^[a-fA-F0-9]{32}$"));
            if (build["tweakClass"] != liteTweaker || !build["libraries"].isArray() ||
                !md5.match(build["md5"].toString()).hasMatch())
                return std::unexpected(QCoreApplication::translate("InstallVersion", "LiteLoader 构建元数据不完整。"));
            // 旧版 Ivy 发布用游戏版本作路径，最新文件是该版本的别名。必须按所选构建的摘要核对。
            const auto key = game["repo"].toObject()["type"] == "ivy" ? minecraft : id;
            const auto path = "https://bmclapi2.bangbang93.com/maven/com/mumfrey/liteloader/" +
                              key + "/liteloader-" + key + ".jar";
            return qMakePair(build, QUrl(path));
        }
    }
    return std::unexpected(QCoreApplication::translate("InstallVersion", "LiteLoader 清单中没有所选构建。"));
}

Result<Package> litePackage(const QString &path, const QString &id, const QUrl &url, const QJsonObject &build) {
    // 上游旧清单只提供 MD5，成功后另将实际 SHA-1 和大小写入版本下载描述。
    const auto md5 = digest(path, QCryptographicHash::Md5);
    if (!md5 || *md5 != build["md5"].toString().toLower())
        return std::unexpected(QCoreApplication::translate("InstallVersion", "LiteLoader 文件与清单中的 MD5 不符，镜像可能已不提供该历史构建。"));
    const auto libraries = dependencies(build["libraries"].toArray(), false);
    if (!libraries) return std::unexpected(libraries.error());
    return launchWrapper("com.mumfrey:liteloader:" + id, path, url, liteTweaker, *libraries);
}

Result<Package> riftPackage(const QString &path, const QString &minecraft, const QString &id, const QUrl &url) {
    const auto bytes = ForgeInstall::zipEntry(path, "profile.json");
    if (!bytes) return std::unexpected(bytes.error());
    const auto profile = QJsonDocument::fromJson(*bytes).object();
    const auto args = profile["arguments"].toObject()["game"].toArray();
    const auto tweaker = args.at(1).toString();
    if (profile["inheritsFrom"] != minecraft || profile["id"] != minecraft + "-rift-" + id ||
        profile["mainClass"] != "net.minecraft.launchwrapper.Launch" ||
        (tweaker != riftTweaker && tweaker != earlyRiftTweaker) ||
        args != QJsonArray{"--tweakClass", tweaker})
        return std::unexpected(QCoreApplication::translate("InstallVersion", "Rift 安装包与所选游戏版本或加载器不匹配。"));
    const auto libraries = dependencies(profile["libraries"].toArray(), true);
    if (!libraries) return std::unexpected(libraries.error());
    // 使用本次下载的 GitHub 发布包，避免再次请求清单中的可变快照。
    return launchWrapper("org.dimdev:rift:" + id, path, url, tweaker, *libraries);
}

Result<Package> optifinePackage(const QString &installer, const QString &workspace, const QString &minecraft,
                                const QString &id, const QString &java, const QString &client,
                                const ForgeInstall::Cancel &cancelled) {
    if (java.isEmpty()) return std::unexpected(QCoreApplication::translate("InstallVersion", "OptiFine 补丁程序需要兼容的 Java。"));
    const QDir stage(workspace);
    const auto archive = stage.filePath("optifine-installer.jar");
    const auto vanilla = stage.filePath("client.jar");
    const auto output = stage.filePath("optifine.jar");
    if (!QFileInfo(installer).isAbsolute() || !QFileInfo(installer).isFile() || QFileInfo(installer).size() > 128 * 1024 * 1024 ||
        !stage.mkpath(".") || !QFile::copy(installer, archive) || !QFile::copy(client, vanilla))
        return std::unexpected(QCoreApplication::translate("InstallVersion", "无法暂存 OptiFine 安装包或客户端。"));
    const auto key = (QStringLiteral("OptiFine_") + minecraft + '_' + id).toUtf8();
    // Java 常量池的 UTF-8 项带有双字节长度，避免把 I6_pre1 当作 I6。
    const QByteArray constant = QByteArray(1, char(1)) + char(key.size() >> 8) + char(key.size()) + key;
    bool matches = false;
    for (const auto *entry : {"notch/net/optifine/Config.class", "net/optifine/Config.class", "Config.class"}) {
        const auto config = ForgeInstall::zipEntry(archive, entry);
        if (config && config->contains(constant)) { matches = true; break; }
    }
    if (!matches || !ForgeInstall::zipEntry(archive, "optifine/Patcher.class"))
        return std::unexpected(QCoreApplication::translate("InstallVersion", "请选择包含补丁程序的 %1 安装包。").arg(QString::fromUtf8(key)));
    QJsonArray libraries;
    const auto wrapper = ForgeInstall::zipEntry(archive, "launchwrapper-of.txt");
    if (wrapper) {
        const auto version = QString::fromLatin1(*wrapper).trimmed();
        static const QRegularExpression valid(QStringLiteral("^[0-9]+(?:[.][0-9]+)*$"));
        if (!valid.match(version).hasMatch()) return std::unexpected(QCoreApplication::translate("InstallVersion", "无效的 LaunchWrapper 版本。"));
        const auto data = ForgeInstall::zipEntry(archive, "launchwrapper-of-" + version + ".jar");
        if (!data) return std::unexpected(data.error());
        const auto coordinate = "optifine:launchwrapper-of:" + version;
        const auto relative = ForgeInstall::artifactPath(coordinate);
        if (!relative) return std::unexpected(relative.error());
        const auto path = stage.filePath("maven/" + *relative);
        QFile file(path);
        if (!stage.mkpath(QFileInfo(path).absolutePath()) || !file.open(QIODevice::WriteOnly) ||
            file.write(*data) != data->size()) return std::unexpected(QCoreApplication::translate("InstallVersion", "无法暂存 LaunchWrapper。"));
        file.close();
        auto dependency = artifact(coordinate, path, {});
        if (!dependency) return std::unexpected(dependency.error());
        libraries.append(*dependency);
    } else {
        libraries.append(QJsonObject{{"name", "net.minecraft:launchwrapper:1.12"}});
    }
    if (*cancelled) return std::unexpected(QCoreApplication::translate("InstallVersion", "已取消安装。"));
    QProcess patcher;
    patcher.setWorkingDirectory(workspace);
    patcher.setStandardOutputFile(QProcess::nullDevice());
    patcher.setStandardErrorFile(QProcess::nullDevice());
    patcher.start(java, {"-cp", archive, "optifine.Patcher", vanilla, archive, output});
    if (!patcher.waitForStarted(10000)) return std::unexpected(QCoreApplication::translate("InstallVersion", "无法启动 OptiFine 补丁程序。"));
    QElapsedTimer elapsed;
    elapsed.start();
    while (patcher.state() != QProcess::NotRunning && !patcher.waitForFinished(100)) {
        if (*cancelled || elapsed.elapsed() > 180000) {
            patcher.kill();
            patcher.waitForFinished(5000);
            return std::unexpected(QCoreApplication::translate("InstallVersion", "OptiFine 补丁处理已取消或超时。"));
        }
    }
    if (patcher.exitStatus() != QProcess::NormalExit || patcher.exitCode() != 0 ||
        !QFileInfo(output).isFile() || QFileInfo(output).isSymLink())
        return std::unexpected(QCoreApplication::translate("InstallVersion", "OptiFine 补丁处理失败。请核对安装包、原版文件和 Java。"));
    auto package = launchWrapper("optifine:OptiFine:" + minecraft + '_' + id, output, {},
                                 "optifine.OptiFineTweaker", libraries);
    if (package) package->extracted = workspace;
    return package;
}
}
