#pragma once

#include "Download/DownloadTask.hpp"
#include <QObject>

// 下载后端接口；任务对象可直接交给 GUI 持有。
class DownloadManager : public QObject {
  Q_OBJECT
public:
  using QObject::QObject;
  ~DownloadManager() override = default;

  virtual DownloadTaskPtr download(QStringList urls, QString directory,
                                   QString fileName = {}) = 0;
  virtual void refreshTask(const DownloadTaskPtr &task) = 0;

protected:
  // 后端发布任务快照时统一通知 GUI；任务的写入权限不暴露给界面组件。
  void updateTask(const DownloadTaskPtr &task, DownloadTask::State state,
                  qint64 completed, qint64 total, const QString &error = {}) {
    if (!task)
      return;
    task->state_ = state;
    task->completedBytes_ = qMax(qint64{0}, completed);
    task->totalBytes_ = qMax(qint64{0}, total);
    task->error_ = error;
    emit taskChanged(task);
  }

signals:
  void taskChanged(DownloadTaskPtr task);
};
