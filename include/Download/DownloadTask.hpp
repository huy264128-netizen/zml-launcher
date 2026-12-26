#pragma once

#include <QDeadlineTimer>
#include <QMetaType>
#include <QSharedPointer>
#include <QString>
#include <QStringList>

class AriaManager;
class DownloadManager;

// 任务在管理器的 Qt 线程上访问。GID 只标识一次 aria2 传输，id 标识整个任务。
class DownloadTask {
public:
  enum class State { Waiting, Active, Paused, Complete, Failed, Removed, Retryable };
  enum class Category {
    Game, Manifest, Java, LauncherUpdate, Mod, ModUpdate, Resource, Other
  };
  enum class Action { None, Pause, Resume, Cancel, Retry };

  DownloadTask(QStringList urls, QString directory, QString fileName = {});

  quint64 id() const { return id_; }
  const QStringList &urls() const { return urls_; }
  const QString &directory() const { return directory_; }
  const QString &fileName() const { return fileName_; }
  const QString &displayName() const { return displayName_; }
  QString sourceHost() const { return sourceHosts_.value(0); }
  const QStringList &sourceHosts() const { return sourceHosts_; }
  const QString &gid() const { return gid_; }
  const QString &error() const { return error_; }
  Category category() const { return category_; }
  State state() const { return state_; }
  Action pendingAction() const { return pending_; }
  qint64 completedBytes() const { return completedBytes_; }
  qint64 totalBytes() const { return totalBytes_; }
  qint64 bytesPerSecond() const { return bytesPerSecond_; }
  int attempt() const { return attempt_; }
  // 暂存任务的重试必须在业务尚未释放目录租约时进行。
  bool isManaged() const { return managed_; }
  bool isTerminal() const {
    return state_ == State::Complete || state_ == State::Failed ||
           state_ == State::Removed;
  }
  bool isSuspended() const {
    return state_ == State::Paused || state_ == State::Retryable;
  }
  // 本地排队不应消耗安装器的网络停滞预算。
  bool excludesStallTimeout() const { return waitingForSlot_ || isSuspended(); }
  qint64 retrySecondsLeft() const {
    return state_ == State::Retryable ? (retryUntil_.remainingTime() + 999) / 1000 : 0;
  }

private:
  friend class AriaManager;
  friend class DownloadManager;
  quint64 id_ = 0;
  QStringList urls_;
  QString directory_;
  QString fileName_;
  QString displayName_;
  QStringList sourceHosts_;
  QString gid_;
  QString error_;
  Category category_ = Category::Other;
  State state_ = State::Waiting;
  Action pending_ = Action::None;
  qint64 completedBytes_ = 0;
  qint64 totalBytes_ = 0;
  qint64 bytesPerSecond_ = 0;
  int attempt_ = 1;
  bool managed_ = false;
  bool waitingForSlot_ = false;
  bool retryAllowed_ = true;
  QDeadlineTimer retryUntil_;
};

using DownloadTaskPtr = QSharedPointer<DownloadTask>;
Q_DECLARE_METATYPE(DownloadTaskPtr)
