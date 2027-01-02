#include "VersionData_p.hpp"
#include <QCoreApplication>
#include "JvmArgManager/JvmArgParser.hpp"

#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>
#include <archive.h>
#include <archive_entry.h>
#include <array>
#include <stdexcept>

namespace {
QString canonicalArch(QString arch);
std::unexpected<VersionError> fail(VersionErrorCode code, const QString &path, const QString &message) {
    return std::unexpected(VersionError{code, path, message});
}

bool allowed(const QJsonObject &object, const LaunchPlatform &platform) {
    if (!object.contains("rules"))
        return true;
    bool result = false;
    for (const auto &entry : object["rules"].toArray()) {
        const auto rule = entry.toObject();
        const auto os = rule["os"].toObject();
        bool matches = !os.contains("name") || os["name"] == platform.osName;
        if (os.contains("arch"))
            matches &= canonicalArch(os["arch"].toString()) == canonicalArch(platform.arch);
        if (os.contains("version"))
            matches &= QRegularExpression(os["version"].toString()).match(platform.osVersion).hasMatch();
        const auto features = rule["features"].toObject();
        for (auto it = features.begin(); it != features.end(); ++it)
            matches &= platform.features.value(it.key(), false) == it.value().toBool();
        if (matches)
            result = rule["action"] == "allow";
    }
    return result;
}

QStringList selectArguments(const QJsonArray &array, const LaunchPlatform &platform) {
    QStringList result;
    for (const auto &entry : array) {
        if (entry.isString()) {
            result.append(entry.toString());
        } else if (const auto object = entry.toObject(); allowed(object, platform)) {
            const auto value = object["value"];
            if (value.isString())
                result.append(value.toString());
            else
                for (const auto &token : value.toArray())
                    result.append(token.toString());
        }
    }
    return result;
}

std::expected<void, VersionError> verifyFile(const QString &path, const QJsonObject &metadata, bool hashes) {
    const QFileInfo info(path);
    if (!info.isFile())
        return fail(VersionErrorCode::MissingFile, path, QCoreApplication::translate("GameInstance", "缺少启动所需的文件。"));
    if (metadata.contains("size") && info.size() != metadata["size"].toInteger(-1))
        return fail(VersionErrorCode::ChecksumMismatch, path, QCoreApplication::translate("GameInstance", "文件大小与版本记录不符。"));
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return fail(VersionErrorCode::Io, path, file.errorString());
    if (hashes && metadata.contains("sha1")) {
        QCryptographicHash hash(QCryptographicHash::Sha1);
        if (!hash.addData(&file))
            return fail(VersionErrorCode::Io, path, QCoreApplication::translate("GameInstance", "无法读取文件，未能完成 SHA-1 校验。"));
        if (hash.result().toHex() != metadata["sha1"].toString().toLatin1().toLower())
            return fail(VersionErrorCode::ChecksumMismatch, path, QCoreApplication::translate("GameInstance", "文件的 SHA-1 校验值与版本记录不符。"));
    }
    return {};
}

std::expected<QString, VersionError> relativeFile(const QDir &root, const QString &path) {
    if (!VersionDetail::safeRelativePath(path))
        return fail(VersionErrorCode::InvalidMetadata, path, QCoreApplication::translate("GameInstance", "版本信息中的文件路径无效，应为目录内的相对路径。"));
    return root.absoluteFilePath(path);
}

std::expected<QString, VersionError> libraryFile(const QDir &root, const QJsonObject &library,
                                               const QJsonObject &download, const QString &classifier = {}) {
    if (download.contains("path"))
        return relativeFile(root, download["path"].toString());
    const auto path = VersionDetail::mavenPath(library["name"].toString(), classifier);
    if (!path)
        return std::unexpected(path.error());
    return relativeFile(root, *path);
}

// 只在缺失时回退。命中后仍由启动和修复流程按原描述校验文件。
std::expected<QString, VersionError> resolveLibrary(const QDir &version, const QString &relative,
                                                   const QString &fallback) {
    auto candidate = version.absolutePath();
    const auto parts = ("libraries/" + relative).split('/');
    for (qsizetype i = 0; i < parts.size(); ++i) {
        candidate += '/' + parts[i];
        const QFileInfo entry(candidate);
        const bool last = i + 1 == parts.size();
        if (entry.isSymLink() || entry.isJunction() ||
            (entry.exists() && !(last ? entry.isFile() : entry.isDir())))
            return fail(VersionErrorCode::InvalidMetadata, candidate,
                        QCoreApplication::translate("GameInstance", "版本局部依赖路径包含链接或文件类型无效。"));
        if (!entry.exists()) return fallback;
    }
    return candidate;
}

QString canonicalArch(QString arch) {
    arch = arch.toLower();
    if (arch == "amd64" || arch == "x64") return QStringLiteral("x86_64");
    if (arch == "arm64") return QStringLiteral("aarch64");
    if (arch == "i386" || arch == "i486" || arch == "i586" || arch == "i686") return QStringLiteral("x86");
    return arch;
}

bool modernNative(const QString &coordinate, const LaunchPlatform &platform) {
    const auto classifier = coordinate.section('@', 0, 0).section(':', 3, 3);
    if (!classifier.startsWith("natives-"))
        return false;
    const auto arch = canonicalArch(platform.arch);
    if (classifier.endsWith("-arm64") || classifier.endsWith("-aarch64"))
        return arch == "aarch64";
    if (classifier.endsWith("-x86") || classifier.endsWith("-32"))
        return arch == "x86";
    if (classifier.endsWith("-arm32") || classifier.endsWith("-arm32hf"))
        return arch == "arm";
    if (classifier.endsWith("-x86_64") || classifier.endsWith("-x64") || classifier.endsWith("-64"))
        return arch == "x86_64";
    return classifier == "natives-" + platform.osName && arch == "x86_64";
}

std::expected<QString, VersionError> resolveJava(const LaunchContext &context, const JavaRequirement &required) {
    if (context.javaHome.isEmpty())
        return fail(VersionErrorCode::InvalidContext, {}, QCoreApplication::translate("GameInstance", "未找到可用的 Java。请在「设置 → Java 运行时」中添加或安装 Java。"));
    QFileInfo selected(context.javaHome);
    QString home;
    if (selected.isDir()) {
        home = selected.canonicalFilePath();
    } else if (selected.isFile()) {
        QDir bin = QFileInfo(selected.canonicalFilePath()).dir();
        if (bin.dirName().compare("bin", Qt::CaseInsensitive) == 0) {
            bin.cdUp();
            home = bin.absolutePath();
        }
    }
#ifdef Q_OS_WIN
    const QString executable = QStringLiteral("bin/java.exe");
#else
    const QString executable = QStringLiteral("bin/java");
#endif
    const QFileInfo java(QDir(home).filePath(executable));
    if (home.isEmpty() || !java.isFile() || !java.isExecutable())
        return fail(VersionErrorCode::InvalidContext, context.javaHome, QCoreApplication::translate("GameInstance", "找不到 Java 可执行文件，或没有执行权限。"));
    QFile release(QDir(home).filePath("release"));
    if (!release.open(QIODevice::ReadOnly))
        return fail(VersionErrorCode::InvalidContext, release.fileName(), QCoreApplication::translate("GameInstance", "无法读取 Java 安装目录中的 release 文件。"));
    const auto contents = QString::fromUtf8(release.read(64 * 1024));
    const auto version = QRegularExpression(QStringLiteral("(?:^|\\n)JAVA_VERSION=\"([^\"]+)\"")).match(contents);
    const auto major = QRegularExpression(QStringLiteral("^(?:1\\.)?(\\d+)")).match(version.captured(1)).captured(1).toInt();
    if (!required.accepts(major))
        return fail(VersionErrorCode::IncompatibleJava, home, QCoreApplication::translate("GameInstance",
            "选用的 Java 不满足此游戏版本的要求。请在「启动设置」中选择 Java %1。").arg(required.label()));
    const auto arch = QRegularExpression(QStringLiteral("(?:^|\\n)OS_ARCH=\"([^\"]+)\"")).match(contents);
    if (arch.hasMatch() && canonicalArch(arch.captured(1)) != canonicalArch(context.platform.arch))
        return fail(VersionErrorCode::IncompatibleJava, home, QCoreApplication::translate("GameInstance", "所选 Java 的处理器架构与当前运行平台不匹配。"));
    return home;
}

// 创建目标目录时逐级拒绝链接，不允许元数据指定的写路径经过符号链接。
std::expected<QDir, VersionError> makeDirectory(const QDir &root, const QString &relative) {
    if (!VersionDetail::safeRelativePath(relative))
        return fail(VersionErrorCode::InvalidMetadata, relative, QCoreApplication::translate("GameInstance", "输出目录路径无效。"));
    QDir current(root.absolutePath());
    if (!current.exists())
        return fail(VersionErrorCode::Io, current.path(), QCoreApplication::translate("GameInstance", "写入文件所需的上级目录不存在。"));
    for (const auto &part : relative.split('/', Qt::SkipEmptyParts)) {
        const auto path = current.absoluteFilePath(part);
        const QFileInfo info(path);
        if (info.isSymLink() || (info.exists() && !info.isDir()))
            return fail(VersionErrorCode::Io, path, QCoreApplication::translate("GameInstance", "输出路径中有链接或同名文件，无法创建目录。"));
        if (!current.mkpath(part))
            return fail(VersionErrorCode::Io, path, QCoreApplication::translate("GameInstance", "无法创建输出目录，请检查写入权限。"));
        current = QDir(path);
    }
    return current;
}

struct NativeArchive { QString path; QStringList exclude; };

std::expected<void, VersionError> extractNatives(const QList<NativeArchive> &archives, const QDir &target) {
    qint64 total = 0;
    qsizetype entries = 0;
    for (const auto &source : archives) {
        QFile file(source.path);
        if (!file.open(QIODevice::ReadOnly) || file.size() > 256 * 1024 * 1024)
            return fail(VersionErrorCode::NativeExtraction, source.path, QCoreApplication::translate("GameInstance", "无法读取本机依赖库压缩包，或文件超过 256 MiB。"));
        const auto bytes = file.readAll();
        if (file.error() != QFileDevice::NoError)
            return fail(VersionErrorCode::Io, source.path, file.errorString());
        const auto archiveError = [&] {
            return fail(VersionErrorCode::NativeExtraction, source.path, QCoreApplication::translate("GameInstance", "本机依赖库压缩包无效或无法读取。"));
        };
        std::unique_ptr<archive, decltype(&archive_read_free)> reader(archive_read_new(), &archive_read_free);
        archive_read_support_format_zip(reader.get());
        if (archive_read_open_memory(reader.get(), bytes.constData(), bytes.size()) != ARCHIVE_OK)
            return archiveError();
        archive_entry *entry = nullptr;
        int status;
        while ((status = archive_read_next_header(reader.get(), &entry)) == ARCHIVE_OK) {
            const char *name = archive_entry_pathname_utf8(entry);
            if (!name) name = archive_entry_pathname(entry);
            const auto path = QString::fromUtf8(name ? name : "");
            if (++entries > 100000 || !VersionDetail::safeRelativePath(path) ||
                archive_entry_symlink(entry) || archive_entry_hardlink(entry))
                return fail(VersionErrorCode::NativeExtraction, source.path, QCoreApplication::translate("GameInstance", "本机依赖库压缩包中有不安全的路径或链接，已停止解压。"));
            const auto type = archive_entry_filetype(entry);
            if (type != AE_IFREG && type != AE_IFDIR)
                return fail(VersionErrorCode::NativeExtraction, source.path, QCoreApplication::translate("GameInstance", "本机依赖库压缩包中有不支持的文件类型。"));
            bool excluded = path.startsWith("META-INF/");
            for (const auto &prefix : source.exclude)
                excluded |= path.startsWith(prefix);
            if (excluded) {
                if (archive_read_data_skip(reader.get()) != ARCHIVE_OK)
                    return archiveError();
                continue;
            }
            if (type == AE_IFDIR) {
                if (!target.mkpath(path))
                    return fail(VersionErrorCode::NativeExtraction, source.path, QCoreApplication::translate("GameInstance", "无法创建本机依赖库目录。"));
                continue;
            }
            const auto output = target.absoluteFilePath(path);
            if (!QDir().mkpath(QFileInfo(output).absolutePath()))
                return fail(VersionErrorCode::NativeExtraction, output, QCoreApplication::translate("GameInstance", "无法创建解压本机依赖库所需的目录。"));
            QSaveFile destination(output);
            if (!destination.open(QIODevice::WriteOnly))
                return fail(VersionErrorCode::NativeExtraction, output, destination.errorString());
            std::array<char, 64 * 1024> buffer;
            la_ssize_t count;
            while ((count = archive_read_data(reader.get(), buffer.data(), buffer.size())) > 0) {
                total += count;
                if (total > 512LL * 1024 * 1024 || destination.write(buffer.data(), count) != count)
                    return fail(VersionErrorCode::NativeExtraction, output, QCoreApplication::translate("GameInstance", "无法写入本机依赖库，或解压后文件总大小超过 512 MiB。"));
            }
            if (count < 0)
                return archiveError();
            if (!destination.commit())
                return fail(VersionErrorCode::NativeExtraction, output, destination.errorString());
        }
        if (status != ARCHIVE_EOF)
            return archiveError();
    }
    return {};
}

std::expected<void, VersionError> copyAsset(const QString &source, const QDir &root, const QString &name) {
    const auto slash = name.lastIndexOf('/');
    auto directory = slash < 0 ? std::expected<QDir, VersionError>(root)
                              : makeDirectory(root, name.left(slash));
    if (!directory)
        return std::unexpected(directory.error());
    const auto output = directory->absoluteFilePath(name.mid(slash + 1));
    if (QFileInfo(output).isSymLink())
        return fail(VersionErrorCode::Io, output, QCoreApplication::translate("GameInstance", "游戏资源的目标文件是符号链接，无法写入。"));
    QFile input(source);
    QSaveFile destination(output);
    if (!input.open(QIODevice::ReadOnly) || !destination.open(QIODevice::WriteOnly))
        return fail(VersionErrorCode::Io, output, QCoreApplication::translate("GameInstance", "无法复制旧版游戏需要的资源文件。"));
    while (!input.atEnd()) {
        const auto bytes = input.read(1024 * 1024);
        if (input.error() != QFileDevice::NoError || destination.write(bytes) != bytes.size())
            return fail(VersionErrorCode::Io, output, QCoreApplication::translate("GameInstance", "无法复制旧版游戏需要的资源文件。"));
    }
    if (!destination.commit())
        return fail(VersionErrorCode::Io, output, destination.errorString());
    return {};
}

std::expected<QString, VersionError> prepareAssets(const VersionData &data, const LaunchContext &context) {
    const auto assets = QDir(context.minecraftDirectory.absoluteFilePath("assets"));
    const auto id = data.assetIndex["id"].toString(data.assets);
    if (id.isEmpty())
        return assets.absolutePath();
    const auto path = relativeFile(assets, "indexes/" + id + ".json");
    if (!path)
        return std::unexpected(path.error());
    if (const auto check = verifyFile(*path, data.assetIndex, context.verifyHashes); !check)
        return std::unexpected(check.error());
    QFile file(*path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > 64 * 1024 * 1024)
        return fail(VersionErrorCode::Io, *path, QCoreApplication::translate("GameInstance", "无法读取资源索引，或索引文件超过 64 MiB。"));
    QJsonParseError error;
    const auto document = QJsonDocument::fromJson(file.readAll(), &error);
    if (error.error != QJsonParseError::NoError || !document.isObject() || !document.object()["objects"].isObject())
        return fail(VersionErrorCode::InvalidJson, *path, QCoreApplication::translate("GameInstance", "资源索引中的文件列表无效。"));
    const auto index = document.object();
    for (const auto &key : {"virtual", "map_to_resources"})
        if (index.contains(key) && !index[key].isBool())
            return fail(VersionErrorCode::InvalidMetadata, *path, QCoreApplication::translate("GameInstance", "资源索引中的旧版游戏路径设置无效。"));
    QList<QDir> destinations;
    QString gameAssets = assets.absolutePath();
    if (index["virtual"].toBool()) {
        const auto target = makeDirectory(assets, "virtual/" + id);
        if (!target) return std::unexpected(target.error());
        destinations.append(*target);
        gameAssets = target->absolutePath();
    }
    if (index["map_to_resources"].toBool()) {
        const auto target = makeDirectory(context.gameDirectory, "resources");
        if (!target) return std::unexpected(target.error());
        destinations.append(*target);
        if (!index["virtual"].toBool())
            gameAssets = target->absolutePath();
    }
    const auto objects = index["objects"].toObject();
    for (auto i = objects.begin(); i != objects.end(); ++i) {
        const auto object = i.value().toObject();
        const auto hash = object["hash"].toString();
        if (!VersionDetail::safeRelativePath(i.key()) ||
            !QRegularExpression(QStringLiteral("^[a-fA-F0-9]{40}$")).match(hash).hasMatch() ||
            !object["size"].isDouble() || object["size"].toInteger(-1) < 0 ||
            object["size"].toDouble() != double(object["size"].toInteger(-1)))
            return fail(VersionErrorCode::InvalidMetadata, *path, QCoreApplication::translate("GameInstance", "资源索引中的文件记录无效。"));
        const auto source = assets.absoluteFilePath("objects/" + hash.left(2).toLower() + '/' + hash.toLower());
        QJsonObject metadata{{"sha1", hash}, {"size", object["size"]}};
        if (const auto check = verifyFile(source, metadata, context.verifyHashes); !check)
            return std::unexpected(check.error());
        for (const auto &target : destinations)
            if (const auto copied = copyAsset(source, target, i.key()); !copied)
                return std::unexpected(copied.error());
    }
    return gameAssets;
}

std::expected<QString, VersionError> replacePlaceholders(const QString &input,
                                                        const QHash<QString, QString> &values,
                                                        const QHash<QString, QString> &libraryRoots) {
    static const QRegularExpression pattern(QStringLiteral("\\$\\{([^}]+)\\}"));
    auto matches = pattern.globalMatch(input);
    QString result;
    qsizetype position = 0;
    while (matches.hasNext()) {
        const auto match = matches.next();
        result += input.mid(position, match.capturedStart() - position);
        const auto key = match.captured(1);
        if (!values.contains(key))
            return fail(VersionErrorCode::UnknownPlaceholder, {}, QCoreApplication::translate("GameInstance", "无法识别启动参数中的占位符 %1。").arg(key));
        position = match.capturedEnd();
        // 加载器的模块路径可能逐项写成 ${library_directory}/...，单独的目录占位符仍指向共享库。
        if (key == "library_directory" && !libraryRoots.isEmpty()) {
            static const QRegularExpression suffix(R"([/\\]([^:;$]+))");
            const auto file = suffix.match(input, position, QRegularExpression::NormalMatch,
                                           QRegularExpression::AnchorAtOffsetMatchOption);
            const auto relative = file.captured(1).replace('\\', '/');
            result += libraryRoots.value(relative, values.value(key));
        } else {
            result += values.value(key);
        }
    }
    result += input.mid(position);
    return result;
}
}

