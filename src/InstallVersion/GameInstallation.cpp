#include "InstallVersion/GameInstaller.hpp"
#include "AppContext/ConfigManager.hpp"
#include "Download/DownloadManager.hpp"
#include "InstallVersion/Modpack.hpp"
#include "GameInstance/dotMinecraft.hpp"
#include "ForgeInstaller_p.hpp"
#include "LegacyLoaders_p.hpp"
#include <QCoreApplication>
#include <QRegularExpression>
#include <QDirIterator>

#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLockFile>
#include <QPointer>
#include <QSaveFile>
#include <QTemporaryDir>
#include <QTemporaryFile>
#include <QTimer>
#include <QtConcurrentRun>
#include <algorithm>
#include <atomic>
#include <functional>
#include <memory>
#include <optional>

namespace {
template<class T> using Result = std::expected<T, QString>;
using File = VersionInstallFile;
using Cancel = std::shared_ptr<std::atomic_bool>;
constexpr int concurrency = 6;
constexpr qint64 stallTimeoutMs = 180000;

bool identifier(const QString &name) {
    return !name.isEmpty() && name != "." && name != ".." && !name.contains('/') &&
           !name.contains('\\') && !name.contains(':') && !name.contains(QChar::Null);
}
bool validHash(const QString &hash) {
    if (hash.size() != 40) return false;
    for (auto c : hash)
        if (!QStringLiteral("0123456789abcdefABCDEF").contains(c)) return false;
    return true;
}
bool validUrl(const QUrl &url) {
    return url.isValid() && (url.scheme() == "https" || url.scheme() == "http") && !url.host().isEmpty();
}
QString identity(QString path) {
    path = QDir::cleanPath(path);
#ifdef Q_OS_WIN
    path = path.toCaseFolded();
#endif
    return path;
}

// 根目录可由用户显式指定为链接；根目录之下的写路径不允许经过链接或跳出根目录。
Result<void> destination(const QDir &root, const QString &path, bool create) {
    const auto relative = root.relativeFilePath(path);
    const auto parts = relative.split('/');
    if (relative.isEmpty() || QDir::isAbsolutePath(relative) || relative.contains('\\') ||
        relative.contains(':') || relative.contains(QChar::Null))
        return std::unexpected(QCoreApplication::translate("InstallVersion", "安装路径无效：%1").arg(path));
    for (const auto &part : parts)
        if (part.isEmpty() || part == "." || part == "..")
            return std::unexpected(QCoreApplication::translate("InstallVersion", "以下文件的安装路径超出了目标目录：%1").arg(path));
    QDir current(root.absolutePath());
    for (qsizetype i = 0; i < parts.size(); ++i) {
        const auto target = current.absoluteFilePath(parts[i]);
        const QFileInfo entry(target);
        const bool parent = i + 1 < parts.size();
        if (entry.isSymLink() || entry.isJunction() || (entry.exists() && (parent ? !entry.isDir() : !entry.isFile())))
            return std::unexpected(QCoreApplication::translate("InstallVersion", "安装路径中有链接或类型不匹配的文件：%1").arg(target));
        if (parent && create && !current.mkpath(parts[i]))
            return std::unexpected(QCoreApplication::translate("InstallVersion", "无法创建安装目录：%1").arg(target));
        current = QDir(target);
    }
    return {};
}

Result<bool> verified(const QString &path, const File &expected, const Cancel &cancelled) {
    if (*cancelled) return std::unexpected(QCoreApplication::translate("InstallVersion", "安装已中断。"));
    const QFileInfo info(path);
    if (!info.isFile() || info.isSymLink()) return false;
    if (expected.size >= 0 && info.size() != expected.size) return false;
    if (expected.size < 0 && expected.sha1.isEmpty() && info.size() == 0) return false;
    QFile input(path);
    if (!input.open(QIODevice::ReadOnly)) return false;
    if (!expected.sha1.isEmpty()) {
        QCryptographicHash hash(QCryptographicHash::Sha1);
        while (!input.atEnd()) {
            if (*cancelled) return std::unexpected(QCoreApplication::translate("InstallVersion", "安装已中断。"));
            const auto bytes = input.read(1024 * 1024);
            if (input.error() != QFileDevice::NoError) return false;
            hash.addData(bytes);
        }
        return hash.result().toHex() == expected.sha1.toLatin1().toLower();
    }
    return true;
}

// 按实际 JAR 所属目录核对托管标记。继承链和 jar 字段可指向另一目录，
// 不能用子版本的标志、目录名或相同的 Minecraft/加载器组合推断所有权。
bool managedClient(const QDir &root, const QString &path) {
    const auto marker = QFileInfo(path).dir().filePath("zml/version.json");
    if (!destination(root, marker, false)) return false;
    QFile input(marker);
    return input.open(QIODevice::ReadOnly) && input.size() <= 64 * 1024 &&
           QJsonDocument::fromJson(input.readAll()).object()["managed"] == true;
}

bool protectedClient(const QDir &root, const File &file) {
    return file.kind == File::Kind::Client && QFileInfo::exists(file.path) &&
           !managedClient(root, file.path);
}

enum class ClientWrite { Standard, CreateOnly, ManagedRepair };

Result<void> promote(const QDir &root, const QString &source, const File &file, const Cancel &cancelled,
                     ClientWrite clientWrite = ClientWrite::Standard) {
    auto check = verified(source, file, cancelled);
    if (!check) return std::unexpected(check.error());
    if (!*check)
        return std::unexpected(QCoreApplication::translate("InstallVersion", "下载的文件大小或 SHA-1 校验值不符：%1").arg(file.path));
    auto safe = destination(root, file.path, true);
    if (!safe) return safe;
    QFile input(source);
    // 缺失的本地客户端只允许首次发布。下载期间用户放入的 JAR 也不能被覆盖。
    const bool createOnly = clientWrite == ClientWrite::CreateOnly;
    QTemporaryFile local(file.path + ".XXXXXX");
    QSaveFile replacement(file.path);
    QFileDevice &output = createOnly ? static_cast<QFileDevice &>(local)
                                     : static_cast<QFileDevice &>(replacement);
    if (!input.open(QIODevice::ReadOnly) ||
        !(createOnly ? local.open() : replacement.open(QIODevice::WriteOnly)))
        return std::unexpected(QCoreApplication::translate("InstallVersion", "无法将下载的文件保存到目标位置：%1").arg(file.path));
    while (!input.atEnd()) {
        if (*cancelled) return std::unexpected(QCoreApplication::translate("InstallVersion", "安装已中断。"));
        const auto bytes = input.read(1024 * 1024);
        if (input.error() != QFileDevice::NoError || output.write(bytes) != bytes.size())
            return std::unexpected(QCoreApplication::translate("InstallVersion", "无法复制下载的文件：%1").arg(file.path));
    }
    if (*cancelled || (clientWrite == ClientWrite::ManagedRepair && !managedClient(root, file.path)) ||
        !(createOnly ? local.flush() && local.rename(file.path) : replacement.commit()))
        return std::unexpected(QCoreApplication::translate("InstallVersion", "无法保存下载的文件：%1").arg(file.path));
    if (createOnly) local.setAutoRemove(false);
    return {};
}

struct CacheCheck {
    QList<File> missing;
    qint64 completed = 0;
    ClientWrite clientWrite = ClientWrite::Standard;
};
Result<QList<File>> uniqueFiles(const QList<File> &files, QHash<QString, File> &knownPaths) {
    QList<File> unique;
    for (const auto &file : files) {
        if ((!file.sha1.isEmpty() && !validHash(file.sha1)) || file.size < -1)
            return std::unexpected(QCoreApplication::translate("InstallVersion", "下载记录中的文件大小或校验值无效：%1").arg(file.path));
        const auto key = identity(file.path);
        if (const auto previous = knownPaths.constFind(key); previous != knownPaths.cend()) {
            if (previous->sha1.compare(file.sha1, Qt::CaseInsensitive) != 0 || previous->size != file.size)
                return std::unexpected(QCoreApplication::translate("InstallVersion", "同一文件有多条相互冲突的下载记录：%1").arg(file.path));
            continue;
        }
        knownPaths.insert(key, file);
        unique.append(file);
    }
    return unique;
}

Result<CacheCheck> checkCache(const QDir &root, const QList<File> &files, const Cancel &cancelled,
                              bool repair = false) {
    CacheCheck result;
    for (const auto &file : files) {
        if (auto safe = destination(root, file.path, false); !safe)
            return std::unexpected(safe.error());
        // installationPlan 仅包含一个客户端。查缓存时固定写入范围，下载期间标记变化不能扩大它。
        const bool client = repair && file.kind == File::Kind::Client;
        if (client)
            result.clientWrite = QFileInfo::exists(file.path) && managedClient(root, file.path)
                                    ? ClientWrite::ManagedRepair : ClientWrite::CreateOnly;
        auto check = verified(file.path, file, cancelled);
        if (!check) return std::unexpected(check.error());
        if (*check || (client && result.clientWrite == ClientWrite::CreateOnly && QFileInfo::exists(file.path)))
            ++result.completed;
        else result.missing.append(file);
    }
    return result;
}

Result<QList<File>> assetFiles(const QDir &root, const QString &path, const Cancel &cancelled) {
    QList<File> result;
    if (path.isEmpty()) return result;
    QFile input(path);
    if (!input.open(QIODevice::ReadOnly) || input.size() > 64 * 1024 * 1024)
        return std::unexpected(QCoreApplication::translate("InstallVersion", "无法读取游戏资源索引，或文件超过 64 MiB：%1").arg(path));
    QJsonParseError error;
    const auto document = QJsonDocument::fromJson(input.readAll(), &error);
    if (error.error != QJsonParseError::NoError || !document.isObject() || !document.object()["objects"].isObject())
        return std::unexpected(QCoreApplication::translate("InstallVersion", "游戏资源索引无效：%1").arg(path));
    for (const auto &key : {"virtual", "map_to_resources"})
        if (document.object().contains(key) && !document.object()[key].isBool())
            return std::unexpected(QCoreApplication::translate("InstallVersion", "游戏资源索引中的旧版路径设置无效：%1").arg(path));
    const auto objects = document.object()["objects"].toObject();
    for (auto i = objects.begin(); i != objects.end(); ++i) {
        if (*cancelled) return std::unexpected(QCoreApplication::translate("InstallVersion", "安装已中断。"));
        const auto object = i.value().toObject();
        const auto hash = object["hash"].toString().toLower();
        const auto size = object["size"].toInteger(-1);
        const auto name = i.key();
        if (name.isEmpty() || QDir::isAbsolutePath(name) || name.contains('\\') || name.contains(':') ||
            name.contains(QChar::Null) || name.split('/').contains("..") || name.split('/').contains(".") ||
            !validHash(hash) || !object["size"].isDouble() || size < 0 || object["size"].toDouble() != double(size))
            return std::unexpected(QCoreApplication::translate("InstallVersion", "游戏资源索引中的文件记录无效：%1").arg(path));
        File file;
        file.kind = File::Kind::Asset;
        const auto suffix = hash.left(2) + '/' + hash;
        file.path = root.absoluteFilePath("assets/objects/" + suffix);
        file.url = QUrl("https://resources.download.minecraft.net/" + suffix);
        file.sha1 = hash;
        file.size = size;
        result.append(file);
    }
    return result;
}

Result<void> publishVersion(const QDir &root, const QString &versionName, const QString &baseId,
                            bool managed, const QByteArray &json, const Cancel &cancelled, const QJsonObject &loader = {}) {
    const auto configPath = root.absoluteFilePath("versions/" + versionName + "/zml/version.json");
    if (auto safe = destination(root, configPath, true); !safe) return safe;
    QJsonObject configuration;
    if (QFileInfo::exists(configPath)) {
        QFile input(configPath);
        if (!input.open(QIODevice::ReadOnly) || input.size() > 64 * 1024)
            return std::unexpected(QCoreApplication::translate("InstallVersion", "无法读取游戏版本配置：%1").arg(configPath));
        const auto document = QJsonDocument::fromJson(input.readAll());
        if (!document.isObject())
            return std::unexpected(QCoreApplication::translate("InstallVersion", "游戏版本配置无效：%1").arg(configPath));
        configuration = document.object();
        if (json.isEmpty() && loader.isEmpty() && configuration["managed"] == managed &&
            configuration["minecraftVersion"] == baseId)
            return {};
    }
    for (auto it = loader.begin(); it != loader.end(); ++it) configuration.insert(it.key(), it.value());
    configuration.insert("managed", managed);
    configuration.insert("minecraftVersion", baseId);
    ConfigWriteBatch batch;
    if (auto staged = batch.stage(configPath, QJsonDocument(configuration).toJson()); !staged) return staged;
    if (!json.isEmpty()) {
        const auto path = root.absoluteFilePath("versions/" + versionName + '/' + versionName + ".json");
        if (auto safe = destination(root, path, true); !safe) return safe;
        if (auto staged = batch.stage(path, json); !staged) return staged;
    }
    return batch.commit(cancelled.get());
}
}

