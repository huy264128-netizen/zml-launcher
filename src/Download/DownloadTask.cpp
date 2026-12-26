#include "Download/MirrorSources.hpp"
#include "Download/DownloadManager.hpp"

#include <QDir>
#include <QFileInfo>
#include <QPointer>
#include <QScopeGuard>
#include <QUrl>
#include <algorithm>
#include <limits>
#include <mutex>
#include <utility>

namespace {
using State = DownloadTask::State;

void addBytes(qint64 &sum, qint64 value) {
  sum += qMin(std::numeric_limits<qint64>::max() - sum, value);
}
} // namespace

DownloadTask::DownloadTask(QStringList urls, QString directory,
                           QString fileName)
    : urls_(std::move(urls)), directory_(std::move(directory)),
      fileName_(std::move(fileName)) {
  const QUrl source(urls_.value(0));
  for (const auto &url : std::as_const(urls_)) {
    const auto host = QUrl(url).host();
    if (!host.isEmpty() && !sourceHosts_.contains(host))
      sourceHosts_.append(host);
  }
  displayName_ = fileName_.isEmpty() ? source.fileName() : fileName_;

  // 旧调用点没有分类参数。只识别启动器已知的暂存布局，来源只展示主机名。
  const QString path = QDir::fromNativeSeparators(directory_);
  const auto folder = QDir(path).dirName();
  if (folder.startsWith(".download-") &&
      (fileName_ == "temurin.json" || fileName_ == "runtime.zip" ||
       fileName_ == "runtime.tar.gz"))
    category_ = Category::Java;
  else if (folder.startsWith("zml-update-"))
    category_ = Category::LauncherUpdate;
  else if (path.contains("/zml-install-") && path.contains("/requests/"))
    category_ = Category::Game;
  else if (fileName_ == "manifest")
    category_ = Category::Manifest;
  else if (fileName_ == "payload.jar") {
    category_ = Category::Mod;
    if (!source.fileName().isEmpty())
      displayName_ = source.fileName();
  } else if (folder.startsWith("ZML Launcher-")) {
    category_ = fileName_.endsWith(".jar", Qt::CaseInsensitive) ||
                        fileName_.endsWith(".mrpack", Qt::CaseInsensitive)
                    ? Category::ModUpdate
                    : Category::Resource;
  }
  managed_ = category_ != Category::Other;
}

struct DownloadManager::StorageGate {
  std::mutex mutex;
  bool alive = true;
  int unfinished = 0;
  int starting = 0;
  std::weak_ptr<const void> lease;

  std::shared_ptr<const void> tryReserve() {
    std::scoped_lock lock(mutex);
    if (!alive || unfinished > 0 || starting > 0 || !lease.expired())
      return {};
    auto token = std::make_shared<bool>(true);
    lease = token;
    return token;
  }
};

DownloadManager::DownloadManager(QObject *parent)
    : QObject(parent), storageGate_(std::make_shared<StorageGate>()) {}

// 各独立测试只链接 DownloadTask.cpp。登记表与快照一起实现，不依赖 GUI 或网络。
DownloadManager::~DownloadManager() {
  if (storageGate_) {
    std::scoped_lock lock(storageGate_->mutex);
    storageGate_->alive = false;
  }
  for (const auto &task : std::as_const(tasks_)) {
    if (!task->isTerminal()) {
      task->state_ = State::Removed;
      task->waitingForSlot_ = false;
      task->error_ = tr("下载服务已关闭。");
      task->pending_ = Action::None;
      task->bytesPerSecond_ = 0;
    }
  }
}

bool DownloadManager::storageReserved() const {
  if (!storageGate_)
    return false;
  std::scoped_lock lock(storageGate_->mutex);
  return !storageGate_->lease.expired();
}

void DownloadManager::syncStorageGate() {
  if (!storageGate_)
    return;
  int pending = 0;
  for (const auto &task : std::as_const(tasks_))
    if (!task->isTerminal())
      ++pending;
  std::scoped_lock lock(storageGate_->mutex);
  storageGate_->unfinished = pending;
}

