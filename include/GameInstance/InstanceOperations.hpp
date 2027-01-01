#pragma once

#include "File/HardLink.hpp"
#include <QDateTime>
#include <QDir>
#include <QStringList>
#include <atomic>
#include <expected>
#include <memory>

class DotMinecraft;

// 只处理本机实例目录和它的历史索引。调用者在后台预览和提交，成功后在 GUI 线程刷新。
namespace zml::instances {
template <class T> using Result = std::expected<T, QString>;
using Cancel = std::shared_ptr<std::atomic_bool>;

enum class Operation { Rename, Trash, Restore, Purge, Delete };
enum class Confirmation { Cancel, Proceed, DeletePermanently };

struct TrashEntry {
    QString id;                // 每次移入回收站都产生新 ID，不能使用实例名定位条目。
    QString instanceId;        // 随实例移动的稳定 UUID。
    QString name;
    bool versionAsInstance = false;
    QString parent;
    bool wasSelected = false;
    bool hadHistory = false;
    bool purging = false;      // 永久删除曾经中断，仅允许继续清理。
    QDateTime deleted;
    QString error;             // 损坏的条目只展示，禁止操作。
};

struct Change {
    Operation operation;
    QString root;
    QString name;
    QString newName;
    QString instanceId;
    QString trashId;
    QDateTime deleted;         // 恢复或永久删除的预览中用于辨别同名条目。
    bool versionAsInstance = false;
    bool hadHistory = false;
    bool purging = false;
    QString parent;            // 恢复时原集合已不存在则为空，放回根目录。
    QString selectedInstance;  // 操作成功后的选择。
    QStringList references;    // 一并更新的版本绑定实例。
    QString warning;           // 数据提交成功，但暂存清理需要检查。
    qint64 files = 0;          // 永久删除预览，包括该实例的快照清单，不含共享对象。
    qint64 bytes = 0;
    FileIdentity sourceIdentity{};
};

namespace detail { struct Plan; }

// 预览不写盘。确认后重新加锁并核对源目录身份、树、版本引用及快照清单。
class Preview {
public:
    [[nodiscard]] const Change &change() const;

private:
    explicit Preview(std::shared_ptr<const detail::Plan> plan) : plan(std::move(plan)) {}
    std::shared_ptr<const detail::Plan> plan;
    friend struct detail::Plan;
    friend Result<Change> apply(const Preview &, Confirmation, const QString &, Cancel);
};

// game 是 <游戏根>/instances/<名称> 或 <游戏根>/versions/<非托管名称>。
[[nodiscard]] Result<Preview> previewRename(const QDir &game, const QString &name, Cancel cancel = {});
// 直接删除实例和它的本地历史，不创建回收站条目。
[[nodiscard]] Result<Preview> previewDelete(const QDir &game, Cancel cancel = {});
// 兼容旧版回收站。
[[nodiscard]] Result<Preview> previewTrash(const QDir &game, Cancel cancel = {});
[[nodiscard]] Result<QList<TrashEntry>> trashEntries(const QDir &root, Cancel cancel = {});
[[nodiscard]] Result<Preview> previewRestore(const QDir &root, const QString &id,
                                            const QString &newName = {}, Cancel cancel = {});
[[nodiscard]] Result<Preview> previewPurge(const QDir &root, const QString &id, Cancel cancel = {});
// Delete 和 Purge 必须传 DeletePermanently，只有旧条目的 Purge 还需输入原名。
[[nodiscard]] Result<Change> apply(const Preview &preview, Confirmation confirmation,
                                   const QString &typedName = {}, Cancel cancel = {});
// 兼容尚未改名或移入回收站的旧实例，空字符串表示还未分配 ID。
[[nodiscard]] Result<QString> instanceId(const QDir &game);
// 仅 GUI 线程使用。同步当前页及 AppContext 中相同游戏根的副本，保留各自启动方式。
void refreshInstances(DotMinecraft &minecraft);
} // namespace zml::instances
