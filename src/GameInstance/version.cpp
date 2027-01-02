#include "VersionData_p.hpp"
#include "JvmArgManager/JvmArgParser.hpp"
#include <QCoreApplication>

#include <QFile>
#include <QCryptographicHash>
#include <QDirIterator>
#include <QFileInfo>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>
#include <algorithm>

namespace {
using Result = std::expected<VersionData, VersionError>;
std::unexpected<VersionError> invalid(const QString &path, const QString &message) {
    return std::unexpected(VersionError{VersionErrorCode::InvalidMetadata, path, message});
}

bool identifier(const QString &id) {
    return !id.isEmpty() && id != "." && id != ".." &&
           !id.contains('/') && !id.contains('\\') && !id.contains(':') && !id.contains(QChar::Null);
}

bool stringList(const QJsonValue &value) {
    if (!value.isArray())
        return false;
    for (const auto &item : value.toArray())
        if (!item.isString())
            return false;
    return true;
}

bool rulesValid(const QJsonValue &value) {
    if (!value.isArray())
        return false;
    for (const auto &entry : value.toArray()) {
        if (!entry.isObject())
            return false;
        const auto rule = entry.toObject();
        if (rule["action"] != "allow" && rule["action"] != "disallow")
            return false;
        if (rule.contains("os")) {
            if (!rule["os"].isObject())
                return false;
            const auto os = rule["os"].toObject();
            for (auto i = os.begin(); i != os.end(); ++i) {
                if (!i.value().isString())
                    return false;
                if ((i.key() == "arch" || i.key() == "version") &&
                    !QRegularExpression(i.value().toString()).isValid())
                    return false;
                if (i.key() != "name" && i.key() != "arch" && i.key() != "version")
                    return false;
            }
        }
        if (rule.contains("features")) {
            if (!rule["features"].isObject())
                return false;
            const auto features = rule["features"].toObject();
            for (const auto &item : features)
                if (!item.isBool())
                    return false;
        }
        for (auto i = rule.begin(); i != rule.end(); ++i)
            if (i.key() != "action" && i.key() != "os" && i.key() != "features")
                return false;
    }
    return true;
}

bool argumentsValid(const QJsonValue &value) {
    if (!value.isArray())
        return false;
    for (const auto &entry : value.toArray()) {
        if (entry.isString())
            continue;
        if (!entry.isObject())
            return false;
        const auto object = entry.toObject();
        if (object.contains("rules") && !rulesValid(object["rules"]))
            return false;
        if (!object["value"].isString() && !stringList(object["value"]))
            return false;
    }
    return true;
}

bool downloadValid(const QJsonValue &value) {
    if (!value.isObject())
        return false;
    const auto object = value.toObject();
    for (const auto &key : {"path", "url", "id"})
        if (object.contains(key) && !object[key].isString())
            return false;
    if (object.contains("sha1") && (!object["sha1"].isString() ||
        !QRegularExpression(QStringLiteral("^[a-fA-F0-9]{40}$")).match(object["sha1"].toString()).hasMatch()))
        return false;
    if (object.contains("size")) {
        const auto size = object["size"];
        if (!size.isDouble() || size.toDouble() < 0 || size.toDouble() != double(size.toInteger(-1)))
            return false;
    }
    return true;
}

QString libraryKey(const QJsonObject &library) {
    auto name = library["name"].toString();
    const auto extension = name.contains('@') ? name.section('@', 1) : QStringLiteral("jar");
    const auto parts = name.section('@', 0, 0).split(':');
    return parts.value(0) + ':' + parts.value(1) + ':' + parts.value(3) + '@' + extension;
}

std::expected<void, VersionError> applyLibraryDenyList(VersionData &data, const QString &path) {
    const QFileInfo info(path);
    if (!info.exists() && !info.isSymLink()) return {};
    QFile file(path);
    if (!info.isFile() || info.isSymLink() || !file.open(QIODevice::ReadOnly) || file.size() > 1024 * 1024)
        return std::unexpected(VersionError{VersionErrorCode::Io, path,
            QCoreApplication::translate("GameInstance", "无法读取版本依赖排除列表。")});
    const auto document = QJsonDocument::fromJson(file.readAll());
    if (!document.isArray())
        return invalid(path, QCoreApplication::translate("GameInstance", "denyLibraries.json 必须是 Maven 坐标数组。"));
    static const QRegularExpression coordinate(
        R"(\A[A-Za-z0-9_+-]+(?:\.[A-Za-z0-9_+-]+)*(?::[A-Za-z0-9_+.-]+){2,3}(?:@[A-Za-z0-9_-]+(?:\.[A-Za-z0-9_-]+)*)?\z)");
    data.denyDocument = document.array();
    for (const auto &entry : data.denyDocument) {
        const auto name = entry.toString();
        const auto relative = VersionDetail::mavenPath(name);
        if (!coordinate.match(name).hasMatch() || !relative || relative->contains("//"))
            return invalid(path, QCoreApplication::translate("GameInstance", "denyLibraries.json 中存在无效的 Maven 坐标。"));
        data.denyList.denyLibrary(name);
        data.denyList.denyLibraryPath(*relative);
    }
    if (data.denyDocument.isEmpty()) return {};
    // 在继承覆盖完成后排除整条声明，同时记住非标准下载路径供显式模块路径使用。
    data.libraries.removeIf([&](const QJsonObject &lib) {
        const auto name = lib["name"].toString();
        const bool denied = data.denyList.deniesLibrary(name);
        const auto downloads = lib["downloads"].toObject();
        const auto remember = [&](const QJsonObject &descriptor, const QString &classifier) {
            if (const auto relative = VersionDetail::mavenPath(name, classifier))
                data.denyList.denyLibraryPath(*relative);
            if (const auto custom = descriptor["path"].toString(); VersionDetail::safeRelativePath(custom))
                data.denyList.denyLibraryPath(QDir::cleanPath(custom));
        };
        if (denied) remember(downloads["artifact"].toObject(), {});
        const auto classifiers = downloads["classifiers"].toObject();
        for (auto it = classifiers.begin(); it != classifiers.end(); ++it)
            if (denied || data.denyList.deniesNative(name, it.key()))
                remember(it.value().toObject(), it.key());
        return denied;
    });
    return {};
}

Result readVersion(const QDir &directory, QSet<QString> &stack, int depth, bool parent) {
    const auto path = directory.absoluteFilePath(directory.dirName() + ".json");
    const QFileInfo fileInfo(path);
    if (!fileInfo.exists())
        return std::unexpected(VersionError{parent ? VersionErrorCode::MissingParent : VersionErrorCode::Io,
                                             path, QCoreApplication::translate("GameInstance", "找不到游戏版本的 JSON 文件。")});
    const auto identity = fileInfo.canonicalFilePath();
    if (depth >= 64 || stack.contains(identity))
        return std::unexpected(VersionError{VersionErrorCode::InheritanceCycle, path,
                                             QCoreApplication::translate("GameInstance", "游戏版本的继承关系存在循环，或引用的父版本过多。")});
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return std::unexpected(VersionError{VersionErrorCode::Io, path, file.errorString()});
    if (file.size() > 16 * 1024 * 1024)
        return invalid(path, QCoreApplication::translate("GameInstance", "游戏版本 JSON 文件超过 16 MiB。"));
    QJsonParseError parseError;
    const auto document = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject())
        return std::unexpected(VersionError{VersionErrorCode::InvalidJson, path,
                                             QCoreApplication::translate("GameInstance", "无法解析游戏版本 JSON 文件。")});
    const auto object = document.object();
    if (!object["id"].isString() || !identifier(object["id"].toString()))
        return invalid(path, QCoreApplication::translate("GameInstance", "游戏版本 ID 无效。"));

