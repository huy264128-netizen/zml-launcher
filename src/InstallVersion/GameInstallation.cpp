#include "InstallVersion/GameInstaller.hpp"
#include "Download/DownloadManager.hpp"
#include "GameInstance/dotMinecraft.hpp"
#include "ForgeInstaller_p.hpp"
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
#include <QTimer>
#include <QtConcurrentRun>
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
        return std::unexpected(QStringLiteral("Invalid installation path: %1").arg(path));
    for (const auto &part : parts)
        if (part.isEmpty() || part == "." || part == "..")
            return std::unexpected(QStringLiteral("Installation path escapes its root: %1").arg(path));
    QDir current(root.absolutePath());
    for (qsizetype i = 0; i < parts.size(); ++i) {
        const auto target = current.absoluteFilePath(parts[i]);
        const QFileInfo entry(target);
        const bool parent = i + 1 < parts.size();
        if (entry.isSymLink() || entry.isJunction() || (entry.exists() && (parent ? !entry.isDir() : !entry.isFile())))
            return std::unexpected(QStringLiteral("Installation path contains a link or incompatible entry: %1").arg(target));
        if (parent && create && !current.mkpath(parts[i]))
            return std::unexpected(QStringLiteral("Cannot create installation directory: %1").arg(target));
        current = QDir(target);
    }
    return {};
}

Result<bool> verified(const QString &path, const File &expected, const Cancel &cancelled) {
    if (*cancelled) return std::unexpected(QStringLiteral("Installation was interrupted"));
    const QFileInfo info(path);
    if (!info.isFile() || info.isSymLink()) return false;
    if (expected.size >= 0 && info.size() != expected.size) return false;
    if (expected.size < 0 && expected.sha1.isEmpty() && info.size() == 0) return false;
    QFile input(path);
    if (!input.open(QIODevice::ReadOnly)) return false;
    if (!expected.sha1.isEmpty()) {
        QCryptographicHash hash(QCryptographicHash::Sha1);
        while (!input.atEnd()) {
            if (*cancelled) return std::unexpected(QStringLiteral("Installation was interrupted"));
            const auto bytes = input.read(1024 * 1024);
            if (input.error() != QFileDevice::NoError) return false;
            hash.addData(bytes);
        }
        return hash.result().toHex() == expected.sha1.toLatin1().toLower();
    }
    return true;
}

Result<void> promote(const QDir &root, const QString &source, const File &file, const Cancel &cancelled) {
    auto check = verified(source, file, cancelled);
    if (!check) return std::unexpected(check.error());
    if (!*check)
        return std::unexpected(QStringLiteral("Downloaded file failed size/SHA-1 verification: %1").arg(file.path));
    auto safe = destination(root, file.path, true);
    if (!safe) return safe;
    QFile input(source);
    QSaveFile output(file.path);
    if (!input.open(QIODevice::ReadOnly) || !output.open(QIODevice::WriteOnly))
        return std::unexpected(QStringLiteral("Cannot publish downloaded file: %1").arg(file.path));
    while (!input.atEnd()) {
        if (*cancelled) return std::unexpected(QStringLiteral("Installation was interrupted"));
        const auto bytes = input.read(1024 * 1024);
        if (input.error() != QFileDevice::NoError || output.write(bytes) != bytes.size())
            return std::unexpected(QStringLiteral("Cannot copy downloaded file: %1").arg(file.path));
    }
    if (*cancelled || !output.commit())
        return std::unexpected(QStringLiteral("Cannot commit downloaded file: %1").arg(file.path));
    return {};
}

struct CacheCheck { QList<File> missing; qint64 valid = 0; };
Result<CacheCheck> checkCache(const QDir &root, const QList<File> &files, const Cancel &cancelled) {
    CacheCheck result;
    for (const auto &file : files) {
        if (auto safe = destination(root, file.path, false); !safe)
            return std::unexpected(safe.error());
        auto check = verified(file.path, file, cancelled);
        if (!check) return std::unexpected(check.error());
        if (*check) ++result.valid;
        else result.missing.append(file);
    }
    return result;
}

