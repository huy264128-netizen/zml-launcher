#include "ModUpdate/UpdateOperation.hpp"
#include "Transaction_p.hpp"

#include <QCoreApplication>
#include <QTimer>
#include <QPointer>
#include <QtConcurrentRun>
#include <utility>

namespace ModUpdate {
namespace {
using Lease = std::shared_ptr<QTemporaryDir>;
using Received = std::function<void(Result<Lease>)>;

// 下载任务始终只在下载管理器线程访问。即使对话框关闭，在途文件也不会被提前清理。
class Transfer final : public QObject {
public:
  Transfer(DownloadManager &downloads, Cancellation cancel, Received received)
      : QObject(&downloads), downloads(downloads), cancel(std::move(cancel)),
        received(std::move(received)) {
    connect(&timer, &QTimer::timeout, this, [this] {
      const QPointer<Transfer> guard(this);
      if (task)
        this->downloads.refreshTask(task);
      if (guard) inspect();
    });
    connect(&downloads, &DownloadManager::taskChanged, this,
            [this](DownloadTaskPtr changed) {
              if (task && task == changed)
                inspect();
            });
  }

  void start(const ModFile &file, const TaskAdded &added, bool applying = false) {
    stopBatch = applying;
    if (cancelled(cancel))
      return finish(std::unexpected(QCoreApplication::translate("ModUpdate", "已取消，未更改实例。")));
    QStringList urls;
    for (const auto &url : file.urls)
      if (url.isValid() && url.scheme() == "https" && !url.host().isEmpty() &&
          url.userInfo().isEmpty())
        urls.append(url.toString(QUrl::FullyEncoded));
    if (urls.isEmpty() || !directory->isValid())
      return finish(std::unexpected(
          QCoreApplication::translate("ModUpdate", "缺少 HTTPS 下载地址或暂存目录不可用。")));
    if (!safeRelative(file.fileName) || file.fileName.contains('/'))
      return finish(std::unexpected(QCoreApplication::translate("ModUpdate", "下载文件名无效。")));
    // 每个下载独占一个临时目录，保留文件名方便在首页按项目识别进度。
    const QPointer<Transfer> guard(this);
    const auto created = downloads.downloadFor(DownloadTask::Category::ModUpdate, urls,
                                 directory->path(), file.fileName);
    if (!guard) return;
    task = created;
    if (!task)
      return finish(std::unexpected(QCoreApplication::translate("ModUpdate", "未能创建下载任务。")));
    if (added)
      added(task);
    if (!guard || !task)
      return;
    timer.start(300);
    inspect();
  }

private:
  void inspect() {
    if (!task)
      return;
    if (task->state() == DownloadTask::State::Complete)
      return finish(directory);
    if (task->state() == DownloadTask::State::Removed && stopBatch && cancel)
      cancel->store(true);
    if (task->state() == DownloadTask::State::Failed ||
        task->state() == DownloadTask::State::Removed)
      return finish(std::unexpected(QCoreApplication::translate("ModUpdate", "下载失败或任务被移除。")));
    // 下载管理器可能暂停在途任务。取消后立即释放实例锁，仍持有独立的临时
    // 目录，等待下载结束再清理，不会把迟到的结果交给已结束的事务。
    if (received && cancelled(cancel)) {
      auto callback = std::exchange(received, {});
      downloads.cancelTask(task);
      callback(std::unexpected(QCoreApplication::translate("ModUpdate", "已取消，未更改实例。")));
    }
  }
  void finish(Result<Lease> result) {
    timer.stop();
    task.reset();
    deleteLater();
    if (auto callback = std::exchange(received, {})) {
      if (cancelled(cancel))
        return callback(
            std::unexpected(QCoreApplication::translate("ModUpdate", "已取消，未更改实例。")));
      callback(std::move(result));
    }
  }
  DownloadManager &downloads;
  Cancellation cancel;
  bool stopBatch = false;
  Received received;
  QTimer timer;
  Lease directory = std::make_shared<QTemporaryDir>();
  DownloadTaskPtr task;
};

class Operation final : public QObject {
public:
  Operation(DownloadManager &downloads, Plan plan, TaskAdded added,
            std::function<void(Result<void>)> finished, Cancellation cancelled,
            ModWriteGuard beforeWrite)
      : QObject(&downloads), downloads(downloads),
        tx(std::make_shared<Transaction>(std::move(plan),
                                         std::move(cancelled), std::move(beforeWrite))),
        added(std::move(added)), finished(std::move(finished)) {}