Result<InstallationCheck> GameInstaller::checkInstallation(const QDir &root, const Version &version,
                                                          const Cancel &cancelled) {
    if (!cancelled || !root.isAbsolute()) return std::unexpected(tr("无效的文件检查参数。"));
    const auto plan = version.installationPlan(root);
    if (!plan) return std::unexpected(plan.error().message);
    InstallationCheck summary;
    QHash<QString, File> known;
    const auto inspect = [&](const QList<File> &files) -> Result<void> {
        auto unique = uniqueFiles(files, known);
        if (!unique) return std::unexpected(unique.error());
        const auto result = checkCache(root, *unique, cancelled);
        if (!result) return std::unexpected(result.error());
        summary.total += unique->size();
        summary.invalid += result->missing.size();
        for (const auto &file : result->missing) {
            if (protectedClient(root, file)) summary.localClientMismatch = true;
            else if (!validUrl(file.url)) ++summary.unavailable;
            if (file.kind == File::Kind::AssetIndex) summary.assetIndexMissing = true;
            if (summary.examples.size() < 8) summary.examples.append(root.relativeFilePath(file.path));
        }
        return {};
    };
    if (const auto core = inspect(plan->files); !core) return std::unexpected(core.error());
    // 不能依据校验失败的索引继续遍历资产。
    if (!summary.assetIndexMissing && !plan->assetIndexPath.isEmpty()) {
        auto assets = assetFiles(root, plan->assetIndexPath, cancelled);
        if (!assets) return std::unexpected(assets.error());
        if (const auto checked = inspect(*assets); !checked) return std::unexpected(checked.error());
    }
    return summary;
}

