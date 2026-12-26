#include "../ModUpdate/Update_p.hpp"
#include "InstallVersion/ManagedInstall.hpp"
#include "ModUpdate/UpdateOperation.hpp"
#include "Staging_p.hpp"

#include <QCoreApplication>
#include <QPointer>
#include <QThread>
#include <QTimer>
#include <QtConcurrentRun>

namespace PackMigration {
namespace {
using Runtime = std::optional<Version>;

QString managedName(const VersionSpec &spec) {
  auto name = "[Managed]" + spec.minecraftVersion;
  if (!spec.fabricVersion.isEmpty())
    name += "-Fabric-" + spec.fabricVersion;
  else if (!spec.quiltVersion.isEmpty())
    name += "-Quilt-" + spec.quiltVersion;
  else if (!spec.forgeVersion.isEmpty())
    name += "-Forge-" + spec.forgeVersion;
  else if (!spec.neoforgeVersion.isEmpty())
    name += "-NeoForge-" + spec.neoforgeVersion;
  return name;
}

// 按启动器扫描顺序查找精确的托管版本。页面持有的列表可能尚未刷新，必须重新读取磁盘。
Result<Runtime> findRuntime(const Plan &plan, Version probe,
                            const Cancellation &cancel) {
  return fs::run([&]() -> Runtime {
    checkCancel(cancel);
    const auto &req = plan->view.request;
    const auto held = fs::reserve(req.instance, {});
    verifySource(*plan);
    const QDir versions(req.root.filePath("versions"));
    auto target = plan->view.target;
    target.managed = true;
    const auto slot = managedName(target);
    for (const auto &name :
         versions.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
      checkCancel(cancel);
      probe.directory = QDir(versions.filePath(name));
      if (!fs::safeName(name) ||
          !ModUpdate::safeParents(probe.directory, "zml/version.json") ||
          !ModUpdate::safeParents(probe.directory, name + ".json") ||
          !probe.loadJson() || !probe.canUseForIndependentInstance() ||
          probe.spec != target)
        continue;
      verifyRuntime(req.root, probe, target, cancel);
      return probe;
    }
    require(fs::safeName(slot), QCoreApplication::translate("PackMigration", "自动生成的托管版本名无效。"));
    return {};
  });
}
} // namespace

struct Operation::State {
  Operation &owner;
  DownloadManager &downloads;
  DotMinecraft root;
  Plan plan;
  Cancellation cancel = std::make_shared<std::atomic_bool>(false);
  std::unique_ptr<GameInstaller> installer;
  DownloadTaskPtr transfer;
  bool started = false;
  bool finished = false;

  State(Operation &owner, DownloadManager &downloads, const DotMinecraft &root)
      : owner(owner), downloads(downloads), root(root) {}

  void fail(const QString &message) {
    if (finished)
      return;
    finished = true;
    plan.reset();
    emit owner.failed(cancel->load() ? QCoreApplication::translate("PackMigration", "已取消，未发布新实例。")
                                     : message);
  }

  bool report(const QString &message) {
    QPointer<Operation> guard(&owner);
    emit owner.progress(message);
    return !guard.isNull();
  }

  void run(Plan value) {
    if (started)
      return;
    started = true;
    if (!executable(value) || root.dotMinecraftDirectory.absolutePath() !=
                                  value->view.request.root.absolutePath())
      return fail(QCoreApplication::translate("PackMigration", "迁移计划不可执行或游戏目录已经更改。"));
    plan = std::move(value);
    const auto &name = plan->view.request.newName;
    if (sameName(root.selectedInstance, name))
      return fail(QCoreApplication::translate("PackMigration", "名称与当前选中记录冲突。"));
    for (const auto &node : std::as_const(root.instanceNodes))
      if (sameName(node.parent, name) || sameName(node.child, name))
        return fail(QCoreApplication::translate("PackMigration", "名称与现有分组冲突。"));
    if (!report(QCoreApplication::translate("PackMigration", "正在复核原实例和托管版本…")))
      return;
    (void)QtConcurrent::run(findRuntime, plan, Version(root.appContext.get()),
                            cancel)
        .then(&owner, [this](Result<Runtime> result) {
          if (!result)
            return fail(result.error());
          if (cancel->load())
            return fail({});
          if (result->has_value())
            stage(std::move(**result), true);
          else
            install();
        });
  }

