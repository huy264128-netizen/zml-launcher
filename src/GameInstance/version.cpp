#include "VersionData_p.hpp"
#include <QCoreApplication>

#include <QFile>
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
        result.javaMajorVersion = major;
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

std::expected<void, VersionError> Version::loadJson() {
    QSet<QString> stack;
    auto loaded = readVersion(QDir(directory.absolutePath()), stack, 0, false);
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
        if (!document.isObject() || (document.object().contains("managed") && !document.object()["managed"].isBool()))
            return invalid(configFile, QCoreApplication::translate("GameInstance", "游戏版本配置格式无效。"));
        managed = document.object()["managed"].toBool(false);
        configuration = document.object();
    }
    VersionSpec next;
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
    IsManaged = managed;
    data = std::make_shared<VersionData>(std::move(*loaded));
    return {};
}

QString Version::id() const { return data ? data->id : QString{}; }
QString Version::mainClassName() const { return data ? data->mainClass : QString{}; }
int Version::requiredJavaMajorVersion() const { return data ? data->javaMajorVersion : 0; }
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
    if (!jvm.isEmpty()) arguments.insert("jvm", jvm);
    if (data->hasGameArguments) arguments.insert("game", data->gameArguments);
    else if (!data->legacyArguments.isEmpty()) json.insert("minecraftArguments", data->legacyArguments);
    if (!arguments.isEmpty()) json.insert("arguments", arguments);
    if (!data->assets.isEmpty()) json.insert("assets", data->assets);
    if (!data->assetIndex.isEmpty()) json.insert("assetIndex", data->assetIndex);
    if (!data->logging.isEmpty()) json.insert("logging", QJsonObject{{"client", data->logging}});
    if (data->javaMajorVersion > 0) json.insert("javaVersion", QJsonObject{{"majorVersion", data->javaMajorVersion}});
    return json;
}

bool VersionSpec::operator==(const VersionSpec &v) const {
    return minecraftVersion == v.minecraftVersion && forgeVersion == v.forgeVersion &&
           fabricVersion == v.fabricVersion && quiltVersion == v.quiltVersion && optifineVersion == v.optifineVersion &&
           liteloaderVersion == v.liteloaderVersion && riftVersion == v.riftVersion &&
           cleanroomLoaderVersion == v.cleanroomLoaderVersion && neoforgeVersion == v.neoforgeVersion && managed == v.managed;
}

size_t qHash(const VersionSpec &v, size_t seed) {
    return qHashMulti(seed, v.minecraftVersion, v.forgeVersion, v.fabricVersion, v.quiltVersion, v.optifineVersion,
                      v.liteloaderVersion, v.riftVersion, v.cleanroomLoaderVersion, v.neoforgeVersion, v.managed);
}