// 下载管理器持有操作，确保安装器提前销毁或失败后，在途下载仍有有效的临时目录。
class GameInstallOperation final : public QObject {
  Q_DECLARE_TR_FUNCTIONS(GameInstallOperation)
public:
    GameInstallOperation(GameInstaller &owner, const DotMinecraft &minecraft,
                         const QString &name, bool managed)
        : QObject(&owner.downloadManager), owner(&owner), manager(&owner.downloadManager),
          root(minecraft.dotMinecraftDirectory.absolutePath()), name(name), managed(managed),
          version(minecraft.appContext.get()), workspace(std::make_shared<QTemporaryDir>(
              QDir::tempPath() + "/zml-install-XXXXXX")), cancelled(std::make_shared<std::atomic_bool>(false)) {
        timer.setParent(this);
        timer.setInterval(250);
        connect(&timer, &QTimer::timeout, this, [this] {
            const auto copy = transfers.values();
            const QPointer<GameInstallOperation> guard(this);
            for (const auto &transfer : copy) {
                if (manager && !transfer->verifying) manager->refreshTask(transfer->task);
                if (!guard) return;
                inspect(transfer);
                if (!guard) return;
            }
        });
        connect(manager, &DownloadManager::taskChanged, this, [this](const DownloadTaskPtr &task) {
            if (const auto transfer = transfers.value(task.data())) inspect(transfer);
        });
        connect(&owner, &QObject::destroyed, this, [this] { failure(QCoreApplication::translate("InstallVersion", "安装服务已关闭，安装已停止。")); });
        connect(manager, &QObject::destroyed, this, [this] { failure(QCoreApplication::translate("InstallVersion", "下载服务已关闭，安装已停止。")); });
    }
    ~GameInstallOperation() override { *cancelled = true; }

    void startPack(std::shared_ptr<Modpack> pack) {
        if (!begin()) return;
        packLease = std::move(pack);
        stage = Stage::Pack;
        acceptFiles(packLease->files);
    }

    void startVanilla(const VanillaVersion &source) {
        if (!begin()) return;
        if (!identifier(source.id) || !validUrl(source.url) || (!source.sha1.isEmpty() && !validHash(source.sha1))) {
            failure(QCoreApplication::translate("InstallVersion", "原版游戏下载来源无效，请刷新版本列表。"));
            return;
        }
        const auto existingPath = root.filePath("versions/" + name + '/' + name + ".json");
        if (QFileInfo::exists(existingPath)) {
            QFile input(existingPath);
            if (!input.open(QIODevice::ReadOnly) || input.size() > 16 * 1024 * 1024) {
                failure(QCoreApplication::translate("InstallVersion", "无法读取已有版本的 JSON 文件：%1").arg(existingPath));
                return;
            }
            const auto existing = QJsonDocument::fromJson(input.readAll()).object();
            if (!existing.isEmpty() && (existing["id"] != source.id || existing.contains("inheritsFrom"))) {
                failure(QCoreApplication::translate("InstallVersion", "该名称已被其他游戏版本使用：%1").arg(existingPath));
                return;
            }
        }
        expectedId = source.id;
        stage = Stage::Metadata;
        File metadata;
        metadata.path = QDir(workspace->path()).absoluteFilePath("versions/" + name + '/' + name + ".json");
        metadata.url = source.url;
        metadata.sha1 = source.sha1;
        total = 1;
        queue = {metadata};
        notifyProgress();
        pump();
    }

    void startJson(const Version &source, Version &target) {
        if (!begin()) return;
        if (owner->approveRepair && !owner->approveRepair(source)) {
            failure(tr("版本信息已变化，修复计划已失效。"));
            return;
        }
        targetVersion = &target;
        version = source;
        version.directory = QDir(root.absoluteFilePath("versions/" + name));
        const auto loaded = version.loadJson();
        if (!loaded) {
            failure(loaded.error().path + ": " + loaded.error().message);
            return;
        }
        if (owner->approveRepair && !owner->approveRepair(version)) {
            failure(tr("版本信息已变化，修复计划已失效。"));
            return;
        }
        startCore();
    }

