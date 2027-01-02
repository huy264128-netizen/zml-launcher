#include "ForgeInstaller_p.hpp"
#include <QCoreApplication>
#include "AppContext/AppContext.hpp"
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <algorithm>
#include <archive.h>
#include <archive_entry.h>

namespace ForgeInstall {
namespace {
int openArchive(struct archive *archive, const QString &path) {
#ifdef Q_OS_WIN
    return archive_read_open_filename_w(archive, path.toStdWString().c_str(), 65536);
#else
    return archive_read_open_filename(archive, QFile::encodeName(path).constData(), 65536);
#endif
}
bool relative(const QString &path) {
    if (path.isEmpty() || QDir::isAbsolutePath(path) || path.contains('\\') || path.contains(':') || path.contains(QChar::Null)) return false;
    for (const auto &part : path.split('/')) if (part.isEmpty() || part == "." || part == "..") return false;
    return true;
}
Result<QByteArray> read(const QString &path, qint64 limit = 16 * 1024 * 1024) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > limit)
        return std::unexpected(QCoreApplication::translate("InstallVersion", "无法读取加载器文件：%1").arg(path));
    return file.readAll();
}
}
Result<QByteArray> zipEntry(const QString &path, const QString &entryName) {
    auto *archive = archive_read_new();
    archive_read_support_format_zip(archive);
    if (openArchive(archive, path) != ARCHIVE_OK) {
        archive_read_free(archive);
        return std::unexpected(QCoreApplication::translate("InstallVersion", "无法打开 JAR 文件：%1").arg(path));
    }
    Result<QByteArray> result = std::unexpected(QCoreApplication::translate("InstallVersion", "JAR 中缺少以下文件，或文件无效或过大：%1").arg(entryName));
    archive_entry *entry = nullptr;
    while (archive_read_next_header(archive, &entry) == ARCHIVE_OK) {
        if (QString::fromUtf8(archive_entry_pathname(entry)) != entryName) continue;
        if (archive_entry_filetype(entry) != AE_IFREG || archive_entry_hardlink(entry) || archive_entry_symlink(entry)) break;
        QByteArray bytes;
        char buffer[16384];
        la_ssize_t count;
        while ((count = archive_read_data(archive, buffer, sizeof(buffer))) > 0 && bytes.size() <= 1024 * 1024)
            bytes.append(buffer, count);
        if (count == 0 && bytes.size() <= 1024 * 1024) result = bytes;
        break;
    }
    archive_read_free(archive);
    return result;
}
namespace {
bool clientProcessor(const QJsonObject &processor) {
    return !processor.contains("sides") || processor["sides"].toArray().contains("client");
}
Result<QString> resolveValue(QString value, const ProcessorContext &context, QSet<QString> stack) {
    if (value.startsWith('[') && value.endsWith(']')) {
        auto artifact = artifactPath(value.mid(1, value.size() - 2));
        if (!artifact) return std::unexpected(artifact.error());
        return context.root.filePath("libraries/" + *artifact);
    }
    if (value.startsWith('\'') && value.endsWith('\'') && value.size() >= 2) return value.mid(1, value.size() - 2);
    if (value.startsWith('/')) {
        const auto path = value.mid(1);
        if (!relative(path)) return std::unexpected(QCoreApplication::translate("InstallVersion", "加载器安装包中的数据路径无效：%1").arg(value));
        const auto full = QDir(context.extracted).filePath(path);
        if (!QFileInfo(full).isFile()) return std::unexpected(QCoreApplication::translate("InstallVersion", "加载器安装包缺少所需的数据：%1").arg(value));
        return full;
    }
    static const QRegularExpression token(QStringLiteral(R"(\{([A-Za-z0-9_]+)\})"));
    auto matches = token.globalMatch(value);
    QString output;
    qsizetype position = 0;
    while (matches.hasNext()) {
        const auto match = matches.next();
        const auto key = match.captured(1);
        QString replacement;
        if (key == "SIDE") replacement = "client";
        else if (key == "ROOT") replacement = context.root.absolutePath();
        else if (key == "LIBRARY_DIR") replacement = context.root.filePath("libraries");
        else if (key == "INSTALLER") replacement = context.installer;
        else if (key == "MINECRAFT_JAR") replacement = context.minecraftJar;
        else if (key == "MINECRAFT_VERSION") replacement = context.minecraftVersion;
        else {
            const auto data = context.profile["data"].toObject().value(key).toObject().value("client");
            if (!data.isString() || stack.contains(key) || stack.size() > 64)
                return std::unexpected(QCoreApplication::translate("InstallVersion", "安装步骤中的变量无法识别或存在循环引用：%1").arg(key));
            auto nested = stack;
            nested.insert(key);
            auto resolved = resolveValue(data.toString(), context, nested);
            if (!resolved) return resolved;
            replacement = *resolved;
        }
        output += value.mid(position, match.capturedStart() - position) + replacement;
        position = match.capturedEnd();
    }
    output += value.mid(position);
    return output;
}
Result<QString> sha1(const QString &path, const Cancel &cancelled) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() == 0 || QFileInfo(path).isSymLink())
        return std::unexpected(QCoreApplication::translate("InstallVersion", "找不到安装步骤生成的有效文件：%1").arg(path));
    QCryptographicHash hash(QCryptographicHash::Sha1);
    while (!file.atEnd()) {
        if (*cancelled) return std::unexpected(QCoreApplication::translate("InstallVersion", "已取消加载器安装。"));
        hash.addData(file.read(1024 * 1024));
        if (file.error() != QFileDevice::NoError) return std::unexpected(file.errorString());
    }
    return QString::fromLatin1(hash.result().toHex());
}
Result<void> outputPath(const QDir &root, const QString &path) {
    const auto rel = root.relativeFilePath(path);
    if (!relative(rel)) return std::unexpected(QCoreApplication::translate("InstallVersion", "安装程序尝试写入临时目录以外的位置：%1").arg(path));
    QDir current(root);
    for (const auto &part : rel.split('/')) {
        const auto full = current.filePath(part);
        if (QFileInfo(full).isSymLink() || QFileInfo(full).isJunction())
            return std::unexpected(QCoreApplication::translate("InstallVersion", "安装程序的输出路径中包含链接：%1").arg(path));
        current = QDir(full);
    }
    return {};
}
}

