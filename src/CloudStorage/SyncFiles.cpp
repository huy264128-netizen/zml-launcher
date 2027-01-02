#include "Sync_p.hpp"
#include "File/HardLink.hpp"
#include "ModLibrary/ModLibrary.hpp"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTemporaryFile>
#include <filesystem>

namespace zml::storage::sync {
namespace {
constexpr auto algorithm = QCryptographicHash::Sha256;
QString invalidManifest() {
    return QCoreApplication::translate("CloudStorage", "同步清单格式、路径或哈希无效。");
}

bool link(const QFileInfo &info) {
    return info.isSymLink() || info.isJunction();
}

void checkPath(const QString &path, bool directory, bool mustExist) {
    QFileInfo info(path);
    if (!info.isAbsolute() || path.startsWith(':') || link(info) ||
        (mustExist && !info.exists()) || (info.exists() && !(directory ? info.isDir() : info.isFile())))
        fail(QCoreApplication::translate("CloudStorage", "同步路径不存在、不是普通文件或包含链接：%1").arg(path));
    // 目标文件可能不存在，仍须逐层检查已有父目录，包括损坏的链接。
    for (;;) {
        const auto parent = info.absolutePath();
        if (parent == info.absoluteFilePath()) break;
        info.setFile(parent);
        if (link(info) || (info.exists() && !info.isDir()))
            fail(QCoreApplication::translate("CloudStorage", "同步目录含链接或不可用：%1").arg(parent));
    }
}

} // namespace

void fileList(const QDir &directory, const std::function<void(const QFileInfo &)> &visit) {
    checkDirectory(directory);
    if (!directory.exists()) return;
    std::error_code error;
    std::filesystem::directory_iterator entry(directory.filesystemAbsolutePath(), error);
    for (const std::filesystem::directory_iterator end; !error && entry != end; entry.increment(error)) {
        const QFileInfo info(entry->path());
        if (link(info)) fail(QCoreApplication::translate("CloudStorage", "请先移除同步范围内的符号链接：%1").arg(info.fileName()));
        visit(info);
    }
    if (error) fail(QCoreApplication::translate("CloudStorage", "无法完整扫描目录：%1").arg(directory.path()));
}

namespace {
bool ignored(const QString &name) {
    return name.startsWith('.') || name.compare("session.lock", Qt::CaseInsensitive) == 0 ||
           name.compare("desktop.ini", Qt::CaseInsensitive) == 0 ||
           name.compare("thumbs.db", Qt::CaseInsensitive) == 0;
}

bool worldGroup(const QString &key) {
    return key.startsWith("saves/") && safeName(key.mid(6)) && !ignored(key.mid(6));
}

bool dataPack(const QString &key, const QString &path) {
    if (!worldGroup(key) || !path.endsWith(".zip", Qt::CaseInsensitive)) return false;
    const auto parent = path.section('/', 0, -2);
    for (const auto &base : {key, "zml/disabled-resources/" + key})
        if (parent == base + "/datapacks" || parent == base + "/zml/disabled-datapacks") return true;
    return false;
}

bool allowedPath(const QString &key, const QString &path) {
    if (path.size() > 2048) return false;
    const auto parts = path.split('/');
    if (parts.size() > 48) return false;
    for (const auto &part : parts)
        if (!safeName(part) || ignored(part)) return false;
    if (key == "mods") {
        return ((parts.size() == 2 && parts.first() == "mods") ||
                (parts.size() == 3 && path.startsWith("zml/disabled-mods/"))) &&
               path.endsWith(".jar", Qt::CaseInsensitive);
    }
    return worldGroup(key) && (path.startsWith(key + '/') ||
                                path.startsWith("zml/disabled-resources/" + key + '/'));
}

// 大小写不敏感的文件系统上，两个不同路径或文件/目录冲突可能指向同一对象。
struct Paths {
    QMap<QString, QString> directories;
    QSet<QString> files;
    void add(const QString &path) {
        QString prefix;
        for (const auto &piece : path.split('/')) {
            if (!prefix.isEmpty()) prefix += '/';
            prefix += piece;
            const auto folded = prefix.normalized(QString::NormalizationForm_C).toCaseFolded();
            if (files.contains(folded) ||
                (directories.contains(folded) && (directories.value(folded) != prefix || prefix == path)))
                fail(QCoreApplication::translate("CloudStorage", "检测到大小写或文件夹冲突：%1").arg(path));
            if (prefix == path) files.insert(folded);
            else directories.insert(folded, prefix);
        }
    }
};

void validateVersion(const QJsonObject &version) {
    static const QSet<QString> fields{"minecraft", "forge", "neoforge", "fabric", "optifine",
                                      "liteloader", "rift", "cleanroom", "quilt", "mmcPatchHash"};
    if (!version.contains("minecraft")) fail(invalidManifest());
    for (auto it = version.constBegin(); it != version.constEnd(); ++it) {
        const auto name = it.key();
        const auto token = it.value().toString();
        if ((name == "mmcPatchHash" && !token.contains(QRegularExpression(R"(\A[0-9a-f]{64}\z)"))) || !fields.contains(name) || !safeName(token) || token.size() > 128 || token.startsWith('.'))
            fail(QCoreApplication::translate("CloudStorage", "实例清单中的版本号或加载器无效。"));
    }
}

template<class Spec>
QJsonObject portableVersion(const Spec &spec) {
    QJsonObject version{{"minecraft", spec.minecraftVersion}};
    auto add = [&](const QString &name, const QString &value) {
        if (!value.isEmpty()) version.insert(name, value);
    };
    add("forge", spec.forgeVersion);
    add("neoforge", spec.neoforgeVersion);
    add("fabric", spec.fabricVersion);
    add("optifine", spec.optifineVersion);
    add("liteloader", spec.liteloaderVersion);
    add("rift", spec.riftVersion);
    add("cleanroom", spec.cleanroomLoaderVersion);
    add("mmcPatchHash", spec.mmcPatchHash);
    if constexpr (requires { spec.quiltVersion; }) add("quilt", spec.quiltVersion);
    validateVersion(version);
    return version;
}

class Scanner {
public:
    Scanner(const SyncTarget &target, SyncProgress &progress) : target(target), progress(progress) {}
    void add(const QString &key, const QFileInfo &info) {
        checkCancelled(progress);
        const auto path = info.absoluteFilePath();
        const auto relative = target.game.relativeFilePath(path);
        if (!info.isFile() || !allowedPath(key, relative))
            fail(QCoreApplication::translate("CloudStorage", "无法同步不安全的路径或文件：%1").arg(relative));
        paths.add(relative);
        const auto count = hardLinkCount(info.filesystemFilePath());
        if (!count || *count != 1) {
            if (!count || (key != "mods" && !dataPack(key, relative)))
                fail(QCoreApplication::translate("CloudStorage", "无法确认文件来源或存档存在硬链接：%1").arg(relative));
            const auto linked = ModLibrary(target.root, target.hashes).linkedEntry(path);
            if (!linked || linked->isEmpty())
                fail(QCoreApplication::translate("CloudStorage", "文件链接不属于当前共享资源库：%1").arg(relative));
        }
        if (++files > maxObjects || info.size() < 0 || info.size() > maxContent - total ||
            (info.size() == 0 && (key == "mods" || relative.endsWith("/level.dat") || *count > 1)))
            fail(QCoreApplication::translate("CloudStorage", "同步文件数量、大小超限或必要文件为空。"));
        total += info.size();
        QFile input(path);
        if (!input.open(QIODevice::ReadOnly)) fail(QCoreApplication::translate("CloudStorage", "无法读取：%1").arg(relative));
        File file;
        file.sharedDataPack = *count > 1 && key != "mods";
        QCryptographicHash hash(algorithm);
        while (file.size < info.size()) {
            checkCancelled(progress);
            const auto n = qMin(blockSize, info.size() - file.size);
            const auto data = input.read(n);
            if (data.size() != n) fail(QCoreApplication::translate("CloudStorage", "同步期间文件发生变化：%1").arg(relative));
            hash.addData(data);
            const auto chunk = sha256(data);
            file.chunks.append(chunk);
            result.blocks.insert(chunk, {path, file.size, n});
            file.size += n;
        }
        if (input.size() != info.size() || input.fileTime(QFileDevice::FileModificationTime) != info.lastModified())
            fail(QCoreApplication::translate("CloudStorage", "同步期间文件发生变化：%1").arg(relative));
        file.hash = QString::fromLatin1(hash.result().toHex());
        result.groups[key].files.insert(relative, std::move(file));
        ++progress.files;
    }
    void world(const QString &key, const QDir &dir, int depth = 0) {
        if (depth > 46) fail(QCoreApplication::translate("CloudStorage", "存档目录层级过深。"));
        fileList(dir, [&](const QFileInfo &entry) {
            checkCancelled(progress);
            if (ignored(entry.fileName())) return;
            if (entry.isDir()) world(key, QDir(entry.absoluteFilePath()), depth + 1);
            else add(key, entry);
        });
    }
    Local result;

private:
    const SyncTarget &target;
    SyncProgress &progress;
    Paths paths;
    qsizetype files = 0;
    qint64 total = 0;
};
} // namespace

QString sha256(QByteArrayView bytes) {
    return QString::fromLatin1(QCryptographicHash::hash(bytes, algorithm).toHex());
}

bool digest(const QString &value) {
    static const QRegularExpression hex(QStringLiteral(R"(\A[0-9a-f]{64}\z)"));
    return hex.match(value).hasMatch();
}

bool safeName(const QString &name) {
    static const QRegularExpression invalid(QStringLiteral(
        R"rx([\x00-\x1f\x7f<>:"/\\|?*\x{202a}-\x{202e}\x{2066}-\x{2069}]|[. ]\z|\A(?:con|prn|aux|nul|com[1-9]|lpt[1-9])(?:\.|\z))rx"),
        QRegularExpression::CaseInsensitiveOption);
    return !name.isEmpty() && name.isValidUtf16() && name.toUtf8().size() <= 255 && !name.contains(invalid);
}