    void startLoader(const Version &source, Version &target, const QString &loaderVersion,
                     GameInstaller::ManifestType type, const QString &java, const QString &localInstaller) {
        if (!begin()) return;
        targetVersion = &target;
        version = source;
        version.directory = QDir(root.absoluteFilePath("versions/" + name));
        version.config = version.directory.filePath("zml/version.json");
        const auto loaded = version.loadJson();
        if (!loaded) { failure(loaded.error().message); return; }
        const auto &spec = version.spec;
        VersionSpec clean;
        clean.minecraftVersion = spec.minecraftVersion;
        clean.managed = spec.managed;
        if (spec != clean) {
            failure(QCoreApplication::translate("InstallVersion", "该版本已安装加载器。请选择尚未安装加载器的原版游戏。"));
            return;
        }
        const auto &mc = spec.minecraftVersion;
        static const QRegularExpression safe(QStringLiteral("^[A-Za-z0-9_][A-Za-z0-9._+-]*$"));
        if (!safe.match(loaderVersion).hasMatch() || !identifier(mc) ||
            (type != GameInstaller::Fabric && type != GameInstaller::Quilt && !safe.match(mc).hasMatch())) {
            failure(QCoreApplication::translate("InstallVersion", "加载器或 Minecraft 版本无效，请重新选择。"));
            return;
        }
        loaderBase = version;
        loaderType = type;
        loaderId = loaderVersion;
        loaderJava = java;
        loaderArchive = QDir(workspace->path()).filePath("installer.jar");
        const auto original = loaderBase->installationPlan(root);
        if (!original) { failure(original.error().message); return; }
        for (const auto &file : original->files)
            if (file.kind == File::Kind::Client) loaderClient = file.path;
        if (type == GameInstaller::Fabric || type == GameInstaller::Quilt || type == GameInstaller::LiteLoader) {
            const auto encodedMc = QString::fromLatin1(QUrl::toPercentEncoding(mc));
            const auto encodedLoader = QString::fromLatin1(QUrl::toPercentEncoding(loaderVersion));
            const QString base = type == GameInstaller::Quilt
                ? "https://meta.quiltmc.org/v3/versions/loader/" : "https://meta.fabricmc.net/v2/versions/loader/";
            const QUrl url = type == GameInstaller::LiteLoader ? QUrl(LegacyLoaders::liteManifest)
                : QUrl(base + encodedMc + '/' + encodedLoader + "/profile/json");
            getMetadata(Stage::LoaderProfile, url, "loader-profile.json");
            return;
        }
        if (type == GameInstaller::Rift) {
            if (mc != LegacyLoaders::riftMinecraft(loaderId)) { failure(tr("Rift 目标版本不匹配。")); return; }
            loaderUrl = QUrl("https://github.com/DimensionalDevelopment/Rift/releases/download/v" + loaderId + "/Rift-" + loaderId + ".jar");
            getMetadata(Stage::LoaderArchive, loaderUrl, "installer.jar");
            return;
        }
        if (type == GameInstaller::OptiFine) {
            if (localInstaller.isEmpty()) { failure(tr("安装 OptiFine 需要选择可信的本地安装包。")); return; }
            loaderArchive = localInstaller;
            loaderArchiveReady();
            return;
        }
        if (type == GameInstaller::CleanroomLoader) {
            if (mc != "1.12.2") { failure(tr("CleanroomLoader 仅支持 Minecraft 1.12.2。")); return; }
            loaderUrl = QUrl("https://maven.cleanroommc.com/com/cleanroommc/cleanroom/" + loaderId +
                             "/cleanroom-" + loaderId + "-installer.jar");
        } else if (type == GameInstaller::NeoForge || type == GameInstaller::Forge) {
            const bool neo = type == GameInstaller::NeoForge;
            auto raw = loaderVersion;
            if (!neo || mc == "1.20.1") {
                if (raw.startsWith(mc + '-')) loaderId = raw.mid(mc.size() + 1);
                else raw = mc + '-' + raw;
            }
            const QString repository = neo ? QStringLiteral("https://maven.neoforged.net/releases/net/neoforged/") :
                                             QStringLiteral("https://maven.minecraftforge.net/net/minecraftforge/");
            const QString artifact = neo && mc != "1.20.1" ? QStringLiteral("neoforge") : QStringLiteral("forge");
            loaderUrl = QUrl(repository + artifact + '/' + raw + '/' + artifact + '-' + raw + "-installer.jar");
            if (neo && mc == "1.20.1")
                loaderAlternates.append(repository + artifact + '/' + loaderId + '/' + artifact + '-' + loaderId + "-installer.jar");
        } else {
            failure(tr("无效的加载器类型。"));
            return;
        }
        getMetadata(Stage::LoaderChecksum, QUrl(loaderUrl.toString() + ".sha1"), "installer.sha1");
    }

private:
    std::shared_ptr<Modpack> packLease;
    enum class Stage { Pack, Metadata, LoaderProfile, LoaderChecksum, LoaderArchive, LoaderDependencies, LoaderProcessing, Core, Assets, Publishing } stage = Stage::Metadata;
    struct Transfer {
        File file;
        DownloadTaskPtr task;
        QString temporaryPath;
        bool verifying = false;
        qint64 bytes = -1;
        QElapsedTimer activity;
    };
    QPointer<GameInstaller> owner;
    QPointer<DownloadManager> manager;
    QDir root;
    QString name;
    bool managed;
    Version version;
    Version *targetVersion = nullptr;
    std::shared_ptr<QTemporaryDir> workspace;
    Cancel cancelled;
    std::unique_ptr<QLockFile> lock;
    QTimer timer;
    QHash<DownloadTask *, std::shared_ptr<Transfer>> transfers;
    QHash<QString, File> knownPaths;
    QList<File> queue;
    ClientWrite clientWrite = ClientWrite::Standard;
    qsizetype cursor = 0;
    int workers = 0;
    quint64 sequence = 0;
    qint64 completed = 0;
    qint64 total = 0;
    bool reported = false;
    QByteArray sourceJson;
    QString expectedId;
    QString assetIndexPath;
    std::optional<Version> loaderBase;
    GameInstaller::ManifestType loaderType = GameInstaller::Vanilla;
    QJsonObject liteBuild;
    QString loaderId;
    QString loaderJava;
    QUrl loaderUrl;
    QStringList loaderAlternates;
    QString loaderArchive;
    ForgeInstall::Package loaderPackage;
    ForgeInstall::ProcessorContext processorContext;
    QJsonObject loaderConfiguration;
    QList<File> loaderRuntimeFiles;
    QString loaderClient;


    bool begin() {
        if (reported || !owner || !manager) return false;
        if (!identifier(name) || !workspace->isValid() || !root.mkpath(".")) {
            failure(QCoreApplication::translate("InstallVersion", "版本名称无效，或无法创建安装目录。请检查名称和写入权限。"));
            return false;
        }
        // 用规范根目录统一同一路径的锁和目标文件身份。
        root = QDir(root.canonicalPath());
        const auto lockPath = root.filePath("zml/install.lock");
        if (auto safe = destination(root, lockPath, true); !safe) {
            failure(safe.error());
            return false;
        }
        lock = std::make_unique<QLockFile>(lockPath);
        lock->setStaleLockTime(0);
        if (!lock->tryLock(0)) {
            failure(QCoreApplication::translate("InstallVersion", "此游戏目录中有其他安装任务，请等待任务结束后重试。"));
            return false;
        }
        if (owner) emit owner->installationStarted(name);
        return !reported && owner && manager;
    }

    template<class Work, class Done> void background(Work work, Done done) {
        using T = std::invoke_result_t<Work>;
        ++workers;
        auto *watcher = new QFutureWatcher<T>(this);
        connect(watcher, &QFutureWatcher<T>::finished, this, [this, watcher, done = std::move(done)]() mutable {
            auto result = watcher->result();
            watcher->deleteLater();
            --workers;
            const QPointer<GameInstallOperation> guard(this);
            done(std::move(result));
            if (guard) cleanup();
        });
        watcher->setFuture(QtConcurrent::run([work = std::move(work), lease = workspace, pack = packLease]() mutable { return work(); }));
    }

    void notifyProgress() {
        if (owner && !reported) emit owner->installationProgress(name, completed, total);
    }

    void failure(const QString &error) {
        if (reported) return;
        reported = true;
        *cancelled = true;
        queue.clear();
        const QPointer<GameInstallOperation> guard(this);
        // 只撤销本次安装还在写暂存目录的传输。同步取消可能重入 inspect。
        const auto snapshot = transfers.values();
        for (const auto &transfer : snapshot) {
            if (manager && !transfer->verifying) manager->cancelTask(transfer->task);
            if (!guard) return;
        }
        if (owner) {
            if (owner->activeInstallation == this) owner->activeInstallation.clear();
            emit owner->installationFailed(name, error);
        }
        if (guard) cleanup();
    }

    void cleanup() {
        if (!reported) return;
        if (workers == 0 && lock) lock->unlock();
        if (workers == 0 && transfers.isEmpty()) {
            timer.stop();
            deleteLater();
        }
    }

    void startCore() {
        const auto plan = version.installationPlan(root);
        if (!plan) {
            failure(plan.error().path + ": " + plan.error().message);
            return;
        }
        auto files = plan->files;
        if (!sourceJson.isEmpty())
            for (auto &file : files)
                if (file.kind == File::Kind::Client)
                    file.path = loaderBase ? loaderClient : root.absoluteFilePath("versions/" + name + '/' + name + ".jar");
        assetIndexPath = plan->assetIndexPath;
        stage = Stage::Core;
        acceptFiles(std::move(files));
    }

    void acceptFiles(QList<File> files) {
        auto unique = uniqueFiles(files, knownPaths);
        if (!unique) { failure(unique.error()); return; }
        total += unique->size();
        notifyProgress();
        background([root = root, files = std::move(*unique), cancel = cancelled,
                    repair = targetVersion && !loaderBase && stage == Stage::Core] {
            return checkCache(root, files, cancel, repair);
        }, [this](Result<CacheCheck> result) {
            if (reported) return;
            if (!result) { failure(result.error()); return; }
            completed += result->completed;
            clientWrite = result->clientWrite;
            queue = std::move(result->missing);
            cursor = 0;
            notifyProgress();
            pump();
        });
    }