bool Version::supportsQuickPlayMultiplayer() const {
    if (!data || !data->hasGameArguments) return false;
    LaunchPlatform platform;
    platform.features.insert("is_quick_play_multiplayer", true);
    const auto args = selectArguments(data->gameArguments, platform);
    const auto index = args.indexOf("--quickPlayMultiplayer");
    return index >= 0 && args.value(index + 1) == "${quickPlayMultiplayer}" &&
        args.count("--quickPlayMultiplayer") == 1 && !args.contains("--quickPlaySingleplayer") &&
        !args.contains("--quickPlayRealms");
}

std::expected<VersionInstallPlan, VersionError> Version::installationPlan(
        const QDir &minecraftDirectory, const LaunchPlatform &platform) const {
    if (!data)
        return fail(VersionErrorCode::NotLoaded, directory.path(), QCoreApplication::translate("GameInstance", "尚未读取游戏版本文件，无法确定需要安装的文件。"));
    if (platform.osName != "linux" && platform.osName != "windows")
        return fail(VersionErrorCode::InvalidContext, {}, QCoreApplication::translate("GameInstance", "此版本不支持当前操作系统或处理器架构。"));
    VersionInstallPlan result;
    const auto file = [](VersionInstallFile::Kind kind, const QString &path, const QJsonObject &descriptor) {
        VersionInstallFile output;
        output.kind = kind;
        output.path = path;
        output.url = QUrl(descriptor["url"].toString());
        output.sha1 = descriptor["sha1"].toString();
        output.size = descriptor.contains("size") ? descriptor["size"].toInteger(-1) : -1;
        return output;
    };
    auto client = file(VersionInstallFile::Kind::Client, data->clientJar, data->clientDownload);
    client.onClasspath = true;
    result.files.append(client);
    const QDir libraries(minecraftDirectory.absoluteFilePath("libraries"));
    for (const auto &library : data->libraries) {
        if (!allowed(library, platform))
            continue;
        const auto downloads = library["downloads"].toObject();
        QStringList exclude;
        for (const auto &entry : library["extract"].toObject()["exclude"].toArray())
            exclude.append(entry.toString());
        const auto appendLibrary = [&](const QJsonObject &descriptor, const QString &classifier,
                                       bool onClasspath, bool extract) -> std::expected<void, VersionError> {
            auto path = libraryFile(libraries, library, descriptor, classifier);
            if (!path) return std::unexpected(path.error());
            const auto relative = libraries.relativeFilePath(*path);
            if (enableLibOverride) path = resolveLibrary(directory, relative, *path);
            if (!path) return std::unexpected(path.error());
            auto output = file(extract ? VersionInstallFile::Kind::Native : VersionInstallFile::Kind::Library,
                               *path, descriptor);
            if (!library.contains("downloads")) {
                if (output.sha1.isEmpty() && library["sha1"].isString())
                    output.sha1 = library["sha1"].toString();
                if (output.size < 0 && library["size"].isDouble())
                    output.size = library["size"].toInteger(-1);
            }
            output.onClasspath = onClasspath;
            output.extractNative = extract;
            output.exclude = exclude;
            // 空字符串表示安装器内置或本地产物，不能把缺失的补丁当作 Mojang 仓库中的普通库。
            if (output.url.isEmpty() && !descriptor.contains("url")) {
                auto base = library["url"].toString(QStringLiteral("https://libraries.minecraft.net/"));
                if (!base.endsWith('/')) base += '/';
                output.url = QUrl(base).resolved(QUrl(relative));
            }
            result.files.append(output);
            return {};
        };
        if (!library.contains("downloads") || downloads.contains("artifact")) {
            const auto added = appendLibrary(downloads["artifact"].toObject(), {}, true,
                                             modernNative(library["name"].toString(), platform));
            if (!added) return std::unexpected(added.error());
        }
        const auto natives = library["natives"].toObject();
        if (natives.contains(platform.osName)) {
            auto classifier = natives[platform.osName].toString();
            const auto arch = canonicalArch(platform.arch);
            classifier.replace("${arch}", arch == "x86" || arch == "arm" ? "32" : "64");
            if (data->denyList.deniesNative(library["name"].toString(), classifier)) continue;
            const auto classifiers = downloads["classifiers"].toObject();
            if (downloads.contains("classifiers") && !classifiers.contains(classifier))
                return fail(VersionErrorCode::InvalidMetadata, {}, QCoreApplication::translate("GameInstance", "游戏依赖的下载列表中缺少适用于当前平台的本机库。"));
            const auto added = appendLibrary(classifiers[classifier].toObject(), classifier, false, true);
            if (!added) return std::unexpected(added.error());
        }
    }
    const auto id = data->assetIndex["id"].toString(data->assets);
    if (!id.isEmpty()) {
        const auto path = relativeFile(QDir(minecraftDirectory.absoluteFilePath("assets")), "indexes/" + id + ".json");
        if (!path) return std::unexpected(path.error());
        result.assetIndexPath = *path;
        result.assetIndexId = id;
        result.files.append(file(VersionInstallFile::Kind::AssetIndex, *path, data->assetIndex));
    }
    if (!data->logging.isEmpty()) {
        const auto descriptor = data->logging["file"].toObject();
        const auto path = relativeFile(QDir(minecraftDirectory.absoluteFilePath("assets/log_configs")), descriptor["id"].toString());
        if (!path) return std::unexpected(path.error());
        result.files.append(file(VersionInstallFile::Kind::Logging, *path, descriptor));
    }
    return result;
}

