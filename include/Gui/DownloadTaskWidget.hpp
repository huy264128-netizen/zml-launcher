#pragma once

#include "Download/DownloadManager.hpp"
#include <QFrame>
#include <QPointer>

class QLabel;
class QProgressBar;
class QPushButton;

// 单个下载任务的卡片；共享任务由外部下载管理器更新。
class DownloadTaskWidget : public QFrame {
  Q_OBJECT
public:
  explicit DownloadTaskWidget(DownloadTaskPtr task, QWidget *parent = nullptr);
  void setManager(DownloadManager *manager);
  static QString categoryText(DownloadTask::Category category);
  static QString sizeText(qint64 bytes);
  DownloadTaskPtr task() const { return task_; }

public slots:
  void refresh();

private:
  void confirmCancel();
  void control(DownloadTask::Action action);
  QPointer<DownloadManager> manager_;
  DownloadTaskPtr task_;
  QLabel *source_;
  QPushButton *toggle_;
  QPushButton *cancel_;
  QPushButton *retry_;
  QLabel *title_;
  QLabel *status_;
  QLabel *size_;
  QLabel *directory_;
  QLabel *error_;
  QProgressBar *progress_;
};
