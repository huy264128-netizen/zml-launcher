#include "GameInstance/dotMinecraft.hpp"
#include "AppContext/AppContext.hpp"
#include "InstanceWriteLocks_p.hpp"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QTemporaryDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSaveFile>

namespace {
bool nameValid(const QString &name) {
    return !name.trimmed().isEmpty() && name != "." && name != ".." &&
        !name.contains('/') && !name.contains('\\') && !name.contains(':') && !name.contains(QChar::Null);
}
bool sameSpec(VersionSpec a, VersionSpec b) {
    a.managed = b.managed = false;
    return a == b;
}
std::expected<QJsonObject, QString> readObject(const QString &path) {
    if (!QFileInfo::exists(path)) return QJsonObject{};
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > 1024 * 1024) return std::unexpected(QCoreApplication::translate("GameInstance", "无法读取实例配置，或文件超过 1 MiB：%1").arg(path));
    const auto doc = QJsonDocument::fromJson(file.readAll());
    if (!doc.isObject()) return std::unexpected(QCoreApplication::translate("GameInstance", "实例配置文件格式无效：%1").arg(path));
    return doc.object();
}
std::expected<void, QString> save(const QString &path, const QJsonObject &json) {
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) return std::unexpected(QCoreApplication::translate("GameInstance", "无法创建实例目录，请检查目录写入权限。"));
    QSaveFile file(path);
    const auto bytes = QJsonDocument(json).toJson();
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) return std::unexpected(file.errorString());
    return {};
}
}

