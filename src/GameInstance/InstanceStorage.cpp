#include "GameInstance/dotMinecraft.hpp"
#include "AppContext/AppContext.hpp"
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSaveFile>

namespace {
bool nameValid(const QString &name) {
    return !name.trimmed().isEmpty() && name != "." && name != ".." && !name.startsWith("[Managed]") &&
        !name.contains('/') && !name.contains('\\') && !name.contains(':') && !name.contains(QChar::Null);
}
bool sameSpec(VersionSpec a, VersionSpec b) {
    a.managed = b.managed = false;
    return a == b;
}
std::expected<QJsonObject, QString> readObject(const QString &path) {
    if (!QFileInfo::exists(path)) return QJsonObject{};
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > 1024 * 1024) return std::unexpected(QStringLiteral("Cannot read instance config: %1").arg(path));
    const auto doc = QJsonDocument::fromJson(file.readAll());
    if (!doc.isObject()) return std::unexpected(QStringLiteral("Invalid instance config: %1").arg(path));
    return doc.object();
}
std::expected<void, QString> save(const QString &path, const QJsonObject &json) {
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) return std::unexpected(QStringLiteral("Cannot create instance directory."));
    QSaveFile file(path);
    const auto bytes = QJsonDocument(json).toJson();
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) return std::unexpected(file.errorString());
    return {};
}
}

std::expected<void, QString> DotMinecraft::storeInstance(const QString &name, const VersionSpec &required,
                                                       bool asVersion, const Version &dependency, bool create) {
    if (asVersion && !create)
        return std::unexpected(QStringLiteral("Installed version instances cannot change Minecraft or loader versions."));
    if (!nameValid(name) || required.minecraftVersion.isEmpty()) return std::unexpected(QStringLiteral("Invalid instance name or Minecraft version."));
    if (!dependency.canUseForIndependentInstance() || !sameSpec(required, dependency.spec))
        return std::unexpected(QStringLiteral("A matching managed version is required."));
    const QDir versions(dotMinecraftDirectory.filePath("versions"));
    if (QFileInfo(versions.path()).isSymLink() || QFileInfo(versions.path()).isJunction() ||
        QFileInfo(dependency.directory.path()).isSymLink() || QFileInfo(dependency.directory.path()).isJunction())
        return std::unexpected(QStringLiteral("Managed dependency path contains a link."));
    if (QFileInfo(dependency.directory.absolutePath()).canonicalFilePath() !=
        QFileInfo(versions.filePath(dependency.directory.dirName())).canonicalFilePath())
        return std::unexpected(QStringLiteral("Managed version belongs to a different Minecraft directory."));
    if (instanceFolderNames().contains(name)) return std::unexpected(QStringLiteral("Name conflicts with a collection."));
    const Instance *existing = nullptr;
    for (const auto &instance : std::as_const(instances)) if (instance.name() == name) existing = &instance;
    if (create && existing) return std::unexpected(QStringLiteral("Instance already exists."));
    if (!create && (!existing || existing->versionAsInstance != asVersion)) return std::unexpected(QStringLiteral("Instance no longer exists or its type changed."));
    const QDir target(dotMinecraftDirectory.filePath((asVersion ? "versions/" : "instances/") + name));
    if (create && QFileInfo::exists(target.path())) return std::unexpected(QStringLiteral("Target directory already exists."));
    // 不沿用户创建的链接发布实例配置。
    const QStringList paths{dotMinecraftDirectory.filePath(asVersion ? "versions" : "instances"), target.path(), target.filePath("zml")};
    for (const auto &path : paths)
        if (QFileInfo(path).isSymLink() || QFileInfo(path).isJunction()) return std::unexpected(QStringLiteral("Instance path contains a link."));
    const auto configPath = target.filePath(asVersion ? "zml/version.json" : "zml/config.json");
    auto config = readObject(configPath);
    if (!config) return std::unexpected(config.error());
    config->remove("isolateGameDirectory"); // 清理旧开关；实例始终使用自己的 gameDir。
    const auto putSpec = [&](QJsonObject &json) {
        json.insert("minecraftVersion", required.minecraftVersion);
        json.insert("forgeVersion", required.forgeVersion);
        json.insert("neoforgeVersion", required.neoforgeVersion);
        json.insert("fabricVersion", required.fabricVersion);
        json.insert("optifineVersion", required.optifineVersion);
        json.insert("liteloaderVersion", required.liteloaderVersion);
        json.insert("riftVersion", required.riftVersion);
        json.insert("cleanroomLoaderVersion", required.cleanroomLoaderVersion);
    };
    putSpec(*config);
    if (asVersion) config->insert("managed", false);
    if (auto saved = save(configPath, *config); !saved) return saved;
    if (asVersion) {
        const QJsonObject entry{{"id", name}, {"inheritsFrom", dependency.directory.dirName()}};
        if (auto saved = save(target.filePath(name + ".json"), entry); !saved) return saved;
    }
    appContext.get().initializeInstances(*this);
    return {};
}