Result<QString> artifactPath(const QString &coordinate) {
    const auto bits = coordinate.split('@');
    if (bits.size() > 2) return std::unexpected(QCoreApplication::translate("InstallVersion", "安装包中的 Maven 依赖名称或版本无效：%1").arg(coordinate));
    const auto parts = bits.first().split(':');
    if (parts.size() < 3 || parts.size() > 4) return std::unexpected(QCoreApplication::translate("InstallVersion", "安装包中的 Maven 依赖名称或版本无效：%1").arg(coordinate));
    for (const auto &part : parts)
        if (part.isEmpty() || part.contains('/') || part.contains('\\') || part.contains(QChar::Null) || part == "." || part == "..")
            return std::unexpected(QCoreApplication::translate("InstallVersion", "安装包中的 Maven 依赖名称或版本无效：%1").arg(coordinate));
    auto group = parts[0];
    group.replace('.', '/');
    const auto extension = bits.size() == 2 ? bits[1] : QStringLiteral("jar");
    const auto path = group + '/' + parts[1] + '/' + parts[2] + '/' + parts[1] + '-' + parts[2] +
        (parts.size() == 4 ? '-' + parts[3] : QString{}) + '.' + extension;
    if (!relative(path)) return std::unexpected(QCoreApplication::translate("InstallVersion", "安装包中的 Maven 依赖路径无效：%1").arg(coordinate));
    return path;
}