std::expected<void, QString> DotMinecraft::storeInstance(const QString &name, const VersionSpec &required,
                                                       bool asVersion, const Version &dependency, bool create, const QString &stagedGame,
                                                       const QJsonObject &packManifest, InstanceModLock::Ptr held) {
    if (asVersion && !required.mmcPatchHash.isEmpty())
        return std::unexpected(QCoreApplication::translate("GameInstance", "共享 MMC 版本只能用于独立实例。"));
    if (asVersion && !create)
        return std::unexpected(QCoreApplication::translate("GameInstance", "版本绑定实例无法更换 Minecraft 版本或加载器。"));
    if (!nameValid(name) || required.minecraftVersion.isEmpty()) return std::unexpected(QCoreApplication::translate("GameInstance", "请填写有效的实例名称并选择 Minecraft 版本。"));
    if (!dependency.canUseForIndependentInstance() || !sameSpec(required, dependency.spec))
        return std::unexpected(QCoreApplication::translate("GameInstance", "找不到匹配的托管版本，请检查 Minecraft 版本和加载器。"));
    InstanceWriteLocks locks;
    if (!locks.acquire(dotMinecraftDirectory) || !locks.acquire(dotMinecraftDirectory, "install.lock"))
        return std::unexpected(QCoreApplication::translate("GameInstance", "游戏目录正在安装、移动或回收，请稍后重试。"));
    const QDir versions(dotMinecraftDirectory.filePath("versions"));
    if (QFileInfo(versions.path()).isSymLink() || QFileInfo(versions.path()).isJunction() ||
        QFileInfo(dependency.directory.path()).isSymLink() || QFileInfo(dependency.directory.path()).isJunction())
        return std::unexpected(QCoreApplication::translate("GameInstance", "托管版本的目录路径中包含链接，无法保存实例。"));
    if (QFileInfo(dependency.directory.absolutePath()).canonicalFilePath() !=
        QFileInfo(versions.filePath(dependency.directory.dirName())).canonicalFilePath())
        return std::unexpected(QCoreApplication::translate("GameInstance", "此托管版本属于另一个游戏目录。"));
    // 依赖可能已在表单打开后被替换或安全回收。取得安装锁后重读磁盘而非只信任页面缓存。
    Version current(appContext.get());
    current.directory = dependency.directory;
    if (!current.loadJson() || !current.canUseForIndependentInstance() || !sameSpec(required, current.spec))
        return std::unexpected(QCoreApplication::translate("GameInstance", "托管版本已变化，请重新加载后再保存。"));
    auto tree = *this;
    if (auto loaded = tree.readInstanceNodes(); !loaded) return loaded;
    if (tree.instanceFolderNames().contains(name)) return std::unexpected(QCoreApplication::translate("GameInstance", "此名称已被分组使用，请换一个名称。"));
    const Instance *existing = nullptr;
    for (const auto &instance : std::as_const(instances)) if (instance.name() == name) existing = &instance;
    if (create && existing) return std::unexpected(QCoreApplication::translate("GameInstance", "已有同名实例，请换一个名称。"));
    if (!create && (!existing || existing->versionAsInstance != asVersion)) return std::unexpected(QCoreApplication::translate("GameInstance", "实例已被移除或类型已变更，请重新加载游戏目录。"));
    const QDir target(dotMinecraftDirectory.filePath((asVersion ? "versions/" : "instances/") + name));
    const QFileInfo other(dotMinecraftDirectory.filePath((asVersion ? "instances/" : "versions/") + name));
    if (create && (QFileInfo::exists(target.path()) || other.exists() || other.isSymLink() || other.isJunction()))
        return std::unexpected(QCoreApplication::translate("GameInstance", "目标目录已存在，请换一个名称。"));
    // 不沿用户创建的链接发布实例配置。
    const QStringList paths{dotMinecraftDirectory.filePath(asVersion ? "versions" : "instances"), target.path(), target.filePath("zml")};
    for (const auto &path : paths)
        if (QFileInfo(path).isSymLink() || QFileInfo(path).isJunction()) return std::unexpected(QCoreApplication::translate("GameInstance", "实例路径中包含链接，无法安全保存。"));
    if (!create) {
        const QFileInfo config(target.filePath("zml/config.json"));
        if (existing->directory.absolutePath() != target.absolutePath() || !config.isFile() ||
            config.isSymLink() || config.isJunction() || hardLinkCount(config.filesystemFilePath()) != 1u)
            return std::unexpected(QCoreApplication::translate("GameInstance", "实例已移动或配置路径不安全，未保存。"));
        if (!held) {
            auto acquired = InstanceModLock::acquire(target);
            if (!acquired) return std::unexpected(acquired.error());
            held = std::move(*acquired);
        }
        const auto relative = dotMinecraftDirectory.relativeFilePath(target.absolutePath());
        const auto hash = QCryptographicHash::hash(relative.toUtf8(), QCryptographicHash::Sha256).toHex();
        if (!held->covers(target) || !locks.acquire(dotMinecraftDirectory, ".lifecycle-" + QString::fromLatin1(hash) + ".lock") ||
            !locks.acquire(target, "cloud-sync.lock"))
            return std::unexpected(QCoreApplication::translate("GameInstance", "实例正在运行、备份或同步，请稍后重试。"));
    }
    const bool importing = !stagedGame.isEmpty();
    const QFileInfo stage(stagedGame);
    if (importing && (!create || asVersion || !stage.isDir() || stage.isSymLink() || stage.isJunction() ||
                      stage.fileName() != "game" || !stage.dir().dirName().startsWith(".zml-import-") ||
                      QFileInfo(stage.dir().absolutePath()).dir().canonicalPath() != dotMinecraftDirectory.canonicalPath() ||
                      QFileInfo(stage.dir().absolutePath()).isSymLink() || QFileInfo(stage.dir().absolutePath()).isJunction() ||
                      QFileInfo(QDir(stagedGame).filePath("zml")).isSymLink() ||
                      QFileInfo::exists(QDir(stagedGame).filePath("zml"))))
        return std::unexpected(QCoreApplication::translate("GameInstance", "安装临时目录不可用，或已有同名版本。请检查目录和版本名称。"));
    // 新建时所有文件写入临时子目录，发布前失败不会留下半个实例。
    std::unique_ptr<QTemporaryDir> workspace;
    if (create && !importing) {
        workspace = std::make_unique<QTemporaryDir>(dotMinecraftDirectory.filePath(".zml-create-XXXXXX"));
        if (!workspace->isValid()) return std::unexpected(workspace->errorString());
    }
    const QDir output = workspace ? QDir(workspace->filePath("game")) : importing ? QDir(stagedGame) : target;
    const auto configPath = output.filePath(asVersion ? "zml/version.json" : "zml/config.json");
    auto config = readObject(configPath);
    if (!config) return std::unexpected(config.error());
    config->remove("isolateGameDirectory"); // 清理旧开关；实例始终使用自己的 gameDir。
    const auto putSpec = [&](QJsonObject &json) {
        json.insert("minecraftVersion", required.minecraftVersion);
        json.insert("forgeVersion", required.forgeVersion);
        json.insert("neoforgeVersion", required.neoforgeVersion);
        json.insert("fabricVersion", required.fabricVersion);
        json.insert("quiltVersion", required.quiltVersion);
        json.insert("optifineVersion", required.optifineVersion);
        json.insert("liteloaderVersion", required.liteloaderVersion);
        json.insert("riftVersion", required.riftVersion);
        json.insert("cleanroomLoaderVersion", required.cleanroomLoaderVersion);
        json.insert("mmcPatchHash", required.mmcPatchHash);
    };
    putSpec(*config);
    if (asVersion) config->insert("managed", false);
    if (auto saved = save(configPath, *config); !saved) return saved;
    if (importing && !packManifest.isEmpty()) {
        if (auto saved = save(output.filePath("zml/modpack.json"), packManifest); !saved) return saved;
    }
    if (asVersion) {
        const QJsonObject entry{{"id", name}, {"inheritsFrom", dependency.directory.dirName()}};
        if (auto saved = save(output.filePath(name + ".json"), entry); !saved) return saved;
    }
    if (create && (!dotMinecraftDirectory.mkpath(asVersion ? "versions" : "instances") ||
                   !QDir().rename(output.absolutePath(), target.absolutePath())))
        return std::unexpected(QCoreApplication::translate("GameInstance", "无法保存新实例。请检查目录写入权限和实例名称是否重复。"));
    appContext.get().initializeInstances(*this);
    return {};
}