  void run() {
    (void)QtConcurrent::run([tx = tx] {
      return tx->prepare();
    }).then(this, [this](Result<void> result) { next(std::move(result)); });
  }

private:
  void next(Result<void> result) {
    if (!result)
      return end(std::move(result));
    if (cancelled(tx->cancel))
      return end(std::unexpected(QCoreApplication::translate("ModUpdate", "已取消，未更改实例。")));
    if (tx->missing.isEmpty()) {
      (void)QtConcurrent::run([tx = tx] {
        return tx->commit();
      }).then(this, [this](Result<void> result) { end(std::move(result)); });
      return;
    }
    auto path = tx->missing.takeFirst();
    const auto payload = tx->plan->changes.value(path).after;
    auto *transfer = new Transfer(
        downloads, tx->cancel,
        [this, path, name = payload->file.fileName](Result<Lease> response) {
          if (!response)
            return end(std::unexpected(path + " · " + response.error()));
          (void)QtConcurrent::run([tx = tx, path, name,
                                   lease = std::move(*response)] {
            return tx->accept(path, lease->filePath(name));
          }).then(this, [this](Result<void> result) {
            next(std::move(result));
          });
        });
    transfer->start(payload->file, added, true);
  }
  void end(Result<void> result) {
    tx.reset();
    deleteLater();
    finished(std::move(result));
  }
  DownloadManager &downloads;
  std::shared_ptr<Transaction> tx;
  TaskAdded added;
  std::function<void(Result<void>)> finished;
};
} // namespace

void previewRemotePack(DownloadManager &downloads, Target target,
                       ModRelease release, QString originalSha512,
                       TaskAdded added, std::function<void(Plan)> finished,
                       Cancellation cancel) {
  const auto *file = primary(release, true);
  if (!file || originalSha512.isEmpty()) {
    auto failed = std::make_shared<Details>();
    failed->target = target;
    failed->errors << QCoreApplication::translate("ModUpdate", "整合包版本信息或原文件校验值无效。");
    finished(failed);
    return;
  }
  const auto archive = *file;
  auto *transfer = new Transfer(
      downloads, cancel,
      [&downloads, target = std::move(target), archive, originalSha512,
       finished = std::move(finished), cancel](Result<Lease> result) mutable {
        if (!result || cancelled(cancel)) {
          auto plan = std::make_shared<Details>();
          plan->target = target;
          plan->errors << (!result ? result.error()
                                   : QCoreApplication::translate("ModUpdate", "已取消预览。"));
          finished(plan);
          return;
        }
        (void)QtConcurrent::run([target, archive, originalSha512,
                                 lease = std::move(*result)] {
          return planPack(target, lease->filePath(archive.fileName), false,
                          &archive, originalSha512);
        }).then(&downloads, std::move(finished));
      });
  transfer->start(archive, added);
}

void apply(DownloadManager &downloads, Plan plan, TaskAdded added,
           std::function<void(Result<void>)> finished, Cancellation cancelled,
            ModWriteGuard beforeWrite) {
  if (!executable(plan)) {
    finished(std::unexpected(QCoreApplication::translate("ModUpdate", "更新计划为空或仍有冲突。")));
    return;
  }
  auto *operation = new Operation(downloads, std::move(plan), std::move(added),
                                  std::move(finished), std::move(cancelled),
                                  std::move(beforeWrite));
  operation->run();
}
} // namespace ModUpdate