Result<Package> unpack(const QString &installer, const QString &destination, const QString &minecraftVersion,
                       bool neo, const Cancel &cancelled) {
    auto *archive = archive_read_new();
    archive_read_support_format_zip(archive);
    if (openArchive(archive, installer) != ARCHIVE_OK) {
        archive_read_free(archive);
        return std::unexpected(QCoreApplication::translate("InstallVersion", "无法打开加载器安装包。"));
    }
    Result<void> status;
    archive_entry *entry = nullptr;
    qint64 total = 0;
    int entries = 0;
    QSet<QString> seen;
    int result;
    while ((result = archive_read_next_header(archive, &entry)) == ARCHIVE_OK) {
        auto path = QString::fromUtf8(archive_entry_pathname(entry));
        if (path.endsWith('/')) path.chop(1);
        if (*cancelled || ++entries > 50000 || !relative(path) || archive_entry_symlink(entry) || archive_entry_hardlink(entry) ||
            (archive_entry_filetype(entry) != AE_IFREG && archive_entry_filetype(entry) != AE_IFDIR)) {
            status = std::unexpected(QCoreApplication::translate("InstallVersion", "加载器安装包包含不安全的内容，或解压已中断。")); break;
        }
        const auto full = QDir(destination).filePath(path);
        if (archive_entry_filetype(entry) == AE_IFDIR) {
            if (!QDir().mkpath(full)) { status = std::unexpected(QCoreApplication::translate("InstallVersion", "无法创建用于解压加载器的目录。")); break; }
            continue;
        }
        if (seen.contains(path) || !QDir().mkpath(QFileInfo(full).absolutePath())) {
            status = std::unexpected(QCoreApplication::translate("InstallVersion", "加载器安装包中的文件路径无效或重复。")); break;
        }
        seen.insert(path);
        QFile file(full);
        if (!file.open(QIODevice::WriteOnly)) { status = std::unexpected(file.errorString()); break; }
        char buffer[65536];
        la_ssize_t count;
        qint64 size = 0;
        while ((count = archive_read_data(archive, buffer, sizeof(buffer))) > 0) {
            total += count; size += count;
            if (*cancelled || total > 1024LL * 1024 * 1024 || size > 256LL * 1024 * 1024 || file.write(buffer, count) != count) {
                status = std::unexpected(QCoreApplication::translate("InstallVersion", "加载器安装包过大或解压失败。")); break;
            }
        }
        if (!status) break;
        if (count < 0) { status = std::unexpected(QCoreApplication::translate("InstallVersion", "加载器安装包已损坏。")); break; }
    }
    if (status && result != ARCHIVE_EOF) status = std::unexpected(QCoreApplication::translate("InstallVersion", "加载器安装包的目录结构已损坏。"));
    archive_read_free(archive);
    if (!status) return std::unexpected(status.error());
    const auto bytes = read(QDir(destination).filePath("install_profile.json"));
    if (!bytes) return std::unexpected(bytes.error());
    Package package;
    package.profile = QJsonDocument::fromJson(*bytes).object();
    package.extracted = destination;
    if (package.profile.contains("versionInfo")) {
        if (neo) return std::unexpected(QCoreApplication::translate("InstallVersion", "暂不支持这种旧版 NeoForge 安装包。"));
        package.launch = package.profile["versionInfo"].toObject();
        const auto install = package.profile["install"].toObject();
        if (install["minecraft"].toString() != minecraftVersion)
            return std::unexpected(QCoreApplication::translate("InstallVersion", "此 Forge 安装包与所选 Minecraft 版本不匹配。"));
        package.legacyArtifact = install["path"].toString();
        const auto path = install["filePath"].toString();
        if (!artifactPath(package.legacyArtifact) || !relative(path))
            return std::unexpected(QCoreApplication::translate("InstallVersion", "旧版 Forge 的通用安装文件无效。"));
        package.legacyFile = QDir(destination).filePath(path);
    } else {
        if (package.profile["minecraft"].toString() != minecraftVersion || !package.profile["libraries"].isArray() ||
            (package.profile.contains("processors") && !package.profile["processors"].isArray()))
            return std::unexpected(QCoreApplication::translate("InstallVersion", "安装包与所选 Minecraft 版本不匹配，或安装配置无效。"));
        auto path = package.profile["json"].toString();
        if (path.startsWith('/')) path.remove(0, 1);
        if (!relative(path)) return std::unexpected(QCoreApplication::translate("InstallVersion", "加载器版本 JSON 文件路径无效。"));
        auto json = read(QDir(destination).filePath(path));
        if (!json) return std::unexpected(json.error());
        package.launch = QJsonDocument::fromJson(*json).object();
    }
    if (package.launch["id"].toString().isEmpty() || package.launch["mainClass"].toString().isEmpty())
        return std::unexpected(QCoreApplication::translate("InstallVersion", "加载器版本 JSON 文件格式无效。"));
    return package;
}

Result<QString> resolve(const QString &value, const ProcessorContext &context) { return resolveValue(value, context, {}); }

Result<QSet<QString>> generatedPaths(const ProcessorContext &context) {
    QSet<QString> result;
    for (const auto &entry : context.profile["data"].toObject()) {
        const auto value = entry.toObject()["client"].toString();
        if (value.startsWith('[') && value.endsWith(']')) {
            auto path = resolve(value, context);
            if (!path) return std::unexpected(path.error());
            result.insert(*path);
        }
    }
    for (const auto &entry : context.profile["processors"].toArray()) {
        if (!entry.isObject()) return std::unexpected(QCoreApplication::translate("InstallVersion", "加载器安装包中有无效的安装步骤。"));
        const auto processor = entry.toObject();
        if (!clientProcessor(processor)) continue;
        const auto outputs = processor["outputs"].toObject();
        for (auto it = outputs.begin(); it != outputs.end(); ++it) {
            auto path = resolve(it.key(), context);
            if (!path) return std::unexpected(path.error());
            if (auto safe = outputPath(context.root, *path); !safe) return std::unexpected(safe.error());
            result.insert(*path);
        }
    }
    return result;
}

