#include "ModLibrary/ResourceInstaller.hpp"
#include <QCoreApplication>
#include <QTemporaryDir>
#include <QTimer>
#include <QPointer>
#include <QtConcurrentRun>

namespace {
using Result = std::expected<ResourceInstall, QString>;
using Added = std::function<void(DownloadTaskPtr)>;
using Done = std::function<void(Result)>;

class Operation final : public QObject {
  Q_DECLARE_TR_FUNCTIONS(Operation)
public:
  Operation(DownloadManager &manager, InstanceResources resources,
            ResourceTarget target, ModRef ref, ModFile file,
            InstanceModLock::Ptr reservation, Added added, Done done)
      : QObject(&manager), manager(manager), resources(std::move(resources)),
        target(std::move(target)), ref(std::move(ref)), file(std::move(file)),
        reservation(std::move(reservation)), added(std::move(added)),
        done(std::move(done)) {
    timer.setInterval(300);
    connect(&manager, &DownloadManager::taskChanged, this,
            [this](const DownloadTaskPtr &changed) {
              if (task && task == changed)
                inspect();
            });
    connect(&timer, &QTimer::timeout, this, [this] {
      const QPointer<Operation> guard(this);
      const auto current = task;
      if (current)
        this->manager.refreshTask(current);
      if (guard) inspect();
    });
  }

  void step() {
    (void)QtConcurrent::run([resources = resources, target = target, ref = ref,
                             file = file, lease = staging, lock = reservation] {
      return resources.install(
          target, ref, file, lease ? lease->filePath(file.fileName) : QString{},
          lock);
    }).then(this, [this](Result result) {
      if (!result || !result->needsDownload)
        return finish(std::move(result));
      if (staging)
        return finish(std::unexpected(tr("下载完成后未找到资源文件。")));
      QStringList urls;
      for (const auto &url : std::as_const(file.urls)) {
        if (url.isValid() && url.scheme() == "https" && !url.host().isEmpty() &&
            url.userInfo().isEmpty())
          urls.append(url.toString(QUrl::FullyEncoded));
      }
      if (urls.isEmpty())
        return finish(std::unexpected(tr("暂无可用的 HTTPS 下载地址。")));
      staging = std::make_shared<QTemporaryDir>();
      if (!staging->isValid())
        return finish(std::unexpected(tr("无法创建资源下载暂存目录。")));
      const QPointer<Operation> guard(this);
      const auto created = manager.downloadFor(DownloadTask::Category::Resource, urls,
                                 staging->path(), file.fileName);
      if (!guard) return;
      task = created;
      if (!task)
        return finish(std::unexpected(tr("无法开始下载模组。请检查「下载中心」的任务状态后重试。")));
      timer.start();
      if (added)
        added(task);
      if (guard) inspect();
    });
  }

private:
  void inspect() {
    if (!task)
      return;
    switch (task->state()) {
    case DownloadTask::State::Complete:
      timer.stop();
      task.reset();
      step();
      break;
    case DownloadTask::State::Failed:
    case DownloadTask::State::Removed:
      // 不把来源可能签名的 URL 或完整后端错误复制到资源界面。
      task.reset();
      finish(std::unexpected(tr("资源下载失败或已取消，请在下载中心查看任务。")));
      break;
    default:
      break;
    }
  }
  void finish(Result result) {
    timer.stop();
    reservation.reset();
    deleteLater();
    done(std::move(result));
  }

  DownloadManager &manager;
  InstanceResources resources;
  ResourceTarget target;
  ModRef ref;
  ModFile file;
  InstanceModLock::Ptr reservation;
  Added added;
  Done done;
  std::shared_ptr<QTemporaryDir> staging;
  DownloadTaskPtr task;
  QTimer timer;
};
} // namespace

void installResource(DownloadManager &downloads, InstanceResources resources,
                     ResourceTarget target, ModRef ref, ModFile file,
                     Added added, Done done) {
  auto lease = InstanceModLock::acquire(resources.instance());
  if (!lease)
    return done(std::unexpected(lease.error()));
  auto *operation = new Operation(
      downloads, std::move(resources), std::move(target), std::move(ref),
      std::move(file), std::move(*lease), std::move(added), std::move(done));
  operation->step();
}