    VersionData result;
    stack.insert(identity);
    if (object.contains("inheritsFrom")) {
        const auto inherited = object["inheritsFrom"].toString();
        if (!identifier(inherited))
            return invalid(path, QCoreApplication::translate("GameInstance", "父版本 ID 无效。"));
        QDir versions = directory;
        versions.cdUp();
        auto loaded = readVersion(QDir(versions.filePath(inherited)), stack, depth + 1, true);
        if (!loaded)
            return std::unexpected(loaded.error());
        result = std::move(*loaded);
    } else {
        result.baseId = object["id"].toString();
        result.clientJar = directory.absoluteFilePath(directory.dirName() + ".jar");
    }
    stack.remove(identity);
    if (object.contains("zmlMmcComponents") && !parent) {
        result.mmcMetadata = object;
        result.mmcParentDigest = result.metadataDigest;
    }
    auto canonical = object;
    canonical.remove("inheritsFrom");
    result.metadataDigest = QCryptographicHash::hash(result.metadataDigest +
        QJsonDocument(canonical).toJson(QJsonDocument::Compact), QCryptographicHash::Sha256).toHex();
    result.id = object["id"].toString();
    for (const auto &key : {"mainClass", "type", "assets", "minecraftArguments", "jar"})
        if (object.contains(key) && !object[key].isString())
            return invalid(path, QCoreApplication::translate("GameInstance", "游戏版本中的「%1」字段应为文本。").arg(key));
    if (object.contains("mainClass"))
        result.mainClass = object["mainClass"].toString();
    if (object.contains("type"))
        result.type = object["type"].toString();
    if (object.contains("assets"))
        result.assets = object["assets"].toString();
    if (object.contains("downloads")) {
        if (!object["downloads"].isObject())
            return invalid(path, QCoreApplication::translate("GameInstance", "游戏版本中的下载信息格式无效（downloads）。"));
        const auto downloads = object["downloads"].toObject();
        for (auto it = downloads.begin(); it != downloads.end(); ++it) result.downloads.insert(it.key(), it.value());
        if (downloads.contains("client")) {
            if (!downloadValid(downloads["client"]))
                return invalid(path, QCoreApplication::translate("GameInstance", "客户端下载信息无效。"));
            result.clientDownload = downloads["client"].toObject();
            result.clientJar = directory.absoluteFilePath(directory.dirName() + ".jar");
        }
    }
    if (object.contains("jar")) {
        const auto jar = object["jar"].toString();
        if (!identifier(jar))
            return invalid(path, QCoreApplication::translate("GameInstance", "客户端 JAR 的版本 ID 无效。"));
        QDir versions = directory;
        versions.cdUp();
        result.clientJar = versions.absoluteFilePath(jar + '/' + jar + ".jar");
    }
    if (object.contains("javaVersion")) {
        const auto java = object["javaVersion"].toObject();
        const auto major = java["majorVersion"].toInt(-1);
        if (major < 1 || java["majorVersion"].toDouble() != major)
            return invalid(path, QCoreApplication::translate("GameInstance", "游戏要求的 Java 主版本号无效。"));
        result.java.minimum = major;
    }
    if (object.contains("assetIndex")) {
        if (!downloadValid(object["assetIndex"]) ||
            !identifier(object["assetIndex"].toObject()["id"].toString()))
            return invalid(path, QCoreApplication::translate("GameInstance", "游戏资源索引信息无效。"));
        result.assetIndex = object["assetIndex"].toObject();
    }
    if (object.contains("logging")) {
        if (!object["logging"].isObject())
            return invalid(path, QCoreApplication::translate("GameInstance", "游戏版本中的日志信息格式无效（logging）。"));
        const auto logging = object["logging"].toObject();
        if (logging.contains("client")) {
            const auto client = logging["client"].toObject();
            if (!client["argument"].isString() || !downloadValid(client["file"]) ||
                !identifier(client["file"].toObject()["id"].toString()))
                return invalid(path, QCoreApplication::translate("GameInstance", "游戏日志配置无效。"));
            result.logging = client;
        }
    }
    if (object.contains("libraries")) {
        if (!object["libraries"].isArray())
            return invalid(path, QCoreApplication::translate("GameInstance", "游戏版本中的依赖库列表格式无效（libraries）。"));
        QList<QJsonObject> children;
        QSet<QString> overridden;
        for (const auto &entry : object["libraries"].toArray()) {
            if (!entry.isObject())
                return invalid(path, QCoreApplication::translate("GameInstance", "依赖库列表中有无效的记录。"));
            const auto library = entry.toObject();
            if (!library["name"].isString() || library["name"].toString().isEmpty() ||
                (library.contains("rules") && !rulesValid(library["rules"])))
                return invalid(path, QCoreApplication::translate("GameInstance", "依赖库名称或适用平台规则无效。"));
            if (library.contains("downloads")) {
                if (!library["downloads"].isObject())
                    return invalid(path, QCoreApplication::translate("GameInstance", "依赖库下载信息无效。"));
                const auto downloads = library["downloads"].toObject();
                if (downloads.contains("artifact") && !downloadValid(downloads["artifact"]))
                    return invalid(path, QCoreApplication::translate("GameInstance", "依赖库的主文件信息无效。"));
                if (downloads.contains("classifiers")) {
                    if (!downloads["classifiers"].isObject())
                        return invalid(path, QCoreApplication::translate("GameInstance", "依赖库的平台文件列表无效（classifiers）。"));
                    for (const auto &classifier : downloads["classifiers"].toObject())
                        if (!downloadValid(classifier))
                            return invalid(path, QCoreApplication::translate("GameInstance", "平台专用依赖库的下载信息无效。"));
                }
            }
            if (library.contains("natives")) {
                if (!library["natives"].isObject())
                    return invalid(path, QCoreApplication::translate("GameInstance", "本机依赖库的平台设置无效（natives）。"));
                for (const auto &native : library["natives"].toObject())
                    if (!native.isString())
                        return invalid(path, QCoreApplication::translate("GameInstance", "本机依赖库的平台标识无效。"));
            }
            if (library.contains("extract") && (!library["extract"].isObject() ||
                (library["extract"].toObject().contains("exclude") &&
                 !stringList(library["extract"].toObject()["exclude"]))))
                return invalid(path, QCoreApplication::translate("GameInstance", "本机依赖库的解压排除列表无效。"));
            overridden.insert(libraryKey(library));
            children.append(library);
        }
        // 同一层可能有不同规则的多个同坐标库，全部保留；只移除父层的对应项。
        result.libraries.removeIf([&](const QJsonObject &library) { return overridden.contains(libraryKey(library)); });
        result.libraries.append(children);
    }
    if (object.contains("minecraftArguments")) {
        result.legacyArguments = object["minecraftArguments"].toString();
        auto tokens = VersionDetail::splitLegacy(result.legacyArguments, path);
        if (!tokens)
            return std::unexpected(tokens.error());
        if (result.hasGameArguments) {
            result.gameArguments = {};
            for (const auto &token : *tokens)
                result.gameArguments.append(token);
        }
    }
    if (object.contains("arguments")) {
        if (!object["arguments"].isObject())
            return invalid(path, QCoreApplication::translate("GameInstance", "游戏版本中的启动参数格式无效（arguments）。"));
        const auto arguments = object["arguments"].toObject();
        for (const auto &key : {"jvm", "game"}) {
            if (!arguments.contains(key))
                continue;
            if (!argumentsValid(arguments[key]))
                return invalid(path, QCoreApplication::translate("GameInstance", "启动参数的适用条件或参数值无效。"));
            if (QString::fromLatin1(key) == "jvm") {
                result.jvmArgumentLayers.append(arguments[key].toArray());
                continue;
            }
            if (!result.hasGameArguments && !result.legacyArguments.isEmpty()) {
                const auto tokens = VersionDetail::splitLegacy(result.legacyArguments, path);
                if (!tokens)
                    return std::unexpected(tokens.error());
                for (const auto &token : *tokens)
                    result.gameArguments.append(token);
            }
            result.hasGameArguments = true;
            for (const auto &argument : arguments[key].toArray())
                result.gameArguments.append(argument);
        }
    }
    return result;
}
}

