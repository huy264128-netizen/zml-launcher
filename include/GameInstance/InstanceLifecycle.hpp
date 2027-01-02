#pragma once

#include "ModLibrary/InstanceMods.hpp"
#include <QDateTime>
#include <QJsonObject>
#include <expected>

// 同步本地 I/O，供后台线程使用。只接收路径和值快照，不读 AppContext 或账号。
// game 必须是 <游戏根>/instances/<名称> 或 versions/<非托管名称>。
// 更新任务已经持有实例锁时传入同一 reservation，避免重复加锁。
namespace zml::lifecycle {
template <typename T> using Result = std::expected<T, QString>;
using Reservation = InstanceModLock::Ptr;

enum class SnapshotSource { Manual, BeforeRestore, Update, Sync };

struct ChangeCounts {
  qsizetype added = 0;
  qsizetype modified = 0;
  qsizetype removed = 0;
};

struct Snapshot {
  QString path;
  QString label;
  QString world; // 空表示实例快照
  QDateTime created;
  qsizetype files = 0;
  qint64 bytes = 0;
  int sequence = 0; // 配置修订版从 1 递增，实例快照或世界快照为 0
  bool baseline = true;
  SnapshotSource source = SnapshotSource::Manual;
  ChangeCounts changes{};
  QString error{};        // 配置链损坏时只禁用依赖它的版本
  bool restarted = false; // 无法重建上一版本时，保存当前状态作为新的独立基线
};

enum class ChangeKind { Added, Modified, Removed };
enum class ChangeArea { Version, Runtime, Mod, File };
struct TextChange {
  ChangeKind kind;
  int line; // 删除对应原文件行号，新增对应目标文件行号，均从 1 开始
  QString text;
};
struct SnapshotChange {
  ChangeKind kind;
  ChangeArea area;
  QString key;
  QJsonValue before, after;
  QList<TextChange> lines{}; // 只在比较时为小型文本配置生成，不存入快照
};
struct SnapshotDiff {
  QString from, to;
  ChangeCounts counts;
  QList<SnapshotChange> entries;
};

struct World {
  QString name; // saves 的直接子目录名，不改写 level.dat 的 LevelName
  QDateTime modified;
  qint64 bytes = 0;
  QString error; // 个别世界被锁定或损坏时，其他世界仍可正常管理
};

struct PreparedChange;
// preview 固定来源和目标的内容摘要。确认后只能原样提交，不能修改目标或跳过复核。
class RestorePreview {
public:
  [[nodiscard]] QString instance() const;
  [[nodiscard]] QString world() const;
  [[nodiscard]] QString format() const;
  [[nodiscard]] QJsonObject versions() const;
  [[nodiscard]] QStringList added() const;
  [[nodiscard]] QStringList changed() const;
  [[nodiscard]] QStringList removed() const;
  [[nodiscard]] qint64 bytes() const;
  [[nodiscard]] bool createsTarget() const;
  [[nodiscard]] bool createsVersion() const;
  [[nodiscard]] bool configurationOnly() const;

private:
  explicit RestorePreview(std::shared_ptr<const PreparedChange> data);
  std::shared_ptr<const PreparedChange> data;
  friend struct PreparedChange;
  friend Result<QString> restore(const RestorePreview &, Reservation);
};

[[nodiscard]] Result<QList<Snapshot>> snapshots(const QDir &game);
// 实例快照对实例数据独立建清单，不依赖前一个版本或启动器的操作记录。
[[nodiscard]] Result<QString> createSnapshot(const QDir &game, const QString &label,
                                             Reservation reservation = {});
// 配置修订版只跟踪实例运行配置、模组与配置文件。保存后返回可交给 previewRestore 的路径。
[[nodiscard]] Result<QString> createConfigurationVersion(const QDir &game, const QString &label,
                                                         SnapshotSource source = SnapshotSource::Manual,
                                                         Reservation reservation = {});
[[nodiscard]] Result<QList<Snapshot>> configurationVersions(const QDir &game);
// 比较方向是 from → to。to 为空时重新扫描磁盘。比较与预览均不写入游戏目录。
[[nodiscard]] Result<SnapshotDiff> compareSnapshots(const QDir &game, const QString &from,
                                                    const QString &to = {}, Reservation reservation = {});
[[nodiscard]] Result<QString> createWorldSnapshot(const QDir &game, const QString &world,
                                                  const QString &label, Reservation reservation = {});

// 本地导入分流。true 使用实例预览，false 交给 Modrinth / CurseForge 安装器。
[[nodiscard]] Result<bool> isInstanceImport(const QString &path);

enum class ArchiveKind { Backup, Export, Prism };
// 备份含世界和截图，导出不含世界、截图和本机选项。目标必须是新文件。
[[nodiscard]] Result<void> writeArchive(const QDir &game, const QString &path, ArchiveKind kind,
                                        Reservation reservation = {});
// 标准世界 ZIP，根目录含 level.dat。只导出本地文件，不执行传输。
[[nodiscard]] Result<void> exportWorld(const QDir &game, const QString &world, const QString &path,
                                       Reservation reservation = {});

[[nodiscard]] Result<RestorePreview> previewCopy(const QDir &game, const QString &newName,
                                                 Reservation reservation = {});
// 导入新实例，可转换的自定义 Prism 组件使用版本绑定实例。支持 ZML ZIP 和 Prism Launcher / MultiMC 目录或 ZIP。
[[nodiscard]] Result<RestorePreview> previewImport(const QDir &root, const QString &path,
                                                   const QString &newName);
// 原位恢复本实例的实例快照、配置修订版或完整 ZML 备份，预览与提交之间允许释放实例锁。
[[nodiscard]] Result<RestorePreview> previewRestore(const QDir &game, const QString &path,
                                                    Reservation reservation = {});
// path 可为世界快照、带 level.dat 的文件夹或标准世界 ZIP。允许恢复到新名字。
[[nodiscard]] Result<RestorePreview> previewWorldRestore(const QDir &game, const QString &world,
                                                         const QString &path, Reservation reservation = {});
// 仅此步骤写入实例。替换已有数据时返回恢复前快照路径，创建时返回空字符串。
[[nodiscard]] Result<QString> restore(const RestorePreview &preview, Reservation reservation = {});

[[nodiscard]] Result<QList<World>> worlds(const QDir &game, Reservation reservation = {});
// 核对列表中 level.dat 的文件身份，复制到禁用存档目录，返回带本地时间的副本名。
[[nodiscard]] Result<QString> backupDisabledWorld(const QDir &game, const QString &world,
                                                  bool enabled, const FileIdentity &levelId);
[[nodiscard]] Result<void> renameWorld(const QDir &game, const QString &world, const QString &newName,
                                       Reservation reservation = {});
// 成功生成可恢复的世界快照后才移出 saves，返回快照路径。
[[nodiscard]] Result<QString> archiveWorld(const QDir &game, const QString &world,
                                           Reservation reservation = {});
} // namespace zml::lifecycle