    void pump() {
        if (reported || !manager) { cleanup(); return; }
        const QPointer<GameInstallOperation> guard(this);
        while (transfers.size() < concurrency && cursor < queue.size()) {
            const auto file = queue[cursor++];
            if (!validUrl(file.url)) {
                failure(QCoreApplication::translate("InstallVersion", "缺少下载地址，或地址格式不受支持：%1").arg(file.path));
                return;
            }
            const auto directory = QDir(workspace->path()).filePath("requests/" + QString::number(sequence++));
            if (!QDir().mkpath(directory)) {
                failure(QCoreApplication::translate("InstallVersion", "无法创建下载临时目录，请检查写入权限。"));
                return;
            }
            auto transfer = std::make_shared<Transfer>();
            transfer->file = file;
            const auto fileName = QFileInfo(file.path).fileName();
            transfer->temporaryPath = QDir(directory).filePath(fileName);
            QStringList urls{file.url.toString(QUrl::FullyEncoded)};
            if (stage == Stage::LoaderChecksum || stage == Stage::LoaderArchive)
                for (const auto &alternate : loaderAlternates)
                    urls.append(alternate + (stage == Stage::LoaderChecksum ? ".sha1" : ""));
            if (owner && owner->approveSource &&
                std::any_of(urls.cbegin(), urls.cend(), [this](const QString &url) {
                    return !owner->approveSource(QUrl(url));
                })) {
                failure(tr("此下载来源不在批准的安装范围内。"));
                return;
            }
            // 登记会同步发出 taskAdded，接收方可能立即关闭安装器。
            // 保持工作区和安装锁直到拿到任务身份，并只撤销本次创建的任务。
            ++workers;
            transfer->task = manager->downloadFor(DownloadTask::Category::Game, urls, directory,
                                                  fileName, name + " · " + fileName);
            if (!guard) return;
            --workers;
            if (!transfer->task) {
                if (reported) cleanup();
                else failure(QCoreApplication::translate("InstallVersion", "无法创建安装所需的下载任务，请检查下载服务。"));
                return;
            }
            transfer->activity.start();
            transfers.insert(transfer->task.data(), transfer);
            timer.start();
            if (reported) {
                if (manager) manager->cancelTask(transfer->task);
                if (guard) inspect(transfer);
                return;
            }
            if (owner) emit owner->installationTaskAdded(name, transfer->task);
            if (!guard) return;
            inspect(transfer); // 支持 download() 返回之前已经完成的后端。
            if (!guard || reported) return;
        }
        if (cursor == queue.size() && transfers.isEmpty() && workers == 0) {
            if (stage == Stage::Pack) {
                succeed();
            } else if (stage == Stage::LoaderDependencies) {
                processLoader();
            } else if (stage == Stage::Core) {
                stage = Stage::Assets;
                background([root = root, path = assetIndexPath, cancel = cancelled] {
                    return assetFiles(root, path, cancel);
                }, [this](Result<QList<File>> files) {
                    if (reported) return;
                    if (!files) failure(files.error());
                    else acceptFiles(std::move(*files));
                });
            } else if (stage == Stage::Assets) {
                finalize();
            }
        }
    }

    void inspect(const std::shared_ptr<Transfer> &transfer) {
        if (transfer->verifying || !transfers.contains(transfer->task.data())) return;
        const auto state = transfer->task->state();
        const bool terminal = state == DownloadTask::State::Complete || state == DownloadTask::State::Failed || state == DownloadTask::State::Removed;
        if (reported) {
            if (terminal) transfers.remove(transfer->task.data());
            cleanup();
            return;
        }
        if (state == DownloadTask::State::Failed || state == DownloadTask::State::Removed) {
            transfers.remove(transfer->task.data());
            if (state == DownloadTask::State::Removed)
                failure(tr("已取消安装下载。"));
            else if (loaderType == GameInstaller::Rift && transfer->file.url.host() == "www.dimdev.org")
                failure(tr("Rift 历史依赖下载失败。请从可信的同版本安装中恢复此文件后重试。\n%1\n%2")
                        .arg(transfer->file.path, transfer->task->error()));
            else failure(QCoreApplication::translate("InstallVersion", "下载失败：%1。%2").arg(transfer->file.path, transfer->task->error()));
            return;
        }
        if (state != DownloadTask::State::Complete) {
            if (transfer->bytes != transfer->task->completedBytes() || transfer->task->excludesStallTimeout()) {
                transfer->bytes = transfer->task->completedBytes();
                transfer->activity.restart();
            } else if (transfer->activity.elapsed() > stallTimeoutMs) {
                failure(QCoreApplication::translate("InstallVersion", "下载已连续 3 分钟没有进度：%1").arg(transfer->file.path));
            }
            return;
        }
        transfer->verifying = true;
        const bool metadata = stage == Stage::Metadata;
        const auto completedStage = stage;
        const bool staging = metadata || stage == Stage::LoaderProfile || stage == Stage::LoaderChecksum || stage == Stage::LoaderArchive;
        background([root = staging ? QDir(workspace->path()) : root, source = transfer->temporaryPath,
                    file = transfer->file, cancel = cancelled, metadata, completedStage,
                    writeMode = transfer->file.kind == File::Kind::Client
                                    ? clientWrite : ClientWrite::Standard]() -> Result<void> {
            if ((completedStage == Stage::LoaderChecksum && QFileInfo(source).size() > 1024) ||
                (completedStage == Stage::LoaderArchive && QFileInfo(source).size() > 256LL * 1024 * 1024))
                return std::unexpected(QCoreApplication::translate("InstallVersion", "加载器安装包或校验文件过大。"));
            if ((metadata || completedStage == Stage::LoaderProfile) && QFileInfo(source).size() > 16 * 1024 * 1024)
                return std::unexpected(QCoreApplication::translate("InstallVersion", "游戏版本 JSON 文件超过 16 MiB。"));
            return promote(root, source, file, cancel, writeMode);
        }, [this, transfer, metadata, completedStage](Result<void> result) {
            transfers.remove(transfer->task.data());
            if (reported) return;
            if (!result) { failure(result.error()); return; }
            ++completed;
            notifyProgress();
            if (metadata) metadataReady(transfer->file.path);
            else if (completedStage == Stage::LoaderProfile) loaderProfileReady(transfer->file.path);
            else if (completedStage == Stage::LoaderChecksum) loaderChecksumReady(transfer->file.path);
            else if (completedStage == Stage::LoaderArchive) loaderArchiveReady();
            else pump();
        });
    }

    void getMetadata(Stage next, const QUrl &url, const QString &fileName, const QString &hash = {}) {
        stage = next;
        File file;
        file.path = QDir(workspace->path()).filePath(fileName);
        file.url = url;
        file.sha1 = hash;
        queue = {file};
        cursor = 0;
        ++total;
        notifyProgress();
        pump();
    }

    void loaderChecksumReady(const QString &path) {
        QFile input(path);
        if (!input.open(QIODevice::ReadOnly)) { failure(QCoreApplication::translate("InstallVersion", "无法读取加载器安装包的校验值。")); return; }
        const auto hash = QString::fromLatin1(input.readAll()).trimmed().section(' ', 0, 0);
        if (!validHash(hash)) { failure(QCoreApplication::translate("InstallVersion", "官方提供的加载器安装包 SHA-1 校验值无效。")); return; }
        getMetadata(Stage::LoaderArchive, loaderUrl, "installer.jar", hash);
    }