void checkDirectory(const QDir &directory, bool mustExist) {
    checkPath(directory.absolutePath(), true, mustExist);
}

void makeDirectory(const QDir &directory) {
    checkDirectory(directory);
    if (!directory.mkpath(".")) fail(QCoreApplication::translate("CloudStorage", "无法创建同步目录：%1").arg(directory.path()));
    checkDirectory(directory, true);
}

void checkFile(const QString &path, bool mustExist) {
    checkPath(path, false, mustExist);
}

std::unique_ptr<QLockFile> lockSyncState(const QDir &game) {
    const auto path = game.filePath("zml/cloud-sync.lock");
    checkFile(path, false);
    makeDirectory(QFileInfo(path).dir());
    auto lock = std::make_unique<QLockFile>(path);
    lock->setStaleLockTime(0);
    if (!lock->tryLock()) fail(QCoreApplication::translate("CloudStorage", "另一个同步任务正在使用此实例。"));
    return lock;
}

QByteArray readFile(const QString &path, qint64 limit) {
    checkFile(path);
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() < 0 || file.size() > limit)
        fail(QCoreApplication::translate("CloudStorage", "文件不可读或超出同步大小限制。"));
    auto data = file.read(limit + 1);
    if (data.size() != file.size() || data.size() > limit || file.error() != QFileDevice::NoError)
        fail(QCoreApplication::translate("CloudStorage", "读取同步文件失败。"));
    return data;
}

