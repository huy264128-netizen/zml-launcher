#pragma once

#include "Download/DownloadManager.hpp"
#include "GameInstance/version.hpp"
#include "ModSource/ModInfo.hpp"

#include <QObject>
#include <atomic>
#include <expected>
#include <memory>

class DotMinecraft;
struct Modpack;

namespace PackMigration {
template <class T> using Result = std::expected<T, QString>;
using Cancellation = std::shared_ptr<std::atomic_bool>;

struct Request {
  QDir root;
  QDir instance;
  VersionSpec current;
  QString newName;
  bool copySaves = true;
};

enum class Kind { Added, Removed, Replaced, Kept, Omitted };
struct Change {
  Kind kind;
  QString item;
  QString before;
  QString after;
  QString reason;
};

struct Preview {
  Request request;
  VersionSpec target;
  QString packName, previousRelease, targetRelease, source;
  QList<Change> dependencies, files;
  QStringList warnings, blockers;
  qint64 downloadBytes = 0;
  qint64 copyBytes = 0;
  qsizetype saveFiles = 0;
};

// 预览只读实例，在后台调用。计划保管解压目录与文件摘要，执行不再重新选包。
struct PlanData;
using Plan = std::shared_ptr<const PlanData>;
[[nodiscard]] Result<Plan> planModrinth(Request request, const QString &archive,
                                        Cancellation cancel = {});
// 仅接收已经由来源层核验、下载并完成 linkFiles 的 CurseForge 包，不读取 API
// Key。
struct ResolvedPack {
  std::shared_ptr<const Modpack> pack;
  // 由 ModUpdate::verifiedCurseForgeReleases(*pack, cancel)
  // 在来源工作线程提供。
  QList<ModInfo> pinned;
};
[[nodiscard]] Result<Plan> planResolved(Request request, ResolvedPack resolved,
                                        Cancellation cancel = {});
[[nodiscard]] Preview preview(const Plan &plan);
[[nodiscard]] bool executable(const Plan &plan);

struct UndoData;
using Undo = std::shared_ptr<const UndoData>;
struct Outcome {
  QDir instance;
  QString configurationVersion;
  QString managedVersion;
  bool reused = false;
  int javaMajor = 0;
  QString javaRequirementLabel;
  QStringList warnings;
  Undo undo;
};

// 用户确认后在后台调用。完整保留新实例，仅移出实例列表，返回保管位置。
[[nodiscard]] Result<QString> undo(const Undo &token, Cancellation cancel = {});

// 在下载管理器线程构造及调用，一次一项。目录按值保存，AppContext
// 与下载管理器须保持有效。
// 成功或撤销后由调用方在界面线程重新扫描。操作本身不会选择实例、启动游戏或写账号。
class Operation final : public QObject {
  Q_OBJECT
public:
  Operation(DownloadManager &downloads, const DotMinecraft &root,
            QObject *parent = nullptr);
  ~Operation() override;
  void start(Plan plan);
  void cancel();

signals:
  void progress(const QString &message);
  void taskAdded(DownloadTaskPtr task);
  void succeeded(const PackMigration::Outcome &outcome);
  void failed(const QString &message);

private:
  struct State;
  std::unique_ptr<State> state;
};
} // namespace PackMigration

Q_DECLARE_METATYPE(PackMigration::Outcome)