    void loaderArchiveReady() {
        const auto extracted = QDir(workspace->path()).filePath("extracted");
        const auto java = loaderType == GameInstaller::OptiFine
            ? ForgeInstall::javaExecutable(loaderJava, loaderBase->appContext.get(),
                std::max(8, loaderBase->requiredJavaMajorVersion())) : QString{};
        const auto client = loaderBase->resolvedJson()["downloads"].toObject()["client"].toObject();
        background([archive = loaderArchive, extracted, minecraft = loaderBase->spec.minecraftVersion,
                    type = loaderType, id = loaderId, url = loaderUrl, lite = liteBuild,
                    clientPath = loaderClient, client, java, cancel = cancelled]() -> Result<ForgeInstall::Package> {
            if (type == GameInstaller::LiteLoader)
                return LegacyLoaders::litePackage(archive, id, url, lite);
            if (type == GameInstaller::Rift)
                return LegacyLoaders::riftPackage(archive, minecraft, id, url);
            if (type == GameInstaller::OptiFine) {
                File expected;
                expected.sha1 = client["sha1"].toString();
                expected.size = client["size"].toInteger(-1);
                auto valid = verified(clientPath, expected, cancel);
                if (!valid || !*valid || expected.sha1.isEmpty())
                    return std::unexpected(tr("请先修复原版客户端文件。"));
                return LegacyLoaders::optifinePackage(archive, extracted, minecraft, id, java, clientPath, cancel);
            }
            auto package = ForgeInstall::unpack(archive, extracted, minecraft, type != GameInstaller::Forge, cancel);
            if (package && type == GameInstaller::CleanroomLoader) {
                const auto &profile = package->profile;
                const auto artifact = "com.cleanroommc:cleanroom:" + id;
                const auto path = profile["path"].toString();
                if ((path != artifact && path != artifact + ":universal") ||
                    (profile.contains("cleanroomVersion") && profile["cleanroomVersion"] != id))
                    return std::unexpected(tr("Cleanroom 安装包与所选版本不匹配。"));
                const int minimum = profile["java"].toObject()["minimum"].toInt();
                if (minimum > package->launch["javaVersion"].toObject()["majorVersion"].toInt())
                    package->launch.insert("javaVersion", QJsonObject{{"majorVersion", minimum}});
            }
            return package;
        }, [this](Result<ForgeInstall::Package> package) {
            if (reported) return;
            if (!package) { failure(package.error()); return; }
            loaderPackage = std::move(*package);
            buildLoaderPlan();
        });
    }

    static Result<void> saveStage(const QString &path, const QJsonObject &json) {
        if (!QDir().mkpath(QFileInfo(path).absolutePath())) return std::unexpected(QCoreApplication::translate("InstallVersion", "无法创建保存加载器版本信息的临时目录。"));
        QSaveFile output(path);
        const auto bytes = QJsonDocument(json).toJson();
        if (!output.open(QIODevice::WriteOnly) || output.write(bytes) != bytes.size() || !output.commit())
            return std::unexpected(QCoreApplication::translate("InstallVersion", "无法保存加载器版本信息的临时文件。"));
        return {};
    }

    void buildLoaderPlan() {
        const auto stageRoot = QDir(QDir(workspace->path()).filePath("game"));
        const auto parent = name == "_zml_vanilla" ? QStringLiteral("_zml_parent") : QStringLiteral("_zml_vanilla");
        auto base = loaderBase->resolvedJson();
        // 完整 Cleanroom 清单自带 LWJGL 3 等替代库，不能同时继承旧版 LWJGL 2。
        if (loaderType == GameInstaller::CleanroomLoader && !loaderPackage.launch.contains("inheritsFrom") &&
            loaderPackage.launch["downloads"].toObject().contains("client"))
            base.remove("libraries");
        auto saved = saveStage(stageRoot.filePath("versions/" + parent + '/' + parent + ".json"), base);
        if (!saved) { failure(saved.error()); return; }
        auto launch = loaderPackage.launch;
        launch.insert("inheritsFrom", parent);
        // 客户端 JAR 保持原版目标，加载器只能改变启动信息及依赖。
        launch.remove("downloads");
        launch.insert("jar", loaderBase->resolvedJson()["jar"]);
        const auto target = stageRoot.filePath("versions/" + name + '/' + name + ".json");
        saved = saveStage(target, launch);
        if (!saved) { failure(saved.error()); return; }
        QString field;
        switch (loaderType) {
        case GameInstaller::Forge: field = "forgeVersion"; break;
        case GameInstaller::NeoForge: field = "neoforgeVersion"; break;
        case GameInstaller::CleanroomLoader: field = "cleanroomLoaderVersion"; break;
        case GameInstaller::Fabric: field = "fabricVersion"; break;
        case GameInstaller::Quilt: field = "quiltVersion"; break;
        case GameInstaller::LiteLoader: field = "liteloaderVersion"; break;
        case GameInstaller::Rift: field = "riftVersion"; break;
        case GameInstaller::OptiFine: field = "optifineVersion"; break;
        default: failure(tr("无效的加载器类型。")); return;
        }
        loaderConfiguration = {{"minecraftVersion", loaderBase->spec.minecraftVersion}, {field, loaderId}};
        saved = saveStage(QFileInfo(target).dir().filePath("zml/version.json"), loaderConfiguration);
        if (!saved) { failure(saved.error()); return; }
        version.directory = QFileInfo(target).dir();
        version.config.clear();
        auto loaded = version.loadJson();
        if (!loaded) { failure(loaded.error().message); return; }
        auto flattened = version.resolvedJson();
        saved = saveStage(target, flattened);
        if (!saved) { failure(saved.error()); return; }
        loaded = version.loadJson();
        if (!loaded) { failure(loaded.error().message); return; }
        sourceJson = QJsonDocument(flattened).toJson();
        if (loaderType == GameInstaller::Fabric || loaderType == GameInstaller::Quilt) { startCore(); return; }
        const auto runtime = version.installationPlan(root);
        if (!runtime) { failure(runtime.error().message); return; }
        loaderRuntimeFiles = runtime->files;
        for (auto &file : loaderRuntimeFiles) if (file.kind == File::Kind::Client) file.path = loaderClient;
        processorContext = {stageRoot, loaderArchive, loaderPackage.extracted,
            stageRoot.filePath("vanilla-client.jar"), loaderBase->spec.minecraftVersion, loaderPackage.profile};
        const auto generated = ForgeInstall::generatedPaths(processorContext);
        if (!generated) { failure(generated.error()); return; }
        auto dependencies = loaderRuntimeFiles;
        dependencies.removeIf([&](const File &file) {
            const auto staged = stageRoot.filePath(root.relativeFilePath(file.path));
            return generated->contains(staged);
        });
        // 处理器依赖仍交给 Version::installationPlan 筛选，不另造平台规则。
        QJsonObject processorJson{{"id", "_zml_processors"}, {"mainClass", "unused"},
                                  {"libraries", loaderPackage.profile.value("libraries").toArray()}};
        const auto processorPath = stageRoot.filePath("versions/_zml_processors/_zml_processors.json");
        saved = saveStage(processorPath, processorJson);
        if (!saved) { failure(saved.error()); return; }
        Version tools(loaderBase->appContext.get());
        tools.directory = QFileInfo(processorPath).dir();
        loaded = tools.loadJson();
        if (!loaded) { failure(loaded.error().message); return; }
        auto toolsPlan = tools.installationPlan(root);
        if (!toolsPlan) { failure(toolsPlan.error().message); return; }
        for (const auto &file : toolsPlan->files)
            if ((file.kind == File::Kind::Library || file.kind == File::Kind::Native) &&
                !generated->contains(stageRoot.filePath(root.relativeFilePath(file.path)))) dependencies.append(file);
        auto mappings = ForgeInstall::mappingFiles(processorContext, loaderBase->resolvedJson()["downloads"].toObject(), root);
        if (!mappings) { failure(mappings.error()); return; }
        dependencies.append(*mappings);
        stage = Stage::LoaderDependencies;
        // 内嵌 Maven/universal 文件先校验并发布为可复用缓存，再按统一计划下载其余文件。
        background([root = root, dependencies, package = loaderPackage, cancel = cancelled]() -> Result<void> {
            QString legacyPath;
            if (!package.legacyArtifact.isEmpty()) {
                auto path = ForgeInstall::artifactPath(package.legacyArtifact);
                if (!path) return std::unexpected(path.error());
                legacyPath = "libraries/" + *path;
            }
            for (const auto &file : dependencies) {
                const auto relative = root.relativeFilePath(file.path);
                if (!relative.startsWith("libraries/")) continue;
                auto embedded = QDir(package.extracted).filePath("maven/" + relative.mid(10));
                if (relative == legacyPath) {
                    if (identity(package.legacyFile) == identity(file.path)) continue;
                    embedded = package.legacyFile;
                }
                if (package.extracted.isEmpty() && relative != legacyPath) continue;
                if (!QFileInfo::exists(embedded)) continue;
                auto result = promote(root, embedded, file, cancel);
                if (!result) return result;
            }
            return {};
        }, [this, dependencies](Result<void> result) {
            if (reported) return;
            if (!result) { failure(result.error()); return; }
            acceptFiles(dependencies);
        });
    }