std::expected<QString, VersionError> VersionDetail::mavenPath(const QString &coordinate, const QString &classifier) {
    const auto parts = coordinate.section('@', 0, 0).split(':');
    const auto extension = coordinate.contains('@') ? coordinate.section('@', 1) : QStringLiteral("jar");
    if (parts.size() < 3 || parts.size() > 4 || extension.isEmpty())
        return invalid({}, QCoreApplication::translate("GameInstance", "版本信息中的 Maven 依赖名称或版本无效。"));
    for (const auto &part : parts)
        if (part.isEmpty() || part.contains('/') || part.contains('\\') || part.contains(QChar::Null))
            return invalid({}, QCoreApplication::translate("GameInstance", "版本信息中的 Maven 依赖名称或版本无效。"));
    auto group = parts[0];
    group.replace('.', '/');
    const auto selected = classifier.isEmpty() ? parts.value(3) : classifier;
    const auto path = group + '/' + parts[1] + '/' + parts[2] + '/' + parts[1] + '-' + parts[2] +
                      (selected.isEmpty() ? QString{} : '-' + selected) + '.' + extension;
    if (!VersionDetail::safeRelativePath(path))
        return invalid({}, QCoreApplication::translate("GameInstance", "版本信息中的 Maven 依赖路径无效。"));
    return path;
}

