#include "ModLibrary/ResourceInstaller.hpp"
#include "File/ResourceZip.hpp"
#include <QCoreApplication>
#include <QPointer>
#include <QPromise>
#include <QRegularExpression>
#include <QTimer>
#include <QtConcurrentRun>
#include <algorithm>

namespace {
using Result = std::expected<ResourceInstall, QString>;
using Added = std::function<void(DownloadTaskPtr)>;
using Done = std::function<void(Result)>;

bool usableUrl(const QUrl &url) {
  return url.isValid() && url.scheme() == "https" && !url.host().isEmpty() &&
         url.userInfo().isEmpty();
}

// 归档下载与实例无关。任务完成前由下载管理器持有暂存目录，完成后交给调用方。
class Transfer final : public QObject {
  Q_DECLARE_TR_FUNCTIONS(Operation)
public:
  explicit Transfer(DownloadManager &manager)
      : QObject(&manager), manager(manager) {
    connect(&manager, &DownloadManager::taskChanged, this,
            [this](const DownloadTaskPtr &changed) {
              if (task && task == changed)
                inspect();
            });
    connect(&timer, &QTimer::timeout, this, [this] {
      const QPointer<Transfer> guard(this);
      const auto current = task;
      if (current)
        this->manager.refreshTask(current);
      if (guard)
        inspect();
    });
  }

  QFuture<ArchiveDownload> start(const ModFile &file, const Added &added) {
    promise.start();
    auto future = promise.future();
    QStringList urls;
    for (const auto &url : file.urls)
      if (usableUrl(url))
        urls.append(url.toString(QUrl::FullyEncoded));
    if (urls.isEmpty())
      finish(std::unexpected(tr("暂无可用的 HTTPS 下载地址。")));
    else if (!staging->isValid())
      finish(std::unexpected(tr("无法创建资源下载暂存目录。")));
    else {
      const QPointer<Transfer> guard(this);
      const auto created =
          manager.downloadFor(DownloadTask::Category::Resource, urls,
                              staging->path(), file.fileName);
      if (!guard)
        return future;
      task = created;
      if (!task) {
        finish(std::unexpected(
            tr("无法开始下载资源。请检查「下载中心」的任务状态后重试。")));
        return future;
      }
      timer.start(300);
      if (added)
        added(task);
      if (guard)
        inspect();
    }
    return future;
  }

private:
  void inspect() {
    if (!task)
      return;
    if (task->state() == DownloadTask::State::Complete)
      finish(staging);
    else if (task->state() == DownloadTask::State::Failed ||
             task->state() == DownloadTask::State::Removed)
      finish(
          std::unexpected(tr("资源下载失败或已取消，请在下载中心查看任务。")));
  }

  void finish(ArchiveDownload result) {
    timer.stop();
    task.reset();
    deleteLater();
    promise.addResult(std::move(result));
    promise.finish();
  }

  DownloadManager &manager;
  QPromise<ArchiveDownload> promise;
  std::shared_ptr<QTemporaryDir> staging = std::make_shared<QTemporaryDir>();
  DownloadTaskPtr task;
  QTimer timer;
};

class Operation final : public QObject {
  Q_DECLARE_TR_FUNCTIONS(Operation)
public:
  Operation(DownloadManager &manager, InstanceResources resources,
            ResourceTarget target, ModRef ref, ModFile file,
            InstanceModLock::Ptr reservation, Added added, Done done)
      : QObject(&manager), manager(manager), resources(std::move(resources)),
        target(std::move(target)), ref(std::move(ref)), file(std::move(file)),
        reservation(std::move(reservation)), added(std::move(added)),
        done(std::move(done)) {}

  void step(std::shared_ptr<QTemporaryDir> staging = {}) {
    (void)QtConcurrent::run([resources = resources, target = target, ref = ref,
                             file = file, lease = staging, lock = reservation] {
      return resources.install(
          target, ref, file, lease ? lease->filePath(file.fileName) : QString{},
          lock);
    }).then(this, [this, downloaded = bool(staging)](Result result) {
      if (!result || !result->needsDownload)
        return finish(std::move(result));
      if (downloaded)
        return finish(std::unexpected(tr("下载完成后未找到资源文件。")));
      auto *transfer = new Transfer(manager);
      (void)transfer->start(file, added)
          .then(this, [this](ArchiveDownload result) {
            if (!result)
              return finish(std::unexpected(result.error()));
            step(std::move(*result));
          });
    });
  }

private:
  void finish(Result result) {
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
};
} // namespace

bool isModpackArchive(const ModFile &file, const QString &sourceId) {
  static const QRegularExpression sha1(R"(\A[0-9a-f]{40}\z)");
  static const QRegularExpression sha512(R"(\A[0-9a-f]{128}\z)");
  if (!ResourceZip::validName(file.fileName) || file.size <= 0 ||
      file.size > 4LL * 1024 * 1024 * 1024 ||
      !std::ranges::any_of(file.urls, usableUrl))
    return false;
  const bool hasSha1 = sha1.match(file.hashes.value("sha1")).hasMatch();
  if (sourceId == "curseforge")
    return file.fileName.endsWith(".zip", Qt::CaseInsensitive) && hasSha1;
  return sourceId == "modrinth" &&
         file.fileName.endsWith(".mrpack", Qt::CaseInsensitive) &&
         (hasSha1 || sha512.match(file.hashes.value("sha512")).hasMatch());
}

QFuture<ArchiveDownload> downloadModpackArchive(DownloadManager &downloads,
                                                const QString &sourceId,
                                                const ModFile &file,
                                                Added added) {
  if (!isModpackArchive(file, sourceId))
    return QtFuture::makeReadyValueFuture(
        ArchiveDownload(std::unexpected(QCoreApplication::translate(
            "ModLibrary", "整合包文件或校验信息无效。"))));
  auto *transfer = new Transfer(downloads);
  return transfer->start(file, added)
      .then(QtFuture::Launch::Async,
            [file](ArchiveDownload archive) -> ArchiveDownload {
              if (!archive)
                return archive;
              if (!ModLibrary::checkFile((*archive)->filePath(file.fileName),
                                         file))
                return std::unexpected(QCoreApplication::translate(
                    "ModLibrary", "整合包文件未通过大小或摘要校验。"));
              return archive;
            });
}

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
