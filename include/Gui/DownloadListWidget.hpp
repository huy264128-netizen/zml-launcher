#pragma once

#include "Download/DownloadManager.hpp"
#include <QFrame>
#include <QHash>
#include <QPointer>
#include <QTimer>
#include <functional>

class DownloadTaskWidget;
class QLabel;
class QScrollArea;
class QVBoxLayout;

// 显式加入的任务只负责展示。下载中心保留历史，首页在空闲时收起成功项。
class DownloadListWidget : public QFrame {
  Q_OBJECT
public:
  explicit DownloadListWidget(DownloadManager *manager = nullptr,
                              QWidget *parent = nullptr);
  void setManager(DownloadManager *manager);
  void setKeepCompleted(bool keep) { keepCompleted_ = keep; }
  void setFilter(std::function<bool(const DownloadTask &)> filter);
  int visibleTaskCount() const;
  int taskCount() const { return static_cast<int>(cards_.size()); }
  DownloadTaskWidget *widgetForTask(const DownloadTaskPtr &task) const;

public slots:
  void addTask(const DownloadTaskPtr &task);
  void removeTask(const DownloadTaskPtr &task);
  void clear();

private:
  QPointer<DownloadManager> manager_;
  QMetaObject::Connection changedConnection_;
  QMetaObject::Connection metadataConnection_;
  QMetaObject::Connection destroyedConnection_;
  QMetaObject::Connection forgottenConnection_;
  std::function<bool(const DownloadTask &)> filter_;
  bool keepCompleted_ = false;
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
