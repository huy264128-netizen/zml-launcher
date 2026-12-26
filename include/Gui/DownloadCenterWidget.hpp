#pragma once

#include "Download/DownloadManager.hpp"
#include <QPointer>
#include <QWidget>

class DownloadListWidget;
class QComboBox;
class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QSpinBox;

// 使用入口已有的下载服务。切换标签或销毁本页不会改变后台任务。
class DownloadCenterWidget final : public QWidget {
  Q_OBJECT
public:
  explicit DownloadCenterWidget(DownloadManager &downloads,
                                QWidget *parent = nullptr);
  DownloadListWidget *list() const { return list_; }

private:
  QPointer<DownloadManager> manager_;
  DownloadListWidget *list_;
  QLabel *summary_;
  QLabel *sizes_;
  QLabel *notice_;
  QProgressBar *progress_;
  QComboBox *state_;
  QComboBox *category_;
  QLineEdit *search_;
  QSpinBox *concurrency_;
  QPushButton *pause_;
  QPushButton *resume_;
  QPushButton *cancel_;
  QPushButton *clear_;

  void applyFilter();
  void refresh();
  void confirmCancelAll();
  void controlAll(DownloadTask::Action action,
                  const QList<DownloadTaskPtr> &snapshot);
};