bool VersionDetail::safeRelativePath(const QString &path) {
    if (path.isEmpty() || path.contains('\\') || path.contains(':') || path.contains(QChar::Null) ||
        QDir::isAbsolutePath(path))
        return false;
    for (const auto &part : path.split('/'))
        if (part == ".." || part == ".")
            return false;
    return true;
}

std::expected<QStringList, VersionError> VersionDetail::splitLegacy(const QString &text, const QString &path) {
    QStringList tokens;
    QString token;
    QChar quote;
    bool started = false;
    for (qsizetype i = 0; i < text.size(); ++i) {
        const auto c = text.at(i);
        if (c == '\\' && i + 1 < text.size() &&
            (text.at(i + 1) == quote || text.at(i + 1) == '\\' ||
             (quote.isNull() && (text.at(i + 1).isSpace() || text.at(i + 1) == '\'' || text.at(i + 1) == '"')))) {
            token += text.at(++i);
            started = true;
        } else if (c == quote && !quote.isNull()) {
            quote = {};
        } else if (quote.isNull() && (c == '"' || c == '\'')) {
            quote = c;
            started = true;
        } else if (quote.isNull() && c.isSpace()) {
            if (started) {
                tokens.append(token);
                token.clear();
                started = false;
            }
        } else {
            token += c;
            started = true;
        }
    }
    if (!quote.isNull())
        return invalid(path, QCoreApplication::translate("GameInstance", "旧版游戏的启动参数中有未闭合的引号。"));
    if (started)
        tokens.append(token);
    return tokens;
}

