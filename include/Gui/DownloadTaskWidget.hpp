#pragma once

#include "Download/DownloadTask.hpp"
#include <QFrame>

class QLabel;
class QProgressBar;

// 单个下载任务的卡片；共享任务由外部下载管理器更新。
class DownloadTaskWidget : public QFrame {
  Q_OBJECT
public:
  explicit DownloadTaskWidget(DownloadTaskPtr task, QWidget *parent = nullptr);
  DownloadTaskPtr task() const { return task_; }

public slots:
  void refresh();

private:
  DownloadTaskPtr task_;
  QLabel *title_;
  QLabel *status_;
  QLabel *size_;
  QLabel *directory_;
  QLabel *error_;
  QProgressBar *progress_;
};