    void processLoader() {
        stage = Stage::LoaderProcessing;
        const auto processors = loaderPackage.profile["processors"].toArray();
        if (processors.isEmpty()) { startCore(); return; }
        bool needsJava = false;
        for (const auto &entry : processors) {
            const auto p = entry.toObject();
            if ((!p.contains("sides") || p["sides"].toArray().contains("client")) &&
                !p["args"].toArray().contains("DOWNLOAD_MOJMAPS")) needsJava = true;
        }
        const auto minimumJava = std::max(8, loaderBase->requiredJavaMajorVersion());
        const auto java = needsJava ? ForgeInstall::javaExecutable(loaderJava, loaderBase->appContext.get(), minimumJava)
                                    : QString{};
        if (needsJava && java.isEmpty()) {
            failure(tr("安装此加载器需要 Java %1 或更高版本。请在「设置 → Java 运行时」中添加或安装兼容的 Java，然后重试。")
                        .arg(minimumJava));
            return;
        }
        const auto files = knownPaths.values();
        background([root = root, files, runtime = loaderRuntimeFiles, context = processorContext,
                    client = loaderClient, java, cancel = cancelled]() -> Result<void> {
            for (const auto &file : files) {
                const auto relative = root.relativeFilePath(file.path);
                if (!relative.startsWith("libraries/")) continue;
                const auto target = context.root.filePath(relative);
                if (!QDir().mkpath(QFileInfo(target).absolutePath()) || !QFile::copy(file.path, target))
                    return std::unexpected(QCoreApplication::translate("InstallVersion", "无法准备安装加载器所需的依赖文件：%1").arg(file.path));
            }
            if (!QFile::copy(client, context.minecraftJar))
                return std::unexpected(QCoreApplication::translate("InstallVersion", "无法准备原版 Minecraft 客户端 JAR 文件。"));
            auto result = ForgeInstall::runProcessors(context, java, cancel);
            if (!result) return result;
            // 先验证处理器生成的运行依赖，再发布所有生成的库文件；不发布失败的产物。
            for (const auto &file : runtime) {
                const auto relative = root.relativeFilePath(file.path);
                if (!relative.startsWith("libraries/")) continue;
                auto checked = verified(context.root.filePath(relative), file, cancel);
                if (!checked || !*checked) return std::unexpected(QCoreApplication::translate("InstallVersion", "安装程序生成的依赖文件未通过校验：%1").arg(file.path));
            }
            QDirIterator iterator(context.root.filePath("libraries"), QDir::Files | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
            while (iterator.hasNext()) {
                const auto source = iterator.next();
                const auto relative = context.root.relativeFilePath(source);
                File file;
                file.path = root.filePath(relative);
                auto publish = promote(root, source, file, cancel);
                if (!publish) return publish;
            }
            return {};
        }, [this](Result<void> result) {
            if (reported) return;
            if (!result) { failure(result.error()); return; }
            startCore();
        });
    }

    void loaderProfileReady(const QString &path) {
        QFile input(path);
        if (!input.open(QIODevice::ReadOnly)) { failure(tr("无法读取加载器配置。")); return; }
        const auto document = QJsonDocument::fromJson(input.readAll());
        const auto &mc = loaderBase->spec.minecraftVersion;
        if (loaderType == GameInstaller::LiteLoader) {
            const auto build = LegacyLoaders::findLiteBuild(document.object(), mc, loaderId);
            if (!build) { failure(build.error()); return; }
            liteBuild = build->first;
            loaderUrl = build->second;
            const auto relative = ForgeInstall::artifactPath("com.mumfrey:liteloader:" + loaderId);
            if (!relative) { failure(relative.error()); return; }
            const auto cached = root.filePath("libraries/" + *relative);
            if (auto safe = destination(root, cached, false); !safe) { failure(safe.error()); return; }
            // 历史构建在镜像中可能只剩最新别名。已有同版本 JAR 也必须通过清单和入口检查。
            background([cached, id = loaderId, url = loaderUrl, build = liteBuild] {
                return LegacyLoaders::litePackage(cached, id, url, build);
            }, [this](Result<ForgeInstall::Package> local) {
                if (reported) return;
                if (!local) { getMetadata(Stage::LoaderArchive, loaderUrl, "installer.jar"); return; }
                loaderPackage = std::move(*local);
                buildLoaderPlan();
            });
            return;
        }
        auto profile = document.object();
        const bool quilt = loaderType == GameInstaller::Quilt;
        const QString prefix = quilt ? "quilt-loader-" : "fabric-loader-";
        const auto libraries = profile["libraries"].toArray();
        const auto mainClass = profile["mainClass"].toString();
        if (mainClass.isEmpty() || !profile["libraries"].isArray() ||
            profile["inheritsFrom"] != mc || profile["id"] != prefix + loaderId + '-' + mc ||
            (quilt && (!mainClass.startsWith("org.quiltmc.loader.") || !mainClass.endsWith(".KnotClient") ||
                       std::none_of(libraries.cbegin(), libraries.cend(), [&](const auto &lib) {
                           return lib.toObject()["name"] == "org.quiltmc:quilt-loader:" + loaderId;
                       })))) {
            failure(tr("%1 配置无效或与所选版本不匹配。").arg(quilt ? "Quilt" : "Fabric"));
            return;
        }
        profile.insert("id", name);
        loaderPackage.launch = profile;
        buildLoaderPlan();
    }

    void metadataReady(const QString &path) {
        QFile input(path);
        if (!input.open(QIODevice::ReadOnly)) { failure(QCoreApplication::translate("InstallVersion", "无法读取下载的游戏版本 JSON 文件。")); return; }
        sourceJson = input.readAll();
        const auto document = QJsonDocument::fromJson(sourceJson);
        if (!document.isObject() || document.object()["id"] != expectedId || document.object().contains("inheritsFrom")) {
            failure(QCoreApplication::translate("InstallVersion", "下载的版本 JSON 与所选原版游戏不匹配，请刷新版本列表。"));
            return;
        }
        version.directory = QFileInfo(path).dir();
        const auto loaded = version.loadJson();
        if (!loaded) { failure(loaded.error().path + ": " + loaded.error().message); return; }
        startCore();
    }

    void finalize() {
        if (targetVersion && !loaderBase && owner && owner->approveRepair &&
            !owner->approveRepair(version)) {
            failure(tr("版本信息已变化，修复计划已失效。"));
            return;
        }
        stage = Stage::Publishing;
        background([root = root, name = name, base = version.spec.minecraftVersion,
                    managed = managed, json = sourceJson, cancel = cancelled, loader = loaderConfiguration] {
            return publishVersion(root, name, base, managed, json, cancel, loader);
        }, [this](Result<void> result) {
            if (reported) return;
            if (!result) { failure(result.error()); return; }
            if (targetVersion) {
                if (loaderBase) {
                    version.directory = QDir(root.absoluteFilePath("versions/" + name));
                    version.config = version.directory.filePath("zml/version.json");
                    const auto loaded = version.loadJson();
                    if (!loaded) { failure(loaded.error().message); return; }
                }
                version.spec.managed = managed;
                version.IsManaged = managed;
                version.config = root.absoluteFilePath("versions/" + name + "/zml/version.json");
                *targetVersion = version;
            }
            notifyProgress();
            succeed();
        });
    }

    void succeed() {
        reported = true;
        if (lock) lock->unlock();
        if (owner) {
            if (owner->activeInstallation == this) owner->activeInstallation.clear();
            emit owner->installationFinished(name);
        }
    }
};

void GameInstaller::downloadModpack(const DotMinecraft &minecraft, std::shared_ptr<Modpack> pack) {
    const QString id = pack && pack->updateManifest.value("source") == "curseforge" ? "CurseForge" : "Modrinth";
    if (!pack || isInstalling()) {
        QTimer::singleShot(0, this, [this, id] { emit installationFailed(id, tr("整合包无效或安装器忙。")); });
        return;
    }
    auto *operation = new GameInstallOperation(*this, minecraft, id, false);
    activeInstallation = operation;
    QTimer::singleShot(0, operation, [operation, pack] { operation->startPack(pack); });
}

void GameInstaller::installVanilla(DotMinecraft &minecraft, const VanillaVersion &source,
                                    const QString &versionName, bool managed) {
    if (isInstalling() || !minecraft.dotMinecraftDirectory.isAbsolute() || !identifier(versionName)) {
        QTimer::singleShot(0, this, [this, versionName] {
            emit installationFailed(versionName, QCoreApplication::translate("InstallVersion", "另一项安装尚未完成，或游戏目录、版本名称无效。请检查后重试。"));
        });
        return;
    }
    auto *operation = new GameInstallOperation(*this, minecraft, versionName, managed);
    activeInstallation = operation;
    QTimer::singleShot(0, operation, [operation, source] { operation->startVanilla(source); });
}

void GameInstaller::installJson(DotMinecraft &minecraft, Version &version, bool managed) {
    const auto name = version.directory.dirName();
    const auto expected = minecraft.dotMinecraftDirectory.absoluteFilePath("versions/" + name);
    if (isInstalling() || !minecraft.dotMinecraftDirectory.isAbsolute() || !version.directory.isAbsolute() ||
        !identifier(name) || identity(version.directory.absolutePath()) != identity(expected)) {
        QTimer::singleShot(0, this, [this, name] {
            emit installationFailed(name, QCoreApplication::translate("InstallVersion", "另一项安装尚未完成，或所选版本不在此游戏目录的 versions 文件夹中。"));
        });
        return;
    }
    auto *operation = new GameInstallOperation(*this, minecraft, name, managed);
    activeInstallation = operation;
    QTimer::singleShot(0, operation, [operation, source = version, &version] { operation->startJson(source, version); });
}

void GameInstaller::installLoader(DotMinecraft &minecraft, Version &version, ManifestType type,
                                  const QString &loaderVersion, bool managed) {
    const auto name = version.directory.dirName();
    if (isInstalling() || !minecraft.dotMinecraftDirectory.isAbsolute() || !version.directory.isAbsolute() ||
        !identifier(name) || identity(version.directory.absolutePath()) != identity(minecraft.dotMinecraftDirectory.absoluteFilePath("versions/" + name))) {
        QTimer::singleShot(0, this, [this, name] { emit installationFailed(name, QCoreApplication::translate("InstallVersion", "另一项安装尚未完成，或目标版本无法安装此加载器。")); });
        return;
    }
    auto *operation = new GameInstallOperation(*this, minecraft, name, managed);
    activeInstallation = operation;
    QTimer::singleShot(0, operation, [operation, source = version, &version, loaderVersion, type,
                                      java = javaHome, localInstaller = optifineInstaller] {
        operation->startLoader(source, version, loaderVersion, type, java, localInstaller);
    });
}

void GameInstaller::installForge(DotMinecraft &minecraft, Version &version, const QString &loaderVersion, bool managed) {
    installLoader(minecraft, version, Forge, loaderVersion, managed);
}

void GameInstaller::installNeoForge(DotMinecraft &minecraft, Version &version, const QString &loaderVersion, bool managed) {
    installLoader(minecraft, version, NeoForge, loaderVersion, managed);
}

void GameInstaller::installFabric(DotMinecraft &minecraft, Version &version, const QString &loaderVersion, bool managed) {
    installLoader(minecraft, version, Fabric, loaderVersion, managed);
}

void GameInstaller::installQuilt(DotMinecraft &minecraft, Version &version, const QString &loaderVersion, bool managed) {
    installLoader(minecraft, version, Quilt, loaderVersion, managed);
}

void GameInstaller::installRift(DotMinecraft &minecraft, Version &version, const QString &loaderVersion, bool managed) {
    installLoader(minecraft, version, Rift, loaderVersion, managed);
}

void GameInstaller::installCleanroomLoader(DotMinecraft &minecraft, Version &version, const QString &loaderVersion, bool managed) {
    installLoader(minecraft, version, CleanroomLoader, loaderVersion, managed);
}

void GameInstaller::installLiteLoader(DotMinecraft &minecraft, Version &version, const QString &loaderVersion, bool managed) {
    installLoader(minecraft, version, LiteLoader, loaderVersion, managed);
}

void GameInstaller::installOptiFine(DotMinecraft &minecraft, Version &version, const QString &loaderVersion, bool managed) {
    installLoader(minecraft, version, OptiFine, loaderVersion, managed);
}