std::expected<VersionData, VersionError> VersionDetail::readMetadata(const QDir &directory) {
    QSet<QString> stack;
    return readVersion(QDir(directory.absolutePath()), stack, 0, false);
}

QString VersionDetail::mmcHash(QJsonObject runtime, QJsonObject config, const QJsonArray &deny,
                               const QByteArray &parent) {
    // 目录名不参与身份。父版本使用完整继承链的有序内容摘要。
    runtime.remove("inheritsFrom");
    config.remove("mmcPatchHash");
    const QJsonArray identity{1, runtime, config, deny, QString::fromLatin1(parent)};
    return QString::fromLatin1(QCryptographicHash::hash(QJsonDocument(identity).toJson(QJsonDocument::Compact),
                                                       QCryptographicHash::Sha256).toHex());
}

namespace {
bool verifyMmc(const VersionData &data, const QDir &directory, const QJsonObject &config) {
    const auto hash = config["mmcPatchHash"].toString();
    if (hash.isEmpty()) return data.mmcMetadata.isEmpty();
    if (config["managed"] != true || data.mmcMetadata.isEmpty() ||
        QFileInfo(directory.path()).isSymLink() || QFileInfo(directory.path()).isJunction() ||
        QFileInfo(directory.filePath("zml")).isSymLink() || QFileInfo(directory.filePath("zml")).isJunction() ||
        QFileInfo(directory.filePath("zml/version.json")).isSymLink() ||
        QFileInfo(directory.filePath(directory.dirName() + ".json")).isSymLink() ||
        VersionDetail::mmcHash(data.mmcMetadata, config, data.denyDocument, data.mmcParentDigest) != hash)
        return false;
    const auto matches = [](const QFileInfo &info, const QString &expected) {
        QFile file(info.absoluteFilePath());
        QCryptographicHash digest(QCryptographicHash::Sha256);
        return info.isFile() && !info.isSymLink() && !info.isJunction() && file.open(QIODevice::ReadOnly) &&
               digest.addData(&file) && file.error() == QFile::NoError && digest.result().toHex() == expected.toLatin1();
    };
    if (!data.mmcParentDigest.isEmpty() &&
        !matches(QFileInfo(data.clientJar), data.mmcMetadata["zmlParentClientSha256"].toString())) return false;
    if (!config["enableLibOverride"].toBool()) return true;
    QMap<QString, QString> expected;
    for (const auto &item : data.mmcMetadata["libraries"].toArray()) {
        const auto artifact = item.toObject()["downloads"].toObject()["artifact"].toObject();
        if (artifact.contains("sha256"))
            expected.insert(artifact["path"].toString(), artifact["sha256"].toString());
    }
    const QDir root(directory.filePath("libraries"));
    if (QFileInfo(root.path()).isSymLink() || QFileInfo(root.path()).isJunction()) return false;
    QDirIterator it(root.path(), QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const auto file = it.nextFileInfo();
        if (file.isSymLink() || file.isJunction()) return false;
        if (!file.isDir() && !matches(file, expected.take(root.relativeFilePath(file.absoluteFilePath()))))
            return false;
    }
    return expected.isEmpty();
}
}