void writeFile(const QString &path, const QByteArray &bytes) {
    checkFile(path, false);
    makeDirectory(QFileInfo(path).dir());
    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
        fail(QCoreApplication::translate("CloudStorage", "无法保存同步记录：%1").arg(path));
}

void publishNew(const QString &path, const QByteArray &bytes) {
    checkFile(path, false);
    const auto dir = QFileInfo(path).dir();
    checkDirectory(dir, true);
    QTemporaryFile file(dir.filePath(".zml-sync-XXXXXX"));
    if (!file.open() || file.write(bytes) != bytes.size() || !file.flush())
        fail(QCoreApplication::translate("CloudStorage", "无法写入同步暂存文件。"));
    // 强制给 Linux 的匿名临时文件分配路径后再关闭。
    const auto from = QFileInfo(file.fileName()).filesystemFilePath();
    file.close();
    if (!moveFileNoReplace(from, QFileInfo(path).filesystemFilePath()))
        fail(QCoreApplication::translate("CloudStorage", "无法保存新文件，目标位置可能已有同名文件。请重新预览。"));
    file.setAutoRemove(false);
}

QJsonObject Group::json() const {
    if (!version.isEmpty()) return version;
    QJsonObject entries;
    for (auto it = files.cbegin(); it != files.cend(); ++it) {
        QJsonArray tuple{it->size, it->hash, QJsonArray::fromStringList(it->chunks)};
        if (it->sharedDataPack) tuple.append("datapack");
        entries.insert(it.key(), tuple);
    }
    return entries;
}