std::shared_ptr<const void> DownloadManager::reserveStorageIfIdle() {
  syncStorageGate();
  return storageGate_ ? storageGate_->tryReserve() : std::shared_ptr<const void>{};
}

std::function<std::shared_ptr<const void>()> DownloadManager::storageReserver() const {
  return [gate = storageGate_] {
    return gate ? gate->tryReserve() : std::shared_ptr<const void>{};
  };
}

QStringList DownloadManager::routeFiles(Category category, QStringList urls) {
  if (category == Category::Mod || category == Category::ModUpdate ||
      category == Category::Resource || category == Category::Game || category == Category::Manifest)
    return zml::sources::fileUrls(urls);
  return urls;
}

DownloadTaskPtr DownloadManager::downloadFor(Category category,
                                             QStringList urls,
                                             QString directory,
                                             QString fileName,
                                             QString displayName) {
  if (storageGate_) {
    std::scoped_lock lock(storageGate_->mutex);
    if (!storageGate_->lease.expired())
      return {};
    ++storageGate_->starting;
  }
  const auto finishStart = qScopeGuard([gate = storageGate_] {
    if (!gate)
      return;
    std::scoped_lock lock(gate->mutex);
    --gate->starting;
  });
  const QPointer<DownloadManager> guard(this);
  auto task =
      download(routeFiles(category, std::move(urls)), std::move(directory), std::move(fileName));
  if (!guard || !task)
    return {};
  task->category_ = category;
  task->managed_ = true;
  if (!displayName.isEmpty())
    task->displayName_ = std::move(displayName);
  if (!task->id_)
    registerTask(task);
  else if (registered_.contains(task.data()))
    emit taskMetadataChanged(task);
  return task;
}

void DownloadManager::registerTask(const DownloadTaskPtr &task) {
  if (!task || task->id_)
    return;
  task->id_ = ++nextId_;
  tasks_.append(task);
  registered_.insert(task.data());
  syncStorageGate();
  emit taskAdded(task);
}

void DownloadManager::updateTask(DownloadTaskPtr task, State state,
                                 qint64 completed, qint64 total,
                                 const QString &error, qint64 speed) {
  if (!task || task->isTerminal())
    return;
  const QPointer<DownloadManager> guard(this);
  registerTask(task);
  if (!guard || task->isTerminal() || !registered_.contains(task.data()))
    return;
  task->state_ = state;
  task->completedBytes_ = qMax<qint64>(0, completed);
  task->totalBytes_ = qMax<qint64>(0, total);
  task->bytesPerSecond_ = state == State::Active ? qMax<qint64>(0, speed) : 0;
  task->error_ = error;
  if (task->isTerminal()) {
    history_.append(task);
    task->waitingForSlot_ = false;
    task->pending_ = Action::None;
  }
  syncStorageGate();
  emit taskChanged(task);
  if (guard && history_.size() > historyLimit)
    trimHistory(historyLimit);
}

DownloadSummary DownloadManager::summary() const {
  DownloadSummary result;
  for (const auto &task : tasks_) {
    switch (task->state()) {
    case State::Waiting:
      ++result.waiting;
      break;
    case State::Active:
      ++result.active;
      break;
    case State::Paused:
      ++result.paused;
      break;
    case State::Retryable:
      ++result.retryable;
      break;
    case State::Failed:
      ++result.failed;
      break;
    case State::Removed:
      ++result.cancelled;
      break;
    case State::Complete:
      ++result.complete;
      break;
    }
    if (task->state() == State::Removed || task->state() == State::Failed)
      continue;
    addBytes(result.bytesPerSecond, task->bytesPerSecond());
    addBytes(result.received, task->completedBytes());
    if (task->totalBytes() > 0) {
      addBytes(result.knownTotal, task->totalBytes());
      addBytes(result.knownReceived,
               qMin(task->completedBytes(), task->totalBytes()));
    } else if (!task->isTerminal()) {
      ++result.unknownSize;
    }
  }
  return result;
}

