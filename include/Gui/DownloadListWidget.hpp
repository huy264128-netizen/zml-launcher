#pragma once

#include "Download/DownloadManager.hpp"
#include <QFrame>
#include <QHash>
#include <QPointer>
#include <QTimer>

class DownloadTaskWidget;
class QLabel;
class QScrollArea;
class QVBoxLayout;

// 下载列表卡片：复用 DownloadTaskWidget，并按需轮询尚未结束的任务。
class DownloadListWidget : public QFrame {
  Q_OBJECT
public:
  explicit DownloadListWidget(DownloadManager *manager = nullptr,
                              QWidget *parent = nullptr);
  void setManager(DownloadManager *manager);
  int taskCount() const { return static_cast<int>(cards_.size()); }
  DownloadTaskWidget *widgetForTask(const DownloadTaskPtr &task) const;

public slots:
  void addTask(const DownloadTaskPtr &task);
  void removeTask(const DownloadTaskPtr &task);
  void clear();

private:
  QPointer<DownloadManager> manager_;
  QMetaObject::Connection changedConnection_;
  QMetaObject::Connection destroyedConnection_;
  QHash<const DownloadTask *, DownloadTaskWidget *> cards_;
  QTimer refreshTimer_;
  QLabel *count_;
  QLabel *empty_;
  QScrollArea *scroll_;
  QVBoxLayout *cardsLayout_;

  bool hasActiveDownloads() const;
  void updateSummary();
  void refreshTasks();
};
