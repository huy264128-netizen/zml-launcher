#pragma once

#include "CloudStorage/InstanceSync.hpp"
#include "CloudStorage/StorageCapabilities.hpp"
#include "File/HardLink.hpp"
#include <QCoreApplication>
#include <QNetworkAccessManager>
#include <QSet>
#include <QLockFile>
#include <functional>

namespace zml::storage::sync {

// 每个远端对象有大小上限。分块上传后再发布不可变的版本清单。
inline constexpr qint64 blockSize = 4 * 1024 * 1024;
inline constexpr qint64 maxManifest = 4 * 1024 * 1024;
inline constexpr qint64 maxListing = 32 * 1024 * 1024;
inline constexpr qsizetype maxObjects = 100000;
inline constexpr qint64 maxContent = 1024LL * 1024 * 1024 * 1024;
struct Error { QString message; };
[[noreturn]] inline void fail(const QString &message) { throw Error{message}; }
inline void checkCancelled(const SyncProgress &progress) {
    if (progress.cancelled.load()) fail(QCoreApplication::translate("CloudStorage", "已取消。重新预览可继续使用已传输的块。"));
}

struct Session {
    StorageCapabilities capabilities;
    QString provider;
    QString root;
    QUrl endpoint;
    QByteArray authorization;
    std::optional<StorageAccount> s3;
};

// 客户端只在固定的同步目录中使用程序生成的 ASCII 对象名，绝不使用远端传回的 URL 作为对象路径。
struct Inventory {
    bool exists = false;
    QSet<QString> keys;
};

class Store {
public:
    virtual ~Store() = default;
    virtual Inventory list() = 0;
    virtual void createFolder() = 0;
    virtual QByteArray read(const QString &key, qint64 limit) = 0;
    virtual void create(const QString &key, const QByteArray &data) = 0;
};

std::unique_ptr<Store> openStore(const Session &session, const QUuid &channel, SyncProgress &progress,
                                 QNetworkAccessManager *network = nullptr);
QString sha256(QByteArrayView bytes);
bool digest(const QString &value);
bool safeName(const QString &name);
void checkDirectory(const QDir &directory, bool mustExist = false);
void makeDirectory(const QDir &directory);
void fileList(const QDir &directory, const std::function<void(const QFileInfo &)> &visit);
void checkFile(const QString &path, bool mustExist = true);
std::unique_ptr<QLockFile> lockSyncState(const QDir &game);
QByteArray readFile(const QString &path, qint64 limit);
void writeFile(const QString &path, const QByteArray &bytes);
void publishNew(const QString &path, const QByteArray &bytes);

struct File {
    qint64 size = 0;
    QString hash;
    QStringList chunks;
    bool sharedDataPack = false;
    bool operator==(const File &) const = default;
};

struct Group {
    QMap<QString, File> files;
    QJsonObject version;
    bool operator==(const Group &) const = default;
    [[nodiscard]] QString worldPath(const QString &key) const {
        const auto disabled = "zml/disabled-resources/" + key;
        return files.contains(disabled + "/level.dat") ? disabled : key;
    }
    [[nodiscard]] QJsonObject json() const;
    [[nodiscard]] QString hash() const;
};

using Groups = QMap<QString, Group>;
using Base = QMap<QString, QString>;
struct LocalBlock {
    QString path;
    qint64 offset = 0;
    qint64 size = 0;
};
struct InstanceStamp {
    FileIdentity identity;
    qint64 size;
    QDateTime modified;
    bool operator==(const InstanceStamp &) const = default;
};
struct Local {
    // 仅核验本机实例身份。配置内容和本机文件标识都不进入可移植版本清单。
    QList<InstanceStamp> markers;
    Groups groups;
    QHash<QString, LocalBlock> blocks;
};
struct Plan {
    QUuid id = QUuid::createUuid();
    QUuid check;
    SyncTarget target;
    SyncBinding binding;
    SyncOptions options;
    QList<SyncItem> items;
    SyncStats estimate;
    bool trustMods = false;
    QStringList heads;
    QStringList revisions;
    QString revision;
    Base base;
    Local local;
    Groups remote;
    bool upload = false;
    bool createFolder = false;
    bool historyCopy = false;
    bool recordBase = false;
    QDir cache;
    [[nodiscard]] bool needsChoice() const { return heads.size() > 1 && revision.isEmpty(); }
};

struct History {
    Inventory inventory;
    QMap<QString, QStringList> parents;
    QStringList heads, newestFirst;
};
History history(Store &store);
Groups fetchRevision(Store &store, const History &history, const QString &id, const QUuid &channel);
QString revisionName(const QString &id, const QStringList &parents);
QString partPath(const Plan &plan, const QString &hash);
Base readBase(const Plan &plan);
bool selected(const SyncBinding &binding, const QString &key);
QByteArray serialize(const Groups &groups, const QStringList &parents, const QUuid &channel);
Groups parse(const QByteArray &bytes, const QStringList &parents, const QUuid &channel);
Local scan(const SyncTarget &target, const SyncBinding &binding, SyncProgress &progress);
void negotiate(const StorageCapabilities &caps, bool upload, bool createFolder);
void prepare(Plan &plan, Store &store, const StorageCapabilities &caps, SyncProgress &progress);
void publish(const Plan &plan, const QDir &stage, SyncStats &stats, const std::function<void()> &record);
SyncStats execute(const Plan &plan, Store &store, const SyncConsent &consent, SyncProgress &progress);

} // namespace zml::storage::sync