QString Group::hash() const {
    return sha256(QJsonDocument(json()).toJson(QJsonDocument::Compact));
}

QByteArray serialize(const Groups &groups, const QStringList &parents, const QUuid &channel) {
    QJsonObject map;
    for (auto it = groups.cbegin(); it != groups.cend(); ++it) map.insert(it.key(), it->json());
    const QJsonObject obj{{"format", 1}, {"channel", channel.toString(QUuid::Id128)},
                          {"parents", QJsonArray::fromStringList(parents)}, {"groups", map}};
    const auto bytes = QJsonDocument(obj).toJson(QJsonDocument::Compact);
    if (bytes.size() > maxManifest) fail(QCoreApplication::translate("CloudStorage", "同步清单超过 4 MiB，请缩小同步范围。"));
    return bytes;
}

Groups parse(const QByteArray &bytes, const QStringList &parents, const QUuid &channel) {
    const auto obj = QJsonDocument::fromJson(bytes).object();
    if (bytes.size() > maxManifest || obj.size() != 4 || obj.value("format").toInteger() != 1 ||
        obj.value("channel").toString() != channel.toString(QUuid::Id128) ||
        obj.value("parents") != QJsonArray::fromStringList(parents) || !obj.value("groups").isObject())
        fail(invalidManifest());
    Groups result;
    Paths paths;
    qint64 total = 0;
    qsizetype count = 0;
    QSet<QString> modContents;
    const auto groups = obj.value("groups").toObject();
    for (auto it = groups.constBegin(); it != groups.constEnd(); ++it) {
        const auto key = it.key();
        const auto entries = it.value().toObject();
        if (entries.isEmpty()) fail(invalidManifest());
        auto &group = result[key];
        if (key == "instance") {
            validateVersion(entries);
            group.version = entries;
            continue;
        }
        QString world;
        if (key != "mods") {
            const auto disabled = "zml/disabled-resources/" + key;
            if (!worldGroup(key) || entries.contains(key + "/level.dat") == entries.contains(disabled + "/level.dat"))
                fail(invalidManifest());
            world = entries.contains(key + "/level.dat") ? key : disabled;
        }
        for (auto entry = entries.constBegin(); entry != entries.constEnd(); ++entry) {
            const auto path = entry.key();
            const auto tuple = entry.value().toArray();
            const bool shared = tuple.size() == 4 && tuple.at(3) == "datapack" && dataPack(key, path);
            if ((!world.isEmpty() && !path.startsWith(world + '/')) || !allowedPath(key, path) ||
                (tuple.size() != 3 && !shared) || !tuple.at(2).isArray() || ++count > maxObjects)
                fail(invalidManifest());
            paths.add(path);
            File file;
            file.sharedDataPack = shared;
            file.size = tuple.at(0).toInteger(-1);
            file.hash = tuple.at(1).toString();
            const auto blocks = tuple.at(2).toArray();
            if (file.size < 0 || file.size > maxContent - total || (!file.size && (key == "mods" || shared || path == world + "/level.dat")) ||
                !digest(file.hash) || blocks.size() != (file.size + blockSize - 1) / blockSize)
                fail(invalidManifest());
            if (key == "mods") {
                const auto identity = path.section('/', 0, 0) + '/' + file.hash;
                if (modContents.contains(identity))
                    fail(QCoreApplication::translate("CloudStorage", "同一模组目录含内容相同的多个 JAR，请先处理重复文件。"));
                modContents.insert(identity);
            }
            total += file.size;
            for (const auto &chunk : blocks) {
                if (!digest(chunk.toString())) fail(invalidManifest());
                file.chunks.append(chunk.toString());
            }
            if ((!file.size && file.hash != sha256({})) ||
                (blocks.size() == 1 && file.hash != file.chunks.first()))
                fail(invalidManifest());
            group.files.insert(path, std::move(file));
        }
    }
    if (result.isEmpty()) fail(invalidManifest());
    return result;
}

