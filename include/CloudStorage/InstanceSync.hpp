#pragma once

#include "CloudStorage/StorageAccount.hpp"
#include "GameInstance/version.hpp"
#include "ModLibrary/InstanceMods.hpp"
#include "ModLibrary/ModHashIndex.hpp"

#include <QFuture>
#include <QJsonObject>
#include <atomic>
#include <expected>
#include <memory>

namespace zml::storage {
class StorageManager;
namespace sync {
struct Plan;
struct Session;
struct S3Access;
}

// 工作线程只持有这些值，不引用 AppContext、Instance、账号列表或 GUI。
struct SyncTarget {
    QDir root;
    QDir game;
    VersionSpec version;
    ModHashIndex hashes;
    InstanceModIndex mods;
};

struct SyncBinding {
    QUuid accountId;
    QUuid channel;
    bool worlds = true;
    bool mods = false;
    bool manifest = true;
    QString destination; // 账号服务身份与根目录的摘要，防止编辑账号后意外同步到另一位置。
    bool operator==(const SyncBinding &) const = default;
};

enum class SyncDirection { Both, Upload, Download };
enum class SyncAction { Upload, Download, PreserveBoth };
enum class S3Verification { ReadExisting, CreateTestObject };
// 只包含检测编号、绑定和已验证的操作。不会把对象权限提升为全桶权限。
using S3SyncAccess = std::shared_ptr<const sync::S3Access>;
struct SyncOptions {
    SyncDirection direction = SyncDirection::Both;
    // 有多个并发版本时必须显式选择一个。选择旧版本时只允许保存副本。
    QString revision;
    S3SyncAccess s3;
};

struct SyncDifference {
    QString path;
    QString localHash;
    QString remoteHash;
    bool sharingChanged = false;
};

struct SyncItem {
    QString group;
    SyncAction action;
    qsizetype localFiles = 0;
    qsizetype remoteFiles = 0;
    QList<SyncDifference> differences;
    bool conflict = false;
    bool localDisabled = false;
    bool remoteDisabled = false;
};

struct SyncProgress {
    enum Phase { Scanning, Transferring, Publishing };
    std::atomic<Phase> phase{Scanning};
    std::atomic_bool cancelled{false};
    std::atomic<qint64> bytes{0};
    std::atomic<qint64> total{0};
    std::atomic<qsizetype> files{0};
};

struct SyncStats {
    qint64 uploadBytes = 0;   // 只计内容块，不含目录和清单
    qint64 downloadBytes = 0;
    qsizetype reusedBlocks = 0;
    QString preservedDirectory;
    QString receivedManifest;
};

struct SyncConsent {
    QUuid planId; // 必须与预览一致
    bool confirmed = false;
    bool trustMods = false;
};

// 预览包含哈希、文件清单和检测编号，不持有任何账号密钥。界面不能改写待执行操作。
class SyncPlan {
public:
    SyncPlan() = default;
    [[nodiscard]] QUuid id() const;
    [[nodiscard]] QList<SyncItem> items() const;
    [[nodiscard]] SyncStats estimate() const;
    [[nodiscard]] bool needsModTrust() const;
    [[nodiscard]] QStringList revisions() const;
    [[nodiscard]] QStringList heads() const;
    [[nodiscard]] QString revision() const;
    [[nodiscard]] QJsonObject localVersion() const;
    [[nodiscard]] QJsonObject remoteVersion() const;
    [[nodiscard]] bool canApply() const;
    [[nodiscard]] bool mergesBranches() const;
    [[nodiscard]] bool needsRevisionChoice() const;

private:
    friend class InstanceSync;
    std::shared_ptr<const sync::Plan> data;
};

class InstanceSync {
public:
    template<class T> using Result = std::expected<T, QString>;
    using Progress = std::shared_ptr<SyncProgress>;

    [[nodiscard]] static QString destinationId(const StorageAccount &metadata);
    [[nodiscard]] static Result<std::optional<SyncBinding>> binding(const QDir &game);
    // 绑定、解绑仅改动实例内的绑定文件。旧同步记录和已保存的副本均保留。
    [[nodiscard]] static Result<void> bind(const QDir &game, const StorageAccount &metadata, SyncBinding binding);
    [[nodiscard]] static Result<void> unbind(const QDir &game);

    // S3 专用。只读模式检查现有清单，写入测试须在单独确认后调用。
    [[nodiscard]] static QFuture<Result<S3SyncAccess>> verifyS3(StorageManager &manager, const QDir &game,
        SyncBinding binding, S3Verification mode, Progress progress = std::make_shared<SyncProgress>());

    // 在管理器所属线程调用。先 check(id, true)，再预览；执行前重新协商并复核两端。
    [[nodiscard]] static QFuture<Result<SyncPlan>> preview(StorageManager &manager, SyncTarget target,
        SyncOptions options = {}, Progress progress = std::make_shared<SyncProgress>());
    [[nodiscard]] static QFuture<Result<SyncStats>> apply(StorageManager &manager, const SyncPlan &plan,
        SyncConsent consent, Progress progress = std::make_shared<SyncProgress>());

private:
    static sync::Session session(StorageManager &manager, const SyncBinding &binding);
};
} // namespace zml::storage