std::expected<QStringList, VersionError> Version::mergedJvmArguments(
        const JvmArgs &instanceArgs, const LaunchPlatform &platform) const {
    auto merged = resolveJvmArguments(instanceArgs, platform);
    if (!merged) return std::unexpected(merged.error());
    return merged->toArgs();
}

std::expected<JvmArgs, VersionError> Version::resolveJvmArguments(
        const JvmArgs &instanceArgs, const LaunchPlatform &platform) const {
    if (!data)
        return fail(VersionErrorCode::NotLoaded, directory.path(), QCoreApplication::translate("GameInstance", "版本尚未加载。"));
    const QStringList defaults = {"-Djava.library.path=${natives_directory}", "-cp", "${classpath}"};
    const auto loggingArgument = data->logging["argument"].toString();
    try {
        JvmArgs versionArgs;
        for (const auto &layer : data->jvmArgumentLayers)
            versionArgs = parseJvmArgs(selectArguments(layer, platform)).mergedOver(versionArgs);
        auto overrides = parseJvmArgs(data->jvmArgsOverride);
        overrides.applyDenyList(data->denyList);
        versionArgs = overrides.mergedOver(versionArgs);
        auto fallback = defaults;
        if (!loggingArgument.isEmpty())
            fallback.append(loggingArgument);
        versionArgs = versionArgs.mergedOver(parseJvmArgs(fallback));
        return instanceArgs.mergedOver(versionArgs);
    } catch (const std::invalid_argument &) {
        return fail(VersionErrorCode::InvalidMetadata, {}, QCoreApplication::translate("GameInstance", "有 JVM 参数缺少对应的值，请检查启动设置。"));
    }
}