Result<QList<VersionInstallFile>> mappingFiles(const ProcessorContext &context, const QJsonObject &downloads,
                                              const QDir &destinationRoot) {
    QList<VersionInstallFile> files;
    for (const auto &entry : context.profile["processors"].toArray()) {
        const auto processor = entry.toObject();
        if (!clientProcessor(processor)) continue;
        const auto args = processor["args"].toArray();
        if (!args.contains("DOWNLOAD_MOJMAPS")) continue;
        int output = -1;
        for (int i = 0; i + 1 < args.size(); ++i) if (args[i] == "--output") output = i + 1;
        if (output < 0) return std::unexpected(QCoreApplication::translate("InstallVersion", "安装包未指定版本映射文件的保存位置。"));
        const auto descriptor = downloads["client_mappings"].toObject();
        auto path = resolve(args[output].toString(), context);
        if (!path) return std::unexpected(path.error());
        const auto relative = context.root.relativeFilePath(*path);
        if (!relative.startsWith("libraries/") || !outputPath(context.root, *path))
            return std::unexpected(QCoreApplication::translate("InstallVersion", "版本映射文件只能保存到 libraries 目录中。"));
        VersionInstallFile file;
        file.path = destinationRoot.filePath(relative);
        file.url = QUrl(descriptor["url"].toString());
        file.sha1 = descriptor["sha1"].toString();
        file.size = descriptor["size"].toInteger(-1);
        if (file.url.isEmpty() || file.sha1.size() != 40)
            return std::unexpected(QCoreApplication::translate("InstallVersion", "原版版本文件未提供有效的客户端映射下载信息（client_mappings）。"));
        files.append(file);
    }
    return files;
}