Result<QList<File>> assetFiles(const QDir &root, const QString &path, const Cancel &cancelled) {
    QList<File> result;
    if (path.isEmpty()) return result;
    QFile input(path);
    if (!input.open(QIODevice::ReadOnly) || input.size() > 64 * 1024 * 1024)
        return std::unexpected(QStringLiteral("Cannot read asset index or index exceeds 64 MiB: %1").arg(path));
    QJsonParseError error;
    const auto document = QJsonDocument::fromJson(input.readAll(), &error);
    if (error.error != QJsonParseError::NoError || !document.isObject() || !document.object()["objects"].isObject())
        return std::unexpected(QStringLiteral("Invalid asset index: %1").arg(path));
    for (const auto &key : {"virtual", "map_to_resources"})
        if (document.object().contains(key) && !document.object()[key].isBool())
            return std::unexpected(QStringLiteral("Invalid legacy asset mapping flag: %1").arg(path));
    const auto objects = document.object()["objects"].toObject();
    for (auto i = objects.begin(); i != objects.end(); ++i) {
        if (*cancelled) return std::unexpected(QStringLiteral("Installation was interrupted"));
        const auto object = i.value().toObject();
        const auto hash = object["hash"].toString().toLower();
        const auto size = object["size"].toInteger(-1);
        const auto name = i.key();
        if (name.isEmpty() || QDir::isAbsolutePath(name) || name.contains('\\') || name.contains(':') ||
            name.contains(QChar::Null) || name.split('/').contains("..") || name.split('/').contains(".") ||
            !validHash(hash) || !object["size"].isDouble() || size < 0 || object["size"].toDouble() != double(size))
            return std::unexpected(QStringLiteral("Invalid asset object in index: %1").arg(path));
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
            return std::unexpected(QStringLiteral("Cannot read version configuration: %1").arg(configPath));
        const auto document = QJsonDocument::fromJson(input.readAll());
        if (!document.isObject())
            return std::unexpected(QStringLiteral("Invalid version configuration: %1").arg(configPath));
        configuration = document.object();
    }
    for (auto it = loader.begin(); it != loader.end(); ++it) configuration.insert(it.key(), it.value());
    configuration.insert("managed", managed);
    configuration.insert("minecraftVersion", baseId);
    const auto configBytes = QJsonDocument(configuration).toJson();
    QSaveFile config(configPath);
    if (!config.open(QIODevice::WriteOnly) || config.write(configBytes) != configBytes.size())
        return std::unexpected(QStringLiteral("Cannot save version configuration: %1").arg(configPath));
    std::unique_ptr<QSaveFile> manifest;
    if (!json.isEmpty()) {
        const auto path = root.absoluteFilePath("versions/" + versionName + '/' + versionName + ".json");
        if (auto safe = destination(root, path, true); !safe) return safe;
        manifest = std::make_unique<QSaveFile>(path);
        if (!manifest->open(QIODevice::WriteOnly) || manifest->write(json) != json.size())
            return std::unexpected(QStringLiteral("Cannot save version JSON: %1").arg(path));
    }
    if (*cancelled || !config.commit())
        return std::unexpected(QStringLiteral("Cannot commit version configuration: %1").arg(configPath));
    if (manifest && (*cancelled || !manifest->commit()))
        return std::unexpected(QStringLiteral("Cannot commit version JSON: %1").arg(manifest->fileName()));
    return {};
}
}

