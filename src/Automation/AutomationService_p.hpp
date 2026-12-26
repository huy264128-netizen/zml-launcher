#pragma once

#include "AutomationPolicy_p.hpp"
#include "CloudStorage/StorageManager.hpp"

#include <QFutureWatcher>
#include <QHash>
#include <QLockFile>
#include <QPointer>
#include <QTimer>

namespace zml::automation {
struct InstanceAutomation::Private {
  struct Schedule {
    QDir game;
    QString identity;
    int interval;
    QDateTime next;
    bool pending = false;
  };
  struct Run {
    QUuid id;
    QString identity;
  };
  struct Request {
    QDir game;
    detail::Settings settings;
    Trigger trigger;
    bool scheduled = false;
    bool abnormal = false;
  };
  // 同步进程的工作线程还持有 progress，关闭界面不能提前释放发布租约。
  struct Progress : storage::SyncProgress {
    std::unique_ptr<QLockFile> publication;
  };
  struct Task {
    Request request;
    Report report;
    Stage stage = Stage::Queued;
    InstanceModLock::Ptr reservation;
    std::shared_ptr<std::atomic_bool> stop = std::make_shared<std::atomic_bool>();
    std::shared_ptr<Progress> progress = std::make_shared<Progress>();
    storage::SyncTarget target;
    storage::SyncBinding binding;
    bool checking = false;
    bool forgotten = false;
  };
  using Job = std::shared_ptr<Task>;

  InstanceAutomation *q;
  QDir profile;
  QPointer<storage::StorageManager> storage;
  QPointer<QObject> manual;
  QUuid session = QUuid::createUuid();
  TargetResolver resolve;
  QTimer timer;
  QHash<QString, Schedule> schedules;
  QHash<QString, Run> runs;
  QList<QUuid> completedRuns;
  QHash<QString, Job> jobs;
  QHash<QString, Request> retries;
  QHash<QString, Request> deferredExits;
  QList<Report> log;
  QList<Job> waiting;
  Job cloud;

  Private(InstanceAutomation *owner, QDir profile, storage::StorageManager &manager);
  ~Private();
  void schedule(const QDir &game, const detail::Settings &settings);
  void armTimer();
  Result<QUuid> submit(Request request, InstanceModLock::Ptr reservation = {});
  bool current(const Job &job) const;
  [[nodiscard]] bool stage(const Job &job, Stage next);
  void start(const Job &job);
  void afterSnapshot(const Job &job, const Result<Checkpoint> &result);
  void finish(Job job, Outcome outcome, QString message);
  void cancelled(const Job &job);
  void record(Report report);
  void pump();
  bool verify(const Job &job);
  void checked(Job job, const QUuid &id, const QString &error);
  void preview(const Job &job, storage::S3SyncAccess access = {});
  void planned(const Job &job, const Result<storage::SyncPlan> &result);

  template<class T, class Completion>
  void follow(const Job &job, QFuture<Result<T>> future, Completion done) {
    auto *watcher = new QFutureWatcher<Result<T>>(q);
    QObject::connect(watcher, &QFutureWatcherBase::finished, q, [this, job, watcher, done] {
      // 完成回调可发出信号并同步销毁服务，让正在分派事件的 watcher 自行延迟释放。
      watcher->setParent(nullptr);
      watcher->deleteLater();
      if (!current(job)) return;
      if (watcher->isCanceled()) return cancelled(job);
      done(watcher->result());
    });
    watcher->setFuture(std::move(future));
  }
};
} // namespace zml::automation