Result<void> runProcessors(const ProcessorContext &context, const QString &java, const Cancel &cancelled) {
    for (const auto &entry : context.profile["processors"].toArray()) {
        if (*cancelled) return std::unexpected(QCoreApplication::translate("InstallVersion", "已取消加载器安装。"));
        const auto processor = entry.toObject();
        if (!clientProcessor(processor)) continue;
        const auto args = processor["args"].toArray();
        if (args.contains("DOWNLOAD_MOJMAPS")) continue; // 已经通过 DownloadManager 下载并校验。
        for (const auto &arg : args)
            if (!arg.isString() || arg.toString().startsWith("DOWNLOAD_"))
                return std::unexpected(QCoreApplication::translate("InstallVersion", "此加载器需要执行暂不支持的联网安装步骤。"));
        const auto outputs = processor["outputs"].toObject();
        QHash<QString, QString> expected;
        for (auto it = outputs.begin(); it != outputs.end(); ++it) {
            auto path = resolve(it.key(), context);
            auto hash = resolve(it.value().toString(), context);
            if (!path || !hash || !QRegularExpression("^[0-9a-fA-F]{40}$").match(hash ? *hash : QString{}).hasMatch())
                return std::unexpected(QCoreApplication::translate("InstallVersion", "安装包指定的输出文件或校验值无效。"));
            if (auto safe = outputPath(context.root, *path); !safe) return safe;
            expected.insert(*path, hash->toLower());
        }
        bool cached = !expected.isEmpty();
        for (auto it = expected.begin(); it != expected.end(); ++it) {
            auto hash = sha1(it.key(), cancelled);
            if (!hash || *hash != it.value()) cached = false;
        }
        if (cached) continue;
        auto jarPath = artifactPath(processor["jar"].toString());
        if (!jarPath) return std::unexpected(jarPath.error());
        const auto jar = context.root.filePath("libraries/" + *jarPath);
        const auto manifest = zipEntry(jar, "META-INF/MANIFEST.MF");
        if (!manifest) return std::unexpected(manifest.error());
        auto unfolded = *manifest;
        unfolded.replace("\r\n", "\n");
        unfolded.replace("\n ", "");
        const auto main = QRegularExpression("(?:^|\\n)Main-Class: ([^\\n\\r]+)").match(QString::fromUtf8(unfolded)).captured(1).trimmed();
        if (main.isEmpty()) return std::unexpected(QCoreApplication::translate("InstallVersion", "加载器安装程序缺少入口（Main-Class）：%1").arg(jar));
        QStringList classpath{jar};
        for (const auto &dep : processor["classpath"].toArray()) {
            auto path = artifactPath(dep.toString());
            if (!path) return std::unexpected(path.error());
            const auto full = context.root.filePath("libraries/" + *path);
            if (!QFileInfo(full).isFile()) return std::unexpected(QCoreApplication::translate("InstallVersion", "缺少加载器安装所需的依赖：%1").arg(full));
            classpath.append(full);
        }
        QStringList arguments{"-Xmx2G", "-Djava.awt.headless=true", "-Dfile.encoding=UTF-8", "-cp", classpath.join(QDir::listSeparator()), main};
        QStringList inferredOutputs;
        QString previous;
        for (const auto &arg : args) {
            auto value = resolve(arg.toString(), context);
            if (!value) return std::unexpected(value.error());
            if (previous == "--output" || previous == "--slim" || previous == "--extra") {
                if (auto safe = outputPath(context.root, *value); !safe) return safe;
                inferredOutputs.append(*value);
            }
            arguments.append(*value);
            previous = arg.toString();
        }
        QProcess process;
        process.setWorkingDirectory(context.root.absolutePath());
        process.setProcessChannelMode(QProcess::MergedChannels);
        process.start(java, arguments);
        if (!process.waitForStarted(10000)) return std::unexpected(QCoreApplication::translate("InstallVersion", "无法启动加载器安装程序：%1").arg(process.errorString()));
        QElapsedTimer timer;
        timer.start();
        QByteArray log;
        while (process.state() != QProcess::NotRunning && !process.waitForFinished(100)) {
            log += process.readAll();
            if (log.size() > 65536) log = log.right(65536);
            if (*cancelled || timer.elapsed() > 15 * 60 * 1000) {
                process.kill(); process.waitForFinished(5000);
                return std::unexpected(QCoreApplication::translate("InstallVersion", "加载器安装已取消或超时。"));
            }
        }
        log += process.readAll();
        if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0)
            return std::unexpected(QCoreApplication::translate("InstallVersion", "加载器安装步骤失败（%1）：%2\n%3").arg(process.exitCode()).arg(main, QString::fromUtf8(log.right(65536))));
        for (const auto &path : inferredOutputs) {
            const QFileInfo info(path);
            if (!info.exists() || info.isSymLink() || info.isJunction() || (info.isFile() && info.size() == 0))
                return std::unexpected(QCoreApplication::translate("InstallVersion", "安装程序未生成预期的文件：%1").arg(path));
        }
        for (auto it = expected.begin(); it != expected.end(); ++it) {
            const auto hash = sha1(it.key(), cancelled);
            if (!hash || *hash != it.value())
                return std::unexpected(QCoreApplication::translate(
                    "InstallVersion", "安装程序生成的文件未通过 SHA-1 校验：%1\n预期值：%2\n实际值：%3\n"
                                      "请检查所用 Java 的压缩库。使用 zlib-ng 时，生成的 ZIP 内容可能不同。")
                    .arg(it.key(), it.value(), hash ? *hash : QCoreApplication::translate("InstallVersion", "无法读取")));
        }
    }
    return {};
}

QString javaExecutable(const QString &configured, const AppContext &context, const JavaRequirement &requirement) {
    QStringList candidates;
    if (!configured.isEmpty()) candidates.append(configured);
    else {
        if (auto runtime = context.findCompatibleJvm(requirement))
            candidates.append(runtime->path.absolutePath());
        candidates.append(QStandardPaths::findExecutable("java"));
    }
    for (auto candidate : candidates) {
        if (candidate.isEmpty()) continue;
        if (QFileInfo(candidate).isDir()) candidate = QDir(candidate).filePath(
#ifdef Q_OS_WIN
            "bin/java.exe"
#else
            "bin/java"
#endif
        );
        QFileInfo executable(candidate);
        if (!executable.isFile() || !executable.isExecutable()) continue;
        QDir home(QFileInfo(executable.canonicalFilePath()).absolutePath()); home.cdUp();
        QFile release(home.filePath("release"));
        if (!release.open(QIODevice::ReadOnly)) continue;
        const auto text = QString::fromUtf8(release.readAll());
        const int major = QRegularExpression("JAVA_VERSION=\"(?:1\\.)?(\\d+)").match(text).captured(1).toInt();
        if (major >= requirement.first() && requirement.accepts(major)) return executable.absoluteFilePath();
    }
    return {};
}
}