bool VersionDetail::verifySharedMmc(const QDir &directory, const QString &hash) {
    auto loaded = readMetadata(directory);
    if (!loaded || loaded->mainClass.isEmpty() ||
        !applyLibraryDenyList(*loaded, directory.filePath("zml/denyLibraries.json"))) return false;
    QFile file(directory.filePath("zml/version.json"));
    if (!file.open(QIODevice::ReadOnly) || file.size() > 64 * 1024) return false;
    const auto config = QJsonDocument::fromJson(file.readAll()).object();
    return !hash.isEmpty() && config["mmcPatchHash"] == hash && verifyMmc(*loaded, directory, config);
}

std::expected<void, VersionError> Version::loadJson() {
    auto loaded = VersionDetail::readMetadata(directory);
    if (!loaded)
        return std::unexpected(loaded.error());
    if (loaded->mainClass.isEmpty())
        return invalid(directory.path(), QCoreApplication::translate("GameInstance", "游戏版本未指定启动入口（mainClass）。"));
    const auto configFile = config.isEmpty() ? directory.filePath("zml/version.json") : config;
    bool managed = false;
    QJsonObject configuration;
    if (QFileInfo::exists(configFile)) {
        QFile file(configFile);
        if (!file.open(QIODevice::ReadOnly) || file.size() > 64 * 1024)
            return std::unexpected(VersionError{VersionErrorCode::Io, configFile, QCoreApplication::translate("GameInstance", "无法读取游戏版本配置文件。")});
        const auto document = QJsonDocument::fromJson(file.readAll());
        if (!document.isObject() || (document.object().contains("managed") && !document.object()["managed"].isBool()) ||
            (document.object().contains("enableLibOverride") && !document.object()["enableLibOverride"].isBool()))
            return invalid(configFile, QCoreApplication::translate("GameInstance", "游戏版本配置格式无效。"));
        managed = document.object()["managed"].toBool(false);
        configuration = document.object();
    }
    if (configuration.contains("requireJavaOverride")) {
        const auto values = configuration.value("requireJavaOverride").toArray();
        if (values.isEmpty())
            return invalid(configFile, QCoreApplication::translate("GameInstance", "requireJavaOverride 必须是非空的正整数数组。"));
        auto &allowed = loaded->java.allowedMajors;
        for (const auto &value : values) {
            const int major = value.toInt(-1);
            if (major <= 0)
                return invalid(configFile, QCoreApplication::translate("GameInstance", "requireJavaOverride 必须是正整数数组。"));
            allowed.append(major);
        }
        std::ranges::sort(allowed);
        if (std::adjacent_find(allowed.cbegin(), allowed.cend()) != allowed.cend())
            return invalid(configFile, QCoreApplication::translate("GameInstance", "requireJavaOverride 不能包含重复的 Java 主版本。"));
    }
    const auto denyFile = QFileInfo(configFile).dir().filePath("denyLibraries.json");
    if (const auto applied = applyLibraryDenyList(*loaded, denyFile); !applied)
        return std::unexpected(applied.error());
    if ((configuration.contains("mmcPatchHash") && !configuration["mmcPatchHash"].isString()) ||
        !verifyMmc(*loaded, directory, configuration))
        return invalid(configFile, QCoreApplication::translate("GameInstance", "MMC 版本或本地依赖校验失败，请重新导入原包。"));
    const auto denied = configuration.value("jvmArgsDeny");
    if (!denied.isUndefined()) {
        if (!stringList(denied))
            return invalid(configFile, QCoreApplication::translate("GameInstance", "jvmArgsDeny 必须是参数标识数组。"));
        for (const auto &entry : denied.toArray()) {
            const auto key = entry.toString();
            if (key.trimmed().isEmpty() || key.contains(QChar::Null))
                return invalid(configFile, QCoreApplication::translate("GameInstance", "JVM 参数标识不能为空或包含空字符。"));
            loaded->denyList.denyArgument(key);
        }
    }
    auto overrides = configuration.value("jvmArgsOverride");
    // 旧共享 MMC 将补丁参数写在最外层游戏 JSON。先按原始内容校验，再移到覆盖层。
    if (!loaded->mmcMetadata.isEmpty() && overrides.isUndefined() &&
        loaded->mmcMetadata["arguments"].toObject().contains("jvm")) {
        overrides = loaded->jvmArgumentLayers.takeLast();
    }
    if (!overrides.isUndefined()) {
        if (!stringList(overrides))
            return invalid(configFile, QCoreApplication::translate("GameInstance", "jvmArgsOverride 必须是字符串数组。"));
        for (const auto &arg : overrides.toArray()) {
            const auto token = arg.toString();
            if (token.isEmpty() || token.contains(QChar::Null))
                return invalid(configFile, QCoreApplication::translate("GameInstance", "JVM 覆盖参数不能为空或包含空字符。"));
            loaded->jvmArgsOverride.append(token);
        }
        try {
            (void)parseJvmArgList(loaded->jvmArgsOverride);
        } catch (const std::invalid_argument &) {
            return invalid(configFile, QCoreApplication::translate("GameInstance", "JVM 覆盖参数缺少对应的值。"));
        }
    }
    VersionSpec next;
    next.mmcPatchHash = configuration["mmcPatchHash"].toString();
    next.minecraftVersion = loaded->baseId;
    for (const auto &key : {"minecraftVersion", "forgeVersion", "neoforgeVersion", "fabricVersion", "quiltVersion", "optifineVersion",
                           "liteloaderVersion", "riftVersion", "cleanroomLoaderVersion"})
        if (configuration.contains(key) && !configuration[key].isString())
            return invalid(configFile, QCoreApplication::translate("GameInstance", "加载器版本配置无效。"));
    if (!configuration.value("minecraftVersion").toString().isEmpty())
        next.minecraftVersion = configuration["minecraftVersion"].toString();
    next.forgeVersion = configuration["forgeVersion"].toString();
    next.neoforgeVersion = configuration["neoforgeVersion"].toString();
    next.fabricVersion = configuration["fabricVersion"].toString();
    next.quiltVersion = configuration["quiltVersion"].toString();
    next.optifineVersion = configuration["optifineVersion"].toString();
    next.liteloaderVersion = configuration["liteloaderVersion"].toString();
    next.riftVersion = configuration["riftVersion"].toString();
    next.cleanroomLoaderVersion = configuration["cleanroomLoaderVersion"].toString();
    spec = std::move(next);
    spec.managed = managed;
    enableLibOverride = configuration.value("enableLibOverride").toBool();
    IsManaged = managed;
    data = std::make_shared<VersionData>(std::move(*loaded));
    return {};
}

