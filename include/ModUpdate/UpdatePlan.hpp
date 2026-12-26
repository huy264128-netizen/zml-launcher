#pragma once

#include "Download/DownloadRange.hpp"
#include "GameInstance/version.hpp"
#include "ModLibrary/InstanceModManager.hpp"
#include "ModSource/ModResolver.hpp"
#include <QMap>
#include <atomic>

namespace ModUpdate {
template <class T> using Result = std::expected<T, QString>;
using Cancellation = std::shared_ptr<std::atomic_bool>;

// 查询方只接收平台 ID、筛选项和用户明确选择查询的整合包摘要。
// 每个后台任务在自己的线程构造来源，查询和解算期间不访问界面或账号。
struct Source {
  QString id;
  ModInfoLookup lookup;
  std::function<Result<ModRef>(const QString &sha512)> archive;
  Cancellation cancelled;
  RangeLookup ranges; // 可注入分段来源，优先于默认的下载后端。
};
[[nodiscard]] Source modrinth(Cancellation cancelled = {});

struct Target {
  QDir root;
  QDir instance;
  ModHashIndex hashes;
  InstanceModIndex index;
  VersionSpec spec;
  QString loader;
  bool versionAsInstance = false;
  std::optional<FileIdentity> directoryId;
  bool allowMetadataRanges =
      false; // 下载后端能力快照，工作线程不访问管理器对象。
  [[nodiscard]] ModLibrary library() const { return ModLibrary(root, hashes); }
};

struct Candidate {
  ModRef project;
  QString title;
  QString fileName;
  ModRelease current;
  QList<ModRelease> upgrades;
  QString archiveSha512;
};

// 校验实例、版本、目录和索引的对应关系，不写文件。
[[nodiscard]] Result<void> checkTarget(const Target &target);

struct Catalog {
  Target target;
  QList<InstalledModRecord> records;
  QList<Candidate> projects;
  std::optional<ModFile> manifest;
  ModRelease::Channel channel = ModRelease::Channel::Stable;
  QStringList notes;
  QStringList errors;
};

struct Details;
// 预览与执行共享同一份只读计划，包含实例快照、前后摘要和解压目录租约。
using Plan = std::shared_ptr<const Details>;
[[nodiscard]] bool executable(const Plan &plan);
[[nodiscard]] QString preview(const Plan &plan);
[[nodiscard]] QDir planInstance(const Plan &plan);

// 以下函数为同步的后台操作。预览可分段读取远程清单，不提交 JAR
// 下载或发布实例文件。 只读预览可指定当前索引，不触发重建和 mods.json
// 的持久化。
enum class IndexMode { Refresh, Snapshot };
[[nodiscard]] Catalog checkMods(const Target &target, const Source &source,
                                ModRelease::Channel channel,
                                IndexMode mode = IndexMode::Refresh);
// 已安装文件名 → 精确发布 ID，空 ID 在可用升级中自动选版。未勾选项固定。
[[nodiscard]] Plan planMods(const Catalog &catalog,
                            const QMap<QString, QString> &selection,
                            const Source &source,
                            std::optional<ModRef> install = {});
[[nodiscard]] Result<Candidate> checkPack(const Target &target,
                                          const Source &source,
                                          ModRelease::Channel channel);
[[nodiscard]] Plan planPack(const Target &target, const QString &archive,
                            bool associate = false,
                            const ModFile *expectedArchive = nullptr,
                            const QString &expectedOriginal = {});
[[nodiscard]] Plan planUndo(const Target &target);
} // namespace ModUpdate
