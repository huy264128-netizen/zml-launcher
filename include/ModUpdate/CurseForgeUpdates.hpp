#pragma once

#include "ModUpdate/UpdateOperation.hpp"

struct Modpack;

namespace ModUpdate {
// 在执行查询的工作线程构造、使用和释放。不按本地文件名或摘要猜测来源。
// 只在 CurseForgeSource 中使用本次进程已授权的密钥。
[[nodiscard]] Source curseForge(Cancellation cancelled = {});
[[nodiscard]] Result<Source> sourceFor(const QString &sourceId,
                                       Cancellation cancelled = {});

// 保持 Modrinth 的现有查询和选版行为。CurseForge 包内项目固定到清单，
// 参与依赖检查，但不提供脱离清单的单项升级。
[[nodiscard]] Catalog checkSourceMods(const Target &target,
                                      const Source &source,
                                      ModRelease::Channel channel,
                                      IndexMode mode = IndexMode::Refresh);

struct SourcePlanData;
// 保留预览时的分发及发布信息。确认时复核后才把只读计划交给原有事务。
// 现有 Modrinth 计划及离线撤销可直接放进同一个队列。
class SourcePlan {
public:
  SourcePlan(Plan plan);
  [[nodiscard]] bool executable() const;
  [[nodiscard]] QString preview() const;
  [[nodiscard]] QDir instance() const;
  // 在 DownloadManager 所在线程调用，所有回调也在此线程执行。
  void apply(DownloadManager &downloads, TaskAdded added,
             std::function<void(Result<void>)> finished,
             Cancellation cancelled = {}, ModWriteGuard beforeWrite = {}) const;

private:
  friend struct SourcePlanData;
  explicit SourcePlan(std::shared_ptr<const SourcePlanData> data);
  std::shared_ptr<const SourcePlanData> data;
};

// 同步后台入口。selection 为已安装文件名 → 精确发布 ID 或空 ID（自动选版），空表仅检查依赖。
[[nodiscard]] SourcePlan planSourceMods(const Catalog &catalog,
                                        const QMap<QString, QString> &selection,
                                        const Source &source);

// 默认沿用已记录的可选项目。首次关联仅从 mods.json 识别可选模组，
// 可选资源包和光影需显式选择 IncludeAll。预览不下载清单中的文件。
enum class OptionalFiles { KeepInstalled, IncludeAll };

// 旧版导入只在 mods.json 记录来源。先选择原包核对已安装的固定文件，
// 确认后仅建立清单记录。未关联的实例不会自动按项目名匹配整合包。
[[nodiscard]] SourcePlan
associateCurseForgePack(const Target &target, const QString &path,
                        OptionalFiles optional = OptionalFiles::KeepInstalled,
                        Cancellation cancelled = {});

// 对已有 CurseForge 来源记录，使用用户明确选定的新版导出 ZIP 或 manifest.json。
[[nodiscard]] SourcePlan
planCurseForgePack(const Target &target, const QString &path,
                   OptionalFiles optional = OptionalFiles::KeepInstalled,
                   Cancellation cancelled = {});

// 供跨版本迁移使用。在 PackImport::linkFiles 后的工作线程调用，按目标包的
// 运行版本重新核对暂存文件和分发许可。返回值仅含精确发布，不应持久化直链。
[[nodiscard]] Result<QList<ModInfo>>
verifiedCurseForgeReleases(const Modpack &pack, Cancellation cancelled = {});
} // namespace ModUpdate