QString Version::id() const { return data ? data->id : QString{}; }
JvmDenyList Version::jvmDenyList() const { return data ? data->denyList : JvmDenyList{}; }
QStringList Version::jvmArgsOverride() const { return data ? data->jvmArgsOverride : QStringList{}; }
QString Version::mainClassName() const { return data ? data->mainClass : QString{}; }
JavaRequirement Version::javaRequirement() const { return data ? data->java : JavaRequirement{}; }
int Version::requiredJavaMajorVersion() const {
    const auto requirement = javaRequirement();
    return requirement.exact() ? requirement.first() : requirement.minimum;
}
bool Version::canUseForIndependentInstance() const {
    return isLoaded() && IsManaged && spec.managed;
}

QJsonObject Version::resolvedJson() const {
    if (!data) return {};
    QJsonObject json{{"id", data->id}, {"type", data->type}, {"mainClass", data->mainClass},
                     {"jar", QFileInfo(data->clientJar).dir().dirName()}};
    if (!data->downloads.isEmpty()) json.insert("downloads", data->downloads);
    QJsonArray libraries;
    for (const auto &library : data->libraries) libraries.append(library);
    json.insert("libraries", libraries);
    QJsonObject arguments;
    QJsonArray jvm;
    for (const auto &layer : data->jvmArgumentLayers)
        for (const auto &arg : layer) jvm.append(arg);
    for (const auto &arg : data->jvmArgsOverride) jvm.append(arg);
    if (!jvm.isEmpty()) arguments.insert("jvm", jvm);
    if (data->hasGameArguments) arguments.insert("game", data->gameArguments);
    else if (!data->legacyArguments.isEmpty()) json.insert("minecraftArguments", data->legacyArguments);
    if (!arguments.isEmpty()) json.insert("arguments", arguments);
    if (!data->assets.isEmpty()) json.insert("assets", data->assets);
    if (!data->assetIndex.isEmpty()) json.insert("assetIndex", data->assetIndex);
    if (!data->logging.isEmpty()) json.insert("logging", QJsonObject{{"client", data->logging}});
    if (data->java.minimum > 0) json.insert("javaVersion", QJsonObject{{"majorVersion", data->java.minimum}});
    return json;
}

bool VersionSpec::operator==(const VersionSpec &v) const {
    return minecraftVersion == v.minecraftVersion && forgeVersion == v.forgeVersion &&
           fabricVersion == v.fabricVersion && quiltVersion == v.quiltVersion && optifineVersion == v.optifineVersion &&
           liteloaderVersion == v.liteloaderVersion && riftVersion == v.riftVersion &&
           cleanroomLoaderVersion == v.cleanroomLoaderVersion && neoforgeVersion == v.neoforgeVersion && managed == v.managed &&
           mmcPatchHash == v.mmcPatchHash;
}

size_t qHash(const VersionSpec &v, size_t seed) {
    return qHashMulti(seed, v.minecraftVersion, v.forgeVersion, v.fabricVersion, v.quiltVersion, v.optifineVersion,
                      v.liteloaderVersion, v.riftVersion, v.cleanroomLoaderVersion, v.neoforgeVersion, v.managed, v.mmcPatchHash);
}