// 下载管理器持有操作，确保安装器提前销毁或失败后，在途下载仍有有效的临时目录。
class GameInstallOperation final : public QObject {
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
        connect(&owner, &QObject::destroyed, this, [this] { failure(QStringLiteral("Installer was destroyed")); });
        connect(manager, &QObject::destroyed, this, [this] { failure(QStringLiteral("Download manager was destroyed")); });
    }
    ~GameInstallOperation() override { *cancelled = true; }

    void startVanilla(const VanillaVersion &source) {
        if (!begin()) return;
        if (!identifier(source.id) || !validUrl(source.url) || (!source.sha1.isEmpty() && !validHash(source.sha1))) {
            failure(QStringLiteral("Invalid vanilla version source"));
            return;
        }
        const auto existingPath = root.filePath("versions/" + name + '/' + name + ".json");
        if (QFileInfo::exists(existingPath)) {
            QFile input(existingPath);
            if (!input.open(QIODevice::ReadOnly) || input.size() > 16 * 1024 * 1024) {
                failure(QStringLiteral("Cannot inspect existing version JSON: %1").arg(existingPath));
                return;
            }
            const auto existing = QJsonDocument::fromJson(input.readAll()).object();
            if (!existing.isEmpty() && (existing["id"] != source.id || existing.contains("inheritsFrom"))) {
                failure(QStringLiteral("Target name belongs to a different version: %1").arg(existingPath));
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
        targetVersion = &target;
        version = source;
        version.directory = QDir(root.absoluteFilePath("versions/" + name));
        const auto loaded = version.loadJson();
        if (!loaded) {
            failure(loaded.error().path + ": " + loaded.error().message);
            return;
        }
        startCore();
    }

    void startLoader(const Version &source, Version &target, const QString &loaderVersion, bool neo,
                     const QString &java) {
        if (!begin()) return;
        targetVersion = &target;
        version = source;
        version.directory = QDir(root.absoluteFilePath("versions/" + name));
        version.config = version.directory.filePath("zml/version.json");
        const auto loaded = version.loadJson();
        if (!loaded) { failure(loaded.error().message); return; }
        const auto &spec = version.spec;
        if (!spec.forgeVersion.isEmpty() || !spec.neoforgeVersion.isEmpty() || !spec.fabricVersion.isEmpty() ||
            !spec.optifineVersion.isEmpty() || !spec.liteloaderVersion.isEmpty() || !spec.riftVersion.isEmpty() ||
            !spec.cleanroomLoaderVersion.isEmpty()) {
            failure(QStringLiteral("Install Forge/NeoForge into a clean vanilla target; a loader is already present"));
            return;
        }
        loaderBase = version;
        loaderNeo = neo;
        loaderId = loaderVersion;
        loaderJava = java;
        auto raw = loaderVersion;
        if (!neo || spec.minecraftVersion == "1.20.1") {
            if (raw.startsWith(spec.minecraftVersion + '-')) loaderId = raw.mid(spec.minecraftVersion.size() + 1);
            else raw = spec.minecraftVersion + '-' + raw;
        }
        if (!identifier(loaderVersion) || !identifier(spec.minecraftVersion)) { failure(QStringLiteral("Invalid loader version")); return; }
        const QString repository = neo ? QStringLiteral("https://maven.neoforged.net/releases/") : QStringLiteral("https://maven.minecraftforge.net/");
        const QString artifact = neo ? (spec.minecraftVersion == "1.20.1" ? QStringLiteral("forge") : QStringLiteral("neoforge")) : QStringLiteral("forge");
        const QString group = neo ? QStringLiteral("net/neoforged/") : QStringLiteral("net/minecraftforge/");
        loaderUrl = QUrl(repository + group + artifact + '/' + raw + '/' + artifact + '-' + raw + "-installer.jar");
        loaderAlternates.clear();
        if (neo && spec.minecraftVersion == "1.20.1")
            loaderAlternates.append(repository + group + artifact + '/' + loaderId + '/' + artifact + '-' + loaderId + "-installer.jar");
        loaderArchive = QDir(workspace->path()).filePath("installer.jar");
        stage = Stage::LoaderChecksum;
        File checksum;
        checksum.path = QDir(workspace->path()).filePath("installer.sha1");
        checksum.url = QUrl(loaderUrl.toString() + ".sha1");
        queue = {checksum};
        total = 1;
        notifyProgress();
        pump();
    }

    void startFabric(const Version &source, Version &target, const QString &loaderVersion) {
        if (!begin()) return;
        targetVersion = &target;
        version = source;
        version.directory = QDir(root.absoluteFilePath("versions/" + name));
        version.config = version.directory.filePath("zml/version.json");
        const auto loaded = version.loadJson();
        if (!loaded) { failure(loaded.error().message); return; }
        const auto &spec = version.spec;
        if (!spec.forgeVersion.isEmpty() || !spec.neoforgeVersion.isEmpty() || !spec.fabricVersion.isEmpty() ||
            !spec.optifineVersion.isEmpty() || !spec.liteloaderVersion.isEmpty() || !spec.riftVersion.isEmpty() ||
            !spec.cleanroomLoaderVersion.isEmpty()) {
            failure(QStringLiteral("Install Fabric into a clean vanilla target; a loader is already present"));
            return;
        }
        if (!identifier(loaderVersion) || !identifier(spec.minecraftVersion)) {
            failure(QStringLiteral("Invalid Fabric loader or Minecraft version"));
            return;
        }
        loaderBase = version;
        loaderId = loaderVersion;
        const auto encodedMc = QString::fromLatin1(QUrl::toPercentEncoding(spec.minecraftVersion));
        const auto encodedLoader = QString::fromLatin1(QUrl::toPercentEncoding(loaderVersion));
        stage = Stage::FabricProfile;
        File profile;
        profile.path = QDir(workspace->path()).filePath("fabric-profile.json");
        profile.url = QUrl(QStringLiteral("https://meta.fabricmc.net/v2/versions/loader/%1/%2/profile/json")
                               .arg(encodedMc, encodedLoader));
        queue = {profile};
        total = 1;
        notifyProgress();
        pump();
    }

private:
    enum class Stage { Metadata, FabricProfile, LoaderChecksum, LoaderArchive, LoaderDependencies, LoaderProcessing, Core, Assets, Publishing } stage = Stage::Metadata;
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
    bool loaderNeo = false;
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
            failure(QStringLiteral("Invalid version name or cannot create installation directories"));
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
            failure(QStringLiteral("Another installation is using this game directory"));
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
        watcher->setFuture(QtConcurrent::run([work = std::move(work), lease = workspace]() mutable { return work(); }));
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
        QList<File> unique;
        for (const auto &file : files) {
            if ((!file.sha1.isEmpty() && !validHash(file.sha1)) || file.size < -1) {
                failure(QStringLiteral("Invalid download checksum or size: %1").arg(file.path));
                return;
            }
            const auto key = identity(file.path);
            if (const auto previous = knownPaths.constFind(key); previous != knownPaths.cend()) {
                if (previous->sha1.compare(file.sha1, Qt::CaseInsensitive) != 0 || previous->size != file.size) {
                    failure(QStringLiteral("Conflicting download metadata for one path: %1").arg(file.path));
                    return;
                }
                continue;
            }
            knownPaths.insert(key, file);
            unique.append(file);
        }
        total += unique.size();
        notifyProgress();
        background([root = root, files = std::move(unique), cancel = cancelled] {
            return checkCache(root, files, cancel);
        }, [this](Result<CacheCheck> result) {
            if (reported) return;
            if (!result) { failure(result.error()); return; }
            completed += result->valid;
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
                failure(QStringLiteral("Missing or unsupported download URL: %1").arg(file.path));
                return;
            }
            const auto directory = QDir(workspace->path()).filePath("requests/" + QString::number(sequence++));
            if (!QDir().mkpath(directory)) {
                failure(QStringLiteral("Cannot create download staging directory"));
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
            transfer->task = manager->download(urls, directory, fileName);
            if (!guard) return;
            if (!transfer->task) { failure(QStringLiteral("DownloadManager did not create an installation task")); return; }
            transfer->activity.start();
            transfers.insert(transfer->task.data(), transfer);
            timer.start();
            if (owner) emit owner->installationTaskAdded(name, transfer->task);
            if (!guard) return;
            inspect(transfer); // 支持 download() 返回之前已经完成的后端。
            if (!guard || reported) return;
        }
        if (cursor == queue.size() && transfers.isEmpty() && workers == 0) {
            if (stage == Stage::LoaderDependencies) {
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
            failure(QStringLiteral("Download failed: %1: %2").arg(transfer->file.path, transfer->task->error()));
            return;
        }
        if (state != DownloadTask::State::Complete) {
            if (transfer->bytes != transfer->task->completedBytes() || state == DownloadTask::State::Paused) {
                transfer->bytes = transfer->task->completedBytes();
                transfer->activity.restart();
            } else if (transfer->activity.elapsed() > stallTimeoutMs) {
                failure(QStringLiteral("Download stalled for three minutes: %1").arg(transfer->file.path));
            }
            return;
        }
        transfer->verifying = true;
        const bool metadata = stage == Stage::Metadata;
        const auto completedStage = stage;
        const bool staging = metadata || stage == Stage::FabricProfile || stage == Stage::LoaderChecksum || stage == Stage::LoaderArchive;
        background([root = staging ? QDir(workspace->path()) : root, source = transfer->temporaryPath,
                    file = transfer->file, cancel = cancelled, metadata, completedStage]() -> Result<void> {
            if ((completedStage == Stage::LoaderChecksum && QFileInfo(source).size() > 1024) ||
                (completedStage == Stage::LoaderArchive && QFileInfo(source).size() > 256LL * 1024 * 1024))
                return std::unexpected(QStringLiteral("Loader installer or checksum exceeds size limit"));
            if ((metadata || completedStage == Stage::FabricProfile) && QFileInfo(source).size() > 16 * 1024 * 1024)
                return std::unexpected(QStringLiteral("Version JSON exceeds 16 MiB"));
            return promote(root, source, file, cancel);
        }, [this, transfer, metadata, completedStage](Result<void> result) {
            transfers.remove(transfer->task.data());
            if (reported) return;
            if (!result) { failure(result.error()); return; }
            ++completed;
            notifyProgress();
            if (metadata) metadataReady(transfer->file.path);
            else if (completedStage == Stage::FabricProfile) fabricProfileReady(transfer->file.path);
            else if (completedStage == Stage::LoaderChecksum) loaderChecksumReady(transfer->file.path);
            else if (completedStage == Stage::LoaderArchive) loaderArchiveReady();
            else pump();
        });
    }

    void loaderChecksumReady(const QString &path) {
        QFile input(path);
        if (!input.open(QIODevice::ReadOnly)) { failure(QStringLiteral("Cannot read loader checksum")); return; }
        const auto hash = QString::fromLatin1(input.readAll()).trimmed().section(' ', 0, 0);
        if (!validHash(hash)) { failure(QStringLiteral("Invalid official loader installer SHA-1")); return; }
        stage = Stage::LoaderArchive;
        File archive;
        archive.path = loaderArchive;
        archive.url = loaderUrl;
        archive.sha1 = hash;
        queue = {archive}; cursor = 0;
        ++total;
        notifyProgress();
        pump();
    }

    void loaderArchiveReady() {
        const auto extracted = QDir(workspace->path()).filePath("extracted");
        background([archive = loaderArchive, extracted, minecraft = loaderBase->spec.minecraftVersion,
                    neo = loaderNeo, cancel = cancelled] {
            return ForgeInstall::unpack(archive, extracted, minecraft, neo, cancel);
        }, [this](Result<ForgeInstall::Package> package) {
            if (reported) return;
            if (!package) { failure(package.error()); return; }
            loaderPackage = std::move(*package);
            buildLoaderPlan();
        });
    }

    static Result<void> saveStage(const QString &path, const QJsonObject &json) {
        if (!QDir().mkpath(QFileInfo(path).absolutePath())) return std::unexpected(QStringLiteral("Cannot create loader metadata staging directory"));
        QSaveFile output(path);
        const auto bytes = QJsonDocument(json).toJson();
        if (!output.open(QIODevice::WriteOnly) || output.write(bytes) != bytes.size() || !output.commit())
            return std::unexpected(QStringLiteral("Cannot stage loader metadata"));
        return {};
    }

    void buildLoaderPlan() {
        const auto stageRoot = QDir(QDir(workspace->path()).filePath("game"));
        const auto parent = name == "_zml_vanilla" ? QStringLiteral("_zml_parent") : QStringLiteral("_zml_vanilla");
        auto saved = saveStage(stageRoot.filePath("versions/" + parent + '/' + parent + ".json"), loaderBase->resolvedJson());
        if (!saved) { failure(saved.error()); return; }
        auto launch = loaderPackage.launch;
        launch.insert("inheritsFrom", parent);
        // 客户端 JAR 保持原版目标，加载器只能改变启动信息及依赖。
        launch.remove("downloads");
        launch.insert("jar", loaderBase->resolvedJson()["jar"]);
        const auto target = stageRoot.filePath("versions/" + name + '/' + name + ".json");
        saved = saveStage(target, launch);
        if (!saved) { failure(saved.error()); return; }
        loaderConfiguration = {{"minecraftVersion", loaderBase->spec.minecraftVersion},
            {"forgeVersion", loaderNeo ? QString{} : loaderId}, {"neoforgeVersion", loaderNeo ? loaderId : QString{}}};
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
        const auto original = loaderBase->installationPlan(root);
        if (!original) { failure(original.error().message); return; }
        for (const auto &file : original->files) if (file.kind == File::Kind::Client) loaderClient = file.path;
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
                if (relative == legacyPath) embedded = package.legacyFile;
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
        bool needsJava = false;
        for (const auto &entry : processors) {
            const auto p = entry.toObject();
            if ((!p.contains("sides") || p["sides"].toArray().contains("client")) &&
                !p["args"].toArray().contains("DOWNLOAD_MOJMAPS")) needsJava = true;
        }
        const auto java = needsJava ? ForgeInstall::javaExecutable(loaderJava, loaderBase->appContext.get(),
            std::max(8, loaderBase->requiredJavaMajorVersion())) : QString{};
        if (needsJava && java.isEmpty()) { failure(QStringLiteral("No compatible Java for loader processors; set GameInstaller::javaHome")); return; }
        const auto files = knownPaths.values();
        background([root = root, files, runtime = loaderRuntimeFiles, context = processorContext,
                    client = loaderClient, java, cancel = cancelled]() -> Result<void> {
            for (const auto &file : files) {
                const auto relative = root.relativeFilePath(file.path);
                if (!relative.startsWith("libraries/")) continue;
                const auto target = context.root.filePath(relative);
                if (!QDir().mkpath(QFileInfo(target).absolutePath()) || !QFile::copy(file.path, target))
                    return std::unexpected(QStringLiteral("Cannot stage processor dependency: %1").arg(file.path));
            }
            if (!QFile::copy(client, context.minecraftJar))
                return std::unexpected(QStringLiteral("Cannot stage vanilla client JAR"));
            auto result = ForgeInstall::runProcessors(context, java, cancel);
            if (!result) return result;
            // 先验证处理器生成的运行依赖，再发布所有生成的库文件；不发布失败的产物。
            for (const auto &file : runtime) {
                const auto relative = root.relativeFilePath(file.path);
                if (!relative.startsWith("libraries/")) continue;
                auto checked = verified(context.root.filePath(relative), file, cancel);
                if (!checked || !*checked) return std::unexpected(QStringLiteral("Generated loader dependency failed validation: %1").arg(file.path));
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

    void fabricProfileReady(const QString &path) {
        QFile input(path);
        if (!input.open(QIODevice::ReadOnly)) {
            failure(QStringLiteral("Cannot read downloaded Fabric profile JSON"));
            return;
        }
        QJsonParseError parseError;
        const auto document = QJsonDocument::fromJson(input.readAll(), &parseError);
        if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
            failure(QStringLiteral("Invalid Fabric profile JSON: %1").arg(parseError.errorString()));
            return;
        }
        auto profile = document.object();
        if (!profile["mainClass"].isString() || profile["mainClass"].toString().isEmpty() ||
            !profile["libraries"].isArray()) {
            failure(QStringLiteral("Downloaded Fabric profile is missing mainClass or libraries"));
            return;
        }
        const auto inherited = profile["inheritsFrom"].toString();
        if (!inherited.isEmpty() && inherited != loaderBase->spec.minecraftVersion) {
            failure(QStringLiteral("Downloaded Fabric profile inherits from %1 instead of %2")
                        .arg(inherited, loaderBase->spec.minecraftVersion));
            return;
        }

        const auto stageRoot = QDir(QDir(workspace->path()).filePath("game"));
        const auto parent = name == "_zml_vanilla" ? QStringLiteral("_zml_parent") : QStringLiteral("_zml_vanilla");
        auto saved = saveStage(stageRoot.filePath("versions/" + parent + '/' + parent + ".json"), loaderBase->resolvedJson());
        if (!saved) { failure(saved.error()); return; }

        profile.insert("id", name);
        profile.insert("inheritsFrom", parent);
        profile.remove("downloads");
        profile.insert("jar", loaderBase->resolvedJson()["jar"]);
        const auto target = stageRoot.filePath("versions/" + name + '/' + name + ".json");
        saved = saveStage(target, profile);
        if (!saved) { failure(saved.error()); return; }

        loaderConfiguration = {{"minecraftVersion", loaderBase->spec.minecraftVersion},
                               {"fabricVersion", loaderId}};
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
        const auto original = loaderBase->installationPlan(root);
        if (!original) { failure(original.error().message); return; }
        for (const auto &file : original->files)
            if (file.kind == File::Kind::Client)
                loaderClient = file.path;
        startCore();
    }

    void metadataReady(const QString &path) {
        QFile input(path);
        if (!input.open(QIODevice::ReadOnly)) { failure(QStringLiteral("Cannot read downloaded version JSON")); return; }
        sourceJson = input.readAll();
        const auto document = QJsonDocument::fromJson(sourceJson);
        if (!document.isObject() || document.object()["id"] != expectedId || document.object().contains("inheritsFrom")) {
            failure(QStringLiteral("Downloaded JSON is not the requested vanilla version"));
            return;
        }
        version.directory = QFileInfo(path).dir();
        const auto loaded = version.loadJson();
        if (!loaded) { failure(loaded.error().path + ": " + loaded.error().message); return; }
        startCore();
    }

    void finalize() {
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
            reported = true;
            if (lock) lock->unlock();
            if (owner) {
                if (owner->activeInstallation == this) owner->activeInstallation.clear();
                emit owner->installationFinished(name);
            }
        });
    }
};

void GameInstaller::installVanilla(DotMinecraft &minecraft, const VanillaVersion &source,
                                    const QString &versionName, bool managed) {
    if (isInstalling() || !minecraft.dotMinecraftDirectory.isAbsolute() || !identifier(versionName)) {
        QTimer::singleShot(0, this, [this, versionName] {
            emit installationFailed(versionName, QStringLiteral("Installation is busy, or game directory/version name is invalid"));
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
            emit installationFailed(name, QStringLiteral("Installation is busy, or version is not inside the selected game's versions directory"));
        });
        return;
    }
    auto *operation = new GameInstallOperation(*this, minecraft, name, managed);
    activeInstallation = operation;
    QTimer::singleShot(0, operation, [operation, source = version, &version] { operation->startJson(source, version); });
}

void GameInstaller::installForge(DotMinecraft &minecraft, Version &version, const QString &loaderVersion, bool managed) {
    const auto name = version.directory.dirName();
    if (isInstalling() || !minecraft.dotMinecraftDirectory.isAbsolute() || !version.directory.isAbsolute() ||
        !identifier(name) || identity(version.directory.absolutePath()) != identity(minecraft.dotMinecraftDirectory.absoluteFilePath("versions/" + name))) {
        QTimer::singleShot(0, this, [this, name] { emit installationFailed(name, QStringLiteral("Invalid Forge target or installation is busy")); });
        return;
    }
    auto *operation = new GameInstallOperation(*this, minecraft, name, managed);
    activeInstallation = operation;
    QTimer::singleShot(0, operation, [operation, source = version, &version, loaderVersion, java = javaHome] {
        operation->startLoader(source, version, loaderVersion, false, java);
    });
}

void GameInstaller::installNeoForge(DotMinecraft &minecraft, Version &version, const QString &loaderVersion, bool managed) {
    const auto name = version.directory.dirName();
    if (isInstalling() || !minecraft.dotMinecraftDirectory.isAbsolute() || !version.directory.isAbsolute() ||
        !identifier(name) || identity(version.directory.absolutePath()) != identity(minecraft.dotMinecraftDirectory.absoluteFilePath("versions/" + name))) {
        QTimer::singleShot(0, this, [this, name] { emit installationFailed(name, QStringLiteral("Invalid NeoForge target or installation is busy")); });
        return;
    }
    auto *operation = new GameInstallOperation(*this, minecraft, name, managed);
    activeInstallation = operation;
    QTimer::singleShot(0, operation, [operation, source = version, &version, loaderVersion, java = javaHome] {
        operation->startLoader(source, version, loaderVersion, true, java);
    });
}

void GameInstaller::installFabric(DotMinecraft &minecraft, Version &version, const QString &loaderVersion, bool managed) {
    const auto name = version.directory.dirName();
    if (isInstalling() || !minecraft.dotMinecraftDirectory.isAbsolute() || !version.directory.isAbsolute() ||
        !identifier(name) || identity(version.directory.absolutePath()) != identity(minecraft.dotMinecraftDirectory.absoluteFilePath("versions/" + name))) {
        QTimer::singleShot(0, this, [this, name] { emit installationFailed(name, QStringLiteral("Invalid Fabric target or installation is busy")); });
        return;
    }
    auto *operation = new GameInstallOperation(*this, minecraft, name, managed);
    activeInstallation = operation;
    QTimer::singleShot(0, operation, [operation, source = version, &version, loaderVersion] {
        operation->startFabric(source, version, loaderVersion);
    });
}