  void install() {
    // 迁移安装器只按需获取清单。销毁它可以阻止迟到的安装回调继续迁移。
    installer = std::make_unique<GameInstaller>(downloads, nullptr, false);
    QObject::connect(installer.get(), &GameInstaller::installationTaskAdded,
                     &owner,
                     [this](const QString &, const DownloadTaskPtr &task) {
                       emit owner.taskAdded(task);
                     });
    auto *job = new ManagedInstall(*installer, root, plan->view.target, &owner);
    QObject::connect(job, &ManagedInstall::installing, &owner,
                     &Operation::progress);
    QObject::connect(job, &ManagedInstall::failed, &owner,
                     [this](const QString &msg, const QString &path) {
                       fail(path.isEmpty() ? msg : msg + '\n' + path);
                     });
    QObject::connect(job, &ManagedInstall::succeeded, &owner,
                     [this](const Version &version) { stage(version, false); });
    if (report(QCoreApplication::translate("PackMigration", "正在准备目标包锁定的 Minecraft 和加载器…")))
      job->start(plan->view.request.newName);
  }

  void stage(Version runtime, bool reused) {
    if (cancel->load())
      return fail({});
    // succeeded 可能在安装器信号栈中同步发出，延迟释放。
    if (installer)
      installer.release()->deleteLater();
    if (!report(reused ? QCoreApplication::translate("PackMigration", "复用已验证的托管版本，正在暂存整合包…")
                       : QCoreApplication::translate("PackMigration", "目标运行环境已安装，正在暂存整合包…")))
      return;
    (void)QtConcurrent::run(prepare, plan, root.modLibrary(), cancel)
        .then(&owner, [this, runtime,
                       reused](Result<std::shared_ptr<Stage>> result) {
          if (!result)
            return fail(result.error());
          if (cancel->load())
            return fail({});
          if (!report(
                  QCoreApplication::translate("PackMigration", "正在校验、下载并应用目标文件到隔离目录…")))
            return;
          const QPointer<Operation> guard(&owner);
          // 即使界面先销毁，事务提交或回退结束前仍保持隔离目录的所有权。
          ModUpdate::apply(
              downloads, (*result)->update,
              [guard](const DownloadTaskPtr &task) {
                if (guard) {
                  guard->state->transfer = task;
                  emit guard->taskAdded(task);
                }
              },
              [guard, stage = *result, runtime, reused](Result<void> applied) {
                if (!guard)
                  return;
                auto &state = *guard->state;
                state.transfer.reset();
                if (!applied)
                  return state.fail(applied.error());
                state.commit(stage, runtime, reused);
              },
              cancel);
        });
  }

  void commit(const std::shared_ptr<Stage> &stage, Version runtime,
              bool reused) {
    if (cancel->load())
      return fail({});
    if (!report(QCoreApplication::translate("PackMigration",
            "正在检查兼容性、复制本地数据、保存配置版本并发布新实例…")))
      return;
    (void)QtConcurrent::run(publish, stage, runtime, reused, cancel)
        .then(&owner, [this](Result<Outcome> result) {
          if (!result)
            return fail(result.error());
          finished = true;
          plan.reset();
          emit owner.succeeded(*result);
        });
  }
};

Operation::Operation(DownloadManager &downloads, const DotMinecraft &root,
                     QObject *parent)
    : QObject(parent), state(std::make_unique<State>(*this, downloads, root)) {
  Q_ASSERT(thread() == downloads.thread());
}

Operation::~Operation() { state->cancel->store(true); }

void Operation::start(Plan plan) {
  Q_ASSERT(QThread::currentThread() == thread());
  state->run(std::move(plan));
}

void Operation::cancel() {
  if (state->finished || state->cancel->exchange(true))
    return;
  // 不在下载管理器发出任务的信号栈内销毁安装器或取消后端任务。
  QTimer::singleShot(0, this, [this] {
    if (state->finished)
      return;
    if (state->installer) {
      state->installer.reset();
      state->fail({});
    } else if (state->transfer && !state->transfer->isTerminal()) {
      const auto task = state->transfer;
      state->downloads.cancelTask(task);
    }
  });
}
} // namespace PackMigration
