#include "VersionData_p.hpp"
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
        return fail(VersionErrorCode::MissingFile, path, QStringLiteral("Required file is missing."));
    if (metadata.contains("size") && info.size() != metadata["size"].toInteger(-1))
        return fail(VersionErrorCode::ChecksumMismatch, path, QStringLiteral("File size does not match metadata."));
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return fail(VersionErrorCode::Io, path, file.errorString());
    if (hashes && metadata.contains("sha1")) {
        QCryptographicHash hash(QCryptographicHash::Sha1);
        if (!hash.addData(&file))
            return fail(VersionErrorCode::Io, path, QStringLiteral("Cannot read file for SHA-1 verification."));
        if (hash.result().toHex() != metadata["sha1"].toString().toLatin1().toLower())
            return fail(VersionErrorCode::ChecksumMismatch, path, QStringLiteral("File SHA-1 does not match metadata."));
    }
    return {};
}

std::expected<QString, VersionError> relativeFile(const QDir &root, const QString &path) {
    if (!VersionDetail::safeRelativePath(path))
        return fail(VersionErrorCode::InvalidMetadata, path, QStringLiteral("Expected a safe relative path."));
    return root.absoluteFilePath(path);
}

std::expected<QString, VersionError> mavenPath(const QString &coordinate, const QString &classifier = {}) {
    const auto parts = coordinate.section('@', 0, 0).split(':');
    const auto extension = coordinate.contains('@') ? coordinate.section('@', 1) : QStringLiteral("jar");
    if (parts.size() < 3 || parts.size() > 4 || extension.isEmpty())
        return fail(VersionErrorCode::InvalidMetadata, {}, QStringLiteral("Invalid Maven library coordinate."));
    for (const auto &part : parts)
        if (part.isEmpty() || part.contains('/') || part.contains('\\') || part.contains(QChar::Null))
            return fail(VersionErrorCode::InvalidMetadata, {}, QStringLiteral("Invalid Maven library coordinate."));
    auto group = parts[0];
    group.replace('.', '/');
    const auto selected = classifier.isEmpty() ? parts.value(3) : classifier;
    const auto path = group + '/' + parts[1] + '/' + parts[2] + '/' + parts[1] + '-' + parts[2] +
                      (selected.isEmpty() ? QString{} : '-' + selected) + '.' + extension;
    if (!VersionDetail::safeRelativePath(path))
        return fail(VersionErrorCode::InvalidMetadata, {}, QStringLiteral("Invalid Maven library path."));
    return path;
}

