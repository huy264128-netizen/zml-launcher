#pragma once

#include "Download/DownloadTask.hpp"
#include "Download/DownloadRange.hpp"
#include <QObject>
#include <QSet>
#include <functional>
#include <memory>

struct DownloadSummary {
  int waiting = 0, active = 0, paused = 0, retryable = 0;
  int complete = 0, failed = 0, cancelled = 0, unknownSize = 0;
  qint64 received = 0, knownReceived = 0, knownTotal = 0, bytesPerSecond = 0;
  int unfinished() const { return waiting + active + paused + retryable; }
  int finished() const { return complete + failed + cancelled; }
};

// 一个管理器对应一个任务登记表，页面只是观察者。保留旧后端的 download/refreshTask 接口。
class DownloadManager : public QObject {
  Q_OBJECT
  struct StorageGate;

public:
  explicit DownloadManager(QObject *parent = nullptr);
  using Category = DownloadTask::Category;
  using Action = DownloadTask::Action;
  ~DownloadManager() override;

  virtual DownloadTaskPtr download(QStringList urls, QString directory,
                                   QString fileName = {}) = 0;
  virtual DownloadTaskPtr downloadFor(Category category, QStringList urls,
                                      QString directory, QString fileName,
                                      QString displayName = {});
  virtual void refreshTask(const DownloadTaskPtr &task) = 0;
  // 只读、限量的元数据探测。调用者在后台线程创建并持有 network。
  static std::expected<DownloadRange, QString>
  readRange(QNetworkAccessManager &network, const QUrl &url, qint64 first,
            qint64 last);
  virtual bool supportsMetadataRanges() const { return false; }
  virtual bool ownsPolling() const { return false; }

  static constexpr int historyLimit = 128;
  static constexpr int maxConcurrency = 128;
  QList<DownloadTaskPtr> tasks() const { return tasks_; }
  DownloadSummary summary() const;
  void clearFinished();
  // 在管理器所属线程或持有 storageReserver() 的后台线程非阻塞申请。
  // 未完成任务（包括暂停和待重试）阻止回收。
  [[nodiscard]] std::shared_ptr<const void> reserveStorageIfIdle();
  [[nodiscard]] std::function<std::shared_ptr<const void>()> storageReserver() const;

  // true 只表示已受理。异步命令的最终状态以 taskChanged 为准。
  bool can(const DownloadTaskPtr &task, Action action) const;
  bool pauseTask(const DownloadTaskPtr &task);
  bool resumeTask(const DownloadTaskPtr &task);
  bool cancelTask(const DownloadTaskPtr &task);
  // 暂存任务在 Retryable 窗口内原地重试；普通终态任务创建新任务。
  DownloadTaskPtr retryTask(const DownloadTaskPtr &task);
  virtual int concurrency() const { return 0; }
  virtual bool setConcurrency(int) { return false; }

signals:
  void taskAdded(DownloadTaskPtr task);
  void taskChanged(DownloadTaskPtr task);
  void taskMetadataChanged(DownloadTaskPtr task);
  void taskForgotten(DownloadTaskPtr task);
  void concurrencyChanged(int value);

protected:
  // 从检查存储租约到登记、同步回调结束前，禁止工作线程开始回收。
  // 只持有共享状态，不能跨用户回调持有互斥锁或假定管理器仍然存活。
  class SubmissionGuard {
  public:
    explicit SubmissionGuard(const DownloadManager &manager);
    ~SubmissionGuard();
    explicit operator bool() const { return bool(gate_); }

  private:
    Q_DISABLE_COPY_MOVE(SubmissionGuard)
    std::shared_ptr<StorageGate> gate_;
  };

  static QStringList routeFiles(Category category, QStringList urls);
  bool storageReserved() const;
  virtual bool supports(Action) const { return false; }
  virtual bool perform(const DownloadTaskPtr &, Action) { return false; }
  void registerTask(const DownloadTaskPtr &task);
  void updateTask(DownloadTaskPtr task, DownloadTask::State state,
                  qint64 completed, qint64 total, const QString &error = {},
                  qint64 bytesPerSecond = 0);

private:
  void syncStorageGate();
  void trimHistory(int keep);
  QList<DownloadTaskPtr> tasks_;
  QList<DownloadTaskPtr> history_;
  QSet<const DownloadTask *> registered_;
  quint64 nextId_ = 0;
  std::shared_ptr<StorageGate> storageGate_;
};