Local scan(const SyncTarget &target, const SyncBinding &binding, SyncProgress &progress) {
    checkCancelled(progress);
    checkDirectory(target.root, true);
    checkDirectory(target.game, true);
    const auto parts = target.root.relativeFilePath(target.game.absolutePath()).split('/');
    if (parts.size() != 2 || (parts.first() != "instances" && parts.first() != "versions") ||
        !safeName(parts.last()))
        fail(QCoreApplication::translate("CloudStorage", "请选择独立实例或版本绑定实例。"));
    Scanner scanner(target, progress);
    const auto mark = [&](const QString &path) {
        checkFile(path);
        const QFileInfo info(path);
        const auto identity = regularFileIdentity(info.filesystemFilePath());
        if (!identity) fail(QCoreApplication::translate("CloudStorage", "无法确认实例的配置文件是否已被替换，请重新预览。"));
        scanner.result.markers.append(InstanceStamp{*identity, info.size(), info.lastModified()});
    };
    if (parts.first() == "versions") {
        mark(target.game.filePath(parts.last() + ".json"));
        const auto path = target.game.filePath("zml/version.json");
        checkFile(path, false);
        if (target.version.managed) fail(QCoreApplication::translate("CloudStorage", "不能同步托管版本。"));
        if (QFileInfo::exists(path)) {
            mark(path);
            const auto doc = QJsonDocument::fromJson(readFile(path, 1024 * 1024));
            const auto managed = doc.object().value("managed");
            if (!doc.isObject() || (!managed.isUndefined() && managed != false))
                fail(QCoreApplication::translate("CloudStorage", "托管版本或版本配置无效，无法同步。"));
        }
    } else {
        mark(target.game.filePath("zml/config.json"));
    }
    if (binding.worlds) {
        for (const auto &parent : {"saves", "zml/disabled-resources/saves"}) {
            fileList(QDir(target.game.filePath(parent)), [&](const QFileInfo &entry) {
                if (!entry.isDir() || ignored(entry.fileName())) return;
                const QDir world(entry.absoluteFilePath());
                if (!world.exists("level.dat")) return;
                checkFile(world.filePath("level.dat"));
                // 同一个世界启用和禁用时只改变存放路径，不产生另一组独立的历史。
                const auto key = "saves/" + entry.fileName();
                if (scanner.result.groups.contains(key))
                    fail(QCoreApplication::translate("CloudStorage", "启用和禁用目录内存在同名世界，请先处理：%1").arg(entry.fileName()));
                scanner.world(key, world);
            });
        }
    }
    if (binding.mods) {
        for (const bool enabled : {true, false})
            fileList(instanceModDirectory(target.game, enabled), [&](const QFileInfo &entry) {
                if (entry.fileName().endsWith(".jar", Qt::CaseInsensitive)) scanner.add("mods", entry);
            });
    }
    if (binding.manifest) scanner.result.groups["instance"].version = portableVersion(target.version);
    return std::move(scanner.result);
}
} // namespace zml::storage::sync