std::expected<QString, VersionError> libraryFile(const QDir &root, const QJsonObject &library,
                                               const QJsonObject &download, const QString &classifier = {}) {
    if (download.contains("path"))
        return relativeFile(root, download["path"].toString());
    const auto path = mavenPath(library["name"].toString(), classifier);
    if (!path)
        return std::unexpected(path.error());
    return relativeFile(root, *path);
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

std::expected<QString, VersionError> resolveJava(const LaunchContext &context, int required) {
    if (context.javaHome.isEmpty())
        return fail(VersionErrorCode::InvalidContext, {}, QStringLiteral("A Java installation must be selected."));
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
        return fail(VersionErrorCode::InvalidContext, context.javaHome, QStringLiteral("Java executable is missing or not executable."));
    QFile release(QDir(home).filePath("release"));
    if (!release.open(QIODevice::ReadOnly))
        return fail(VersionErrorCode::InvalidContext, release.fileName(), QStringLiteral("Cannot read Java release metadata."));
    const auto contents = QString::fromUtf8(release.read(64 * 1024));
    const auto version = QRegularExpression(QStringLiteral("(?:^|\\n)JAVA_VERSION=\"([^\"]+)\"")).match(contents);
    const auto major = QRegularExpression(QStringLiteral("^(?:1\\.)?(\\d+)")).match(version.captured(1)).captured(1).toInt();
    if (major == 0 || major < required)
        return fail(VersionErrorCode::IncompatibleJava, home, QStringLiteral("Selected Java does not satisfy the version requirement."));
    const auto arch = QRegularExpression(QStringLiteral("(?:^|\\n)OS_ARCH=\"([^\"]+)\"")).match(contents);
    if (arch.hasMatch() && canonicalArch(arch.captured(1)) != canonicalArch(context.platform.arch))
        return fail(VersionErrorCode::IncompatibleJava, home, QStringLiteral("Selected Java architecture does not match the launch platform."));
    return home;
}

// 创建目标目录时逐级拒绝链接，不允许元数据指定的写路径经过符号链接。
std::expected<QDir, VersionError> makeDirectory(const QDir &root, const QString &relative) {
    if (!VersionDetail::safeRelativePath(relative))
        return fail(VersionErrorCode::InvalidMetadata, relative, QStringLiteral("Invalid output directory."));
    QDir current(root.absolutePath());
    if (!current.exists())
        return fail(VersionErrorCode::Io, current.path(), QStringLiteral("Output root directory does not exist."));
    for (const auto &part : relative.split('/', Qt::SkipEmptyParts)) {
        const auto path = current.absoluteFilePath(part);
        const QFileInfo info(path);
        if (info.isSymLink() || (info.exists() && !info.isDir()))
            return fail(VersionErrorCode::Io, path, QStringLiteral("Output directory contains a link or non-directory entry."));
        if (!current.mkpath(part))
            return fail(VersionErrorCode::Io, path, QStringLiteral("Cannot create output directory."));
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
            return fail(VersionErrorCode::NativeExtraction, source.path, QStringLiteral("Cannot read native archive or archive exceeds 256 MiB."));
        const auto bytes = file.readAll();
        if (file.error() != QFileDevice::NoError)
            return fail(VersionErrorCode::Io, source.path, file.errorString());
        const auto archiveError = [&] {
            return fail(VersionErrorCode::NativeExtraction, source.path, QStringLiteral("Invalid or unreadable native ZIP archive."));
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
                return fail(VersionErrorCode::NativeExtraction, source.path, QStringLiteral("Unsafe path or link in native archive."));
            const auto type = archive_entry_filetype(entry);
            if (type != AE_IFREG && type != AE_IFDIR)
                return fail(VersionErrorCode::NativeExtraction, source.path, QStringLiteral("Unsupported entry in native archive."));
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
                    return fail(VersionErrorCode::NativeExtraction, source.path, QStringLiteral("Cannot create native directory."));
                continue;
            }
            const auto output = target.absoluteFilePath(path);
            if (!QDir().mkpath(QFileInfo(output).absolutePath()))
                return fail(VersionErrorCode::NativeExtraction, output, QStringLiteral("Cannot create native output directory."));
            QSaveFile destination(output);
            if (!destination.open(QIODevice::WriteOnly))
                return fail(VersionErrorCode::NativeExtraction, output, destination.errorString());
            std::array<char, 64 * 1024> buffer;
            la_ssize_t count;
            while ((count = archive_read_data(reader.get(), buffer.data(), buffer.size())) > 0) {
                total += count;
                if (total > 512LL * 1024 * 1024 || destination.write(buffer.data(), count) != count)
                    return fail(VersionErrorCode::NativeExtraction, output, QStringLiteral("Cannot write natives or extraction exceeds 512 MiB."));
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
        return fail(VersionErrorCode::Io, output, QStringLiteral("Asset output is a symbolic link."));
    QFile input(source);
    QSaveFile destination(output);
    if (!input.open(QIODevice::ReadOnly) || !destination.open(QIODevice::WriteOnly))
        return fail(VersionErrorCode::Io, output, QStringLiteral("Cannot copy legacy asset."));
    while (!input.atEnd()) {
        const auto bytes = input.read(1024 * 1024);
        if (input.error() != QFileDevice::NoError || destination.write(bytes) != bytes.size())
            return fail(VersionErrorCode::Io, output, QStringLiteral("Cannot copy legacy asset."));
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
        return fail(VersionErrorCode::Io, *path, QStringLiteral("Cannot read asset index or index exceeds 64 MiB."));
    QJsonParseError error;
    const auto document = QJsonDocument::fromJson(file.readAll(), &error);
    if (error.error != QJsonParseError::NoError || !document.isObject() || !document.object()["objects"].isObject())
        return fail(VersionErrorCode::InvalidJson, *path, QStringLiteral("Invalid asset index objects."));
    const auto index = document.object();
    for (const auto &key : {"virtual", "map_to_resources"})
        if (index.contains(key) && !index[key].isBool())
            return fail(VersionErrorCode::InvalidMetadata, *path, QStringLiteral("Invalid legacy asset mapping flag."));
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
            return fail(VersionErrorCode::InvalidMetadata, *path, QStringLiteral("Invalid asset object."));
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
                                                        const QHash<QString, QString> &values) {
    static const QRegularExpression pattern(QStringLiteral("\\$\\{([^}]+)\\}"));
    auto matches = pattern.globalMatch(input);
    QString result;
    qsizetype position = 0;
    while (matches.hasNext()) {
        const auto match = matches.next();
        result += input.mid(position, match.capturedStart() - position);
        const auto key = match.captured(1);
        if (!values.contains(key))
            return fail(VersionErrorCode::UnknownPlaceholder, {}, QStringLiteral("Unknown launch placeholder: %1").arg(key));
        result += values.value(key);
        position = match.capturedEnd();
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
        return fail(VersionErrorCode::NotLoaded, directory.path(), QStringLiteral("Load version JSON before planning installation."));
    if (platform.osName != "linux" && platform.osName != "windows")
        return fail(VersionErrorCode::InvalidContext, {}, QStringLiteral("Unsupported launch platform."));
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
            const auto path = libraryFile(libraries, library, descriptor, classifier);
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
                output.url = QUrl(base).resolved(QUrl(libraries.relativeFilePath(*path)));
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
            const auto classifiers = downloads["classifiers"].toObject();
            if (downloads.contains("classifiers") && !classifiers.contains(classifier))
                return fail(VersionErrorCode::InvalidMetadata, {}, QStringLiteral("Native classifier is missing from library downloads."));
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

std::expected<LaunchPlan, VersionError> Version::prepareLaunch(const LaunchContext &context) const {
    if (!data)
        return fail(VersionErrorCode::NotLoaded, directory.path(), QStringLiteral("Load version JSON before preparing a launch."));
    if (!context.minecraftDirectory.exists() || !context.gameDirectory.exists() ||
        !context.account.isVerified() ||
        !context.resolution.isValid() || context.resolution.isEmpty() ||
        (context.platform.osName != "windows" && context.platform.osName != "linux"))
        return fail(VersionErrorCode::InvalidContext, {}, QStringLiteral("Invalid game directories, account, resolution or platform."));
    QString javaHome;
    if (context.target == LaunchTarget::Jvm) {
        const auto java = resolveJava(context, data->javaMajorVersion);
        if (!java)
            return std::unexpected(java.error());
        javaHome = *java;
    }
    const auto files = installationPlan(context.minecraftDirectory, context.platform);
    if (!files)
        return std::unexpected(files.error());
    const QDir libraries(context.minecraftDirectory.absoluteFilePath("libraries"));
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
        return fail(VersionErrorCode::Io, base->path(), QStringLiteral("Cannot create native workspace."));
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

    const QStringList defaults = {"-Djava.library.path=${natives_directory}", "-cp", "${classpath}"};
    QString loggingArgument;
    if (!loggingPath.isEmpty())
        loggingArgument = data->logging["argument"].toString();
    QStringList preparedJvm;
    try {
        JvmArgs versionArgs;
        for (const auto &layer : data->jvmArgumentLayers)
            versionArgs = parseJvmArgs(selectArguments(layer, context.platform)).mergedOver(versionArgs);
        auto fallback = defaults;
        if (!loggingArgument.isEmpty())
            fallback.append(loggingArgument);
        versionArgs = versionArgs.mergedOver(parseJvmArgs(fallback));
        auto merged = context.instanceJvmArguments.mergedOver(versionArgs);
        preparedJvm = merged.toArgs();
    } catch (const std::invalid_argument &) {
        return fail(VersionErrorCode::InvalidMetadata, {}, QStringLiteral("A JVM option is missing its value."));
    }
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
            const auto replaced = replacePlaceholders(argument, values);
            if (!replaced) return std::unexpected(replaced.error());
            argument = *replaced;
        }
    return LaunchPlan{javaHome, QDir(context.gameDirectory.absolutePath()), preparedJvm,
                      data->mainClass, game, natives, std::move(workspace)};
}