std::expected<LaunchPlan, VersionError> Version::prepareLaunch(const LaunchContext &context) const {
    if (!data)
        return fail(VersionErrorCode::NotLoaded, directory.path(), QCoreApplication::translate("GameInstance", "未能加载游戏版本文件，无法准备启动。"));
    if (!context.minecraftDirectory.exists() || !context.gameDirectory.exists() ||
        !context.account.isVerified() ||
        !context.resolution.isValid() || context.resolution.isEmpty() ||
        (context.platform.osName != "windows" && context.platform.osName != "linux"))
        return fail(VersionErrorCode::InvalidContext, {}, QCoreApplication::translate("GameInstance", "游戏目录、账号、分辨率或运行平台设置无效。"));
    QString javaHome;
    if (context.target == LaunchTarget::Jvm) {
        const auto java = resolveJava(context, data->java);
        if (!java)
            return std::unexpected(java.error());
        javaHome = *java;
    }
    const auto files = installationPlan(context.minecraftDirectory, context.platform);
    if (!files)
        return std::unexpected(files.error());
    const QDir libraries(context.minecraftDirectory.absoluteFilePath("libraries"));
    const QDir localLibraries(directory.absoluteFilePath("libraries"));
    QHash<QString, QString> libraryRoots;
    QStringList classpath;
    QList<NativeArchive> archives;
    QString loggingPath;
    for (const auto &entry : files->files) {
        QJsonObject descriptor;
        if (entry.size >= 0) descriptor.insert("size", entry.size);
        if (!entry.sha1.isEmpty()) descriptor.insert("sha1", entry.sha1);
        if (const auto check = verifyFile(entry.path, descriptor, context.verifyHashes); !check)
            return std::unexpected(check.error());
        if (entry.onClasspath && entry.kind != VersionInstallFile::Kind::Client && !classpath.contains(entry.path))
            classpath.append(entry.path);
        if (enableLibOverride && (entry.kind == VersionInstallFile::Kind::Library ||
                                  entry.kind == VersionInstallFile::Kind::Native) &&
            entry.path.startsWith(localLibraries.absolutePath() + '/'))
            libraryRoots.insert(localLibraries.relativeFilePath(entry.path), localLibraries.absolutePath());
        if (entry.extractNative)
            archives.append({entry.path, entry.exclude});
        if (entry.kind == VersionInstallFile::Kind::Logging)
            loggingPath = entry.path;
    }
    classpath.append(data->clientJar);
    const auto gameAssets = prepareAssets(*data, context);
    if (!gameAssets)
        return std::unexpected(gameAssets.error());

    const auto base = makeDirectory(context.gameDirectory, "zml/natives");
    if (!base)
        return std::unexpected(base.error());
    auto workspace = std::make_shared<QTemporaryDir>(base->absoluteFilePath("launch-XXXXXX"));
    if (!workspace->isValid())
        return fail(VersionErrorCode::Io, base->path(), QCoreApplication::translate("GameInstance", "无法为本次启动创建解压依赖库的临时目录。"));
    const QDir natives(workspace->path());
    if (const auto extracted = extractNatives(archives, natives); !extracted)
        return std::unexpected(extracted.error());

    const auto uuid = context.account.uuid.toString(QUuid::Id128);
    const auto separator = context.platform.osName == "windows" ? QStringLiteral(";") : QStringLiteral(":");
    QHash<QString, QString> values = context.extraPlaceholders;
    const QHash<QString, QString> builtins = {
        {"auth_player_name", context.account.username}, {"auth_uuid", uuid},
        {"auth_access_token", context.account.accessToken}, {"user_type", context.account.userType},
        {"user_properties", QString::fromUtf8(QJsonDocument(context.account.userProperties).toJson(QJsonDocument::Compact))},
        {"auth_session", "token:" + context.account.accessToken + ':' + uuid},
        {"clientid", context.account.clientId}, {"auth_xuid", context.account.xuid},
        {"version_name", data->id}, {"version_type", data->type},
        {"game_directory", context.gameDirectory.absolutePath()},
        {"assets_root", context.minecraftDirectory.absoluteFilePath("assets")},
        {"game_assets", *gameAssets}, {"assets_index_name", data->assetIndex["id"].toString(data->assets)},
        {"natives_directory", natives.absolutePath()}, {"library_directory", libraries.absolutePath()},
        {"classpath", classpath.join(separator)}, {"classpath_separator", separator},
        {"launcher_name", "ZML Launcher"}, {"launcher_version", "0.1"},
        {"resolution_width", QString::number(context.resolution.width())},
        {"resolution_height", QString::number(context.resolution.height())}
    };
    for (auto i = builtins.begin(); i != builtins.end(); ++i)
        values.insert(i.key(), i.value());
    if (!loggingPath.isEmpty())
        values.insert("path", loggingPath);

    auto merged = resolveJvmArguments(context.instanceJvmArguments, context.platform);
    if (!merged) return std::unexpected(merged.error());
    auto preparedJvm = merged->toArgs();
    QStringList game;
    if (data->hasGameArguments) {
        game = selectArguments(data->gameArguments, context.platform);
    } else {
        const auto legacy = VersionDetail::splitLegacy(data->legacyArguments, directory.path());
        if (!legacy) return std::unexpected(legacy.error());
        game = *legacy;
    }
    for (auto *list : {&preparedJvm, &game})
        for (auto &argument : *list) {
            const auto replaced = replacePlaceholders(argument, values, libraryRoots);
            if (!replaced) return std::unexpected(replaced.error());
            argument = *replaced;
        }
    const auto &denied = merged->denyList();
    if (denied.hasLibraryPaths()) {
        QSet<QString> retained;
        for (const auto &entry : files->files) retained.insert(QDir::cleanPath(entry.path));
        denied.filterLibraryPaths(preparedJvm, context.gameDirectory, libraries, localLibraries,
                                  separator, retained);
    }
    return LaunchPlan{javaHome, QDir(context.gameDirectory.absolutePath()), preparedJvm,
                      data->mainClass, game, natives, std::move(workspace)};
}
