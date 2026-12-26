#pragma once
#include "Agent/DiagnosticRun.hpp"
#include "Agent/ToolSpec.hpp"
#include "Download/DownloadTask.hpp"
#include "ModLibrary/InstanceMods.hpp"

class AppContext;
class DownloadManager;
class RunSessionManager;
namespace zml::agent {
struct FileEdits;
namespace detail::maintenance { struct Workspace; }
// 审批只影响执行方式。可用工具由实例和本机服务决定。
enum class InstanceApproval {
  Logs,
  ReadFiles,
  Runtime,
  Online,
  WriteFiles,
  DeleteFile,
  Instances,
  Restore,
  Run,
  VersionOnline,
  RuntimeSettings,
  InstallJava,
  SwitchVersion,
  InstallVersion,
  RepairVersion,
  Mods,
  InstallMods,
  CurseForgeOnline,
  ModImpact,
  UndoMods,
  ResourcePreview,
  ChangeResources,
  InstallResources,
  BackupWorld,
  DownloadRead,
  PauseDownload,
  ResumeDownload,
  StorageRead
};
[[nodiscard]] std::optional<InstanceApproval>
queryApproval(const QString &tool, const QJsonObject &args);
[[nodiscard]] std::optional<InstanceApproval>
changeApproval(const QString &tool, const QJsonObject &args);

// GUI 线程取得快照。绝对路径、文件身份和本地操作闭包不进入模型上下文。
struct InstanceTarget {
  QString directory, name, minecraft;
  QJsonObject info;
  std::function<QJsonObject()> java;
  std::function<QList<InstalledModRecord>()> mods;
  std::optional<FileIdentity> identity;
  QueryTool installation, resources, history, sync, catalog;
  ReviewTool changeMod;
  bool canDownloadMods = false;
  ReviewTool changeInstance, controlRun;
  AsyncTool runStatus, jniMetrics, jniThreads;
  std::function<QList<ToolSpec>()> historyExtensions;
  std::function<QString()> maintenanceProgress;
  // 仅在已确认的文件写入期间持有。生产目录与启动、同步和快照共用跨进程锁。
  using ReserveFiles = std::function<std::shared_ptr<const void>()>;
  ReserveFiles reserveFiles;
  DiagnosticRunSource diagnosticRun; // 仅在 GUI 线程取得诊断快照。
  QList<ToolSpec> versionExtensions;
  [[nodiscard]] bool sameInstance(const InstanceTarget &other) const {
    return directory == other.directory && identity == other.identity;
  }
  [[nodiscard]] bool current() const;
  QStringList modSources{"modrinth"};
  QList<ToolSpec> modExtensions;
  QList<ToolSpec> resourceExtensions;
  QList<ToolSpec> downloadExtensions;
};
using InstanceSource = std::function<QList<InstanceTarget>()>;
struct ModServices {
  DownloadManager *downloads = nullptr; // 所属线程绑定实例观察器，查询和操作分别审批。
  std::function<void(DownloadTaskPtr)> taskAdded;
  ModChangeGuards protection;
};
struct InstanceServices {
  // 只在 GUI 线程访问。会话管理器与 AppContext 的生命周期由启动页保证。
  RunSessionManager *sessions = nullptr;
  std::function<bool()> launchReady;
  using Refresh =
      std::function<void(const QString &root, const QString &restoredName)>;
  Refresh instancesChanged;
  std::shared_ptr<detail::maintenance::Workspace> maintenance;
};
[[nodiscard]] QList<InstanceTarget>
instanceTargets(const AppContext &context, ModServices mods = {},
                InstanceServices services = {});
[[nodiscard]] std::shared_ptr<FileEdits> createFileEdits();
[[nodiscard]] bool safeAssistantAnswer(const QString &text);
[[nodiscard]] QString instanceInstructions();
[[nodiscard]] ToolSpec questionTool(AsyncTool ask);
[[nodiscard]] QList<ToolSpec>
instanceTools(const InstanceTarget &target,
              const std::shared_ptr<FileEdits> &edits = createFileEdits());
} // namespace zml::agent