void DownloadManager::trimHistory(int keep) {
  const QPointer<DownloadManager> guard(this);
  auto snapshot = history_;
  // 按结束顺序清理。大量成功项中保留近期错误，也不会被错误刷屏后丢掉全部新记录。
  if (keep && summary().complete > keep / 2)
    std::stable_partition(
        snapshot.begin(), snapshot.end(),
        [](const auto &task) { return task->state() == State::Complete; });
  for (const auto &task : std::as_const(snapshot)) {
    if (history_.size() <= keep)
      return;
    if (history_.removeOne(task)) {
      tasks_.removeOne(task);
      registered_.remove(task.data());
      emit taskForgotten(task);
      if (!guard)
        return;
    }
  }
}

void DownloadManager::clearFinished() { trimHistory(0); }

bool DownloadManager::can(const DownloadTaskPtr &task, Action action) const {
  if (!task || !supports(action) || !registered_.contains(task.data()))
    return false;
  if (action == Action::Cancel)
    return !task->isTerminal() && task->pending_ != Action::Cancel;
  if (task->pending_ != Action::None)
    return false;
  switch (action) {
  case Action::Pause:
    return task->state_ == State::Waiting || task->state_ == State::Active;
  case Action::Resume:
    return task->state_ == State::Paused;
  case Action::Retry:
    return !storageReserved() && task->retryAllowed_ &&
           ((task->state_ == State::Retryable &&
             !task->retryUntil_.hasExpired()) ||
            (!task->managed_ && (task->state_ == State::Failed ||
                                 task->state_ == State::Removed)));
  default:
    return false;
  }
}

bool DownloadManager::pauseTask(const DownloadTaskPtr &task) {
  return can(task, Action::Pause) && perform(task, Action::Pause);
}

bool DownloadManager::resumeTask(const DownloadTaskPtr &task) {
  return can(task, Action::Resume) && perform(task, Action::Resume);
}

bool DownloadManager::cancelTask(const DownloadTaskPtr &task) {
  return can(task, Action::Cancel) && perform(task, Action::Cancel);
}

DownloadTaskPtr DownloadManager::retryTask(const DownloadTaskPtr &task) {
  if (!can(task, Action::Retry))
    return {};
  if (!task->isTerminal())
    return perform(task, Action::Retry) ? task : DownloadTaskPtr{};
  // 终态不能回退。避免双击产生重复请求，尤其不能重新创建已经释放的暂存目录。
  const QDir directory(task->directory_);
  const QFileInfo destination(directory, task->fileName_);
  if (!directory.exists() || destination.exists() || destination.isSymLink() ||
      destination.isJunction())
    return {};
  // 另一调用者可能已经为同一目标重新发起传输，旧卡片不能接管它的尝试次数。
  for (const auto &other : std::as_const(tasks_))
    if (!other->isTerminal() && other->fileName_ == task->fileName_ &&
        QDir(other->directory_) == directory)
      return {};
  if (storageGate_) {
    std::scoped_lock lock(storageGate_->mutex);
    if (!storageGate_->lease.expired())
      return {};
    ++storageGate_->starting;
  }
  const auto finishStart = qScopeGuard([gate = storageGate_] {
    if (!gate)
      return;
    std::scoped_lock lock(gate->mutex);
    --gate->starting;
  });
  const auto previousId = nextId_;
  task->retryAllowed_ = false;
  const QPointer<DownloadManager> guard(this);
  auto next = download(task->urls_, task->directory_, task->fileName_);
  if (next && next->id_ && next->id_ <= previousId)
    next.reset();
  if (!next) {
    task->retryAllowed_ = true;
  } else {
    next->attempt_ = task->attempt_ + 1;
  }
  if (guard)
    emit taskMetadataChanged(task);
  if (guard && next)
    emit taskMetadataChanged(next);
  return next;
}
