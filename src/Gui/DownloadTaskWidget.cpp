#include "Gui/DownloadTaskWidget.hpp"

#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QProgressBar>
#include <QUrl>
#include <QVBoxLayout>
#include <utility>

namespace {
QString stateText(DownloadTask::State state) {
  switch (state) {
  case DownloadTask::State::Waiting:
    return DownloadTaskWidget::tr("等待中");
  case DownloadTask::State::Active:
    return DownloadTaskWidget::tr("下载中");
  case DownloadTask::State::Paused:
    return DownloadTaskWidget::tr("已暂停");
  case DownloadTask::State::Complete:
    return DownloadTaskWidget::tr("已完成");
  case DownloadTask::State::Failed:
    return DownloadTaskWidget::tr("下载失败");
  case DownloadTask::State::Removed:
    return DownloadTaskWidget::tr("已取消");
  }
  return {};
}

QString bytesText(qint64 bytes) {
  return QLocale().formattedDataSize(qMax(qint64{0}, bytes), 2,
                                     QLocale::DataSizeIecFormat);
}
} // namespace

DownloadTaskWidget::DownloadTaskWidget(DownloadTaskPtr task, QWidget *parent)
    : QFrame(parent), task_(std::move(task)) {
  setObjectName(QStringLiteral("downloadTaskCard"));
  setFrameShape(QFrame::StyledPanel);
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Maximum);
  setStyleSheet(QStringLiteral(
      "QFrame#downloadTaskCard { background: palette(base); "
      "border: 1px solid palette(mid); border-radius: 10px; }"
      "QFrame#downloadTaskCard QLabel { border: none; background: transparent; "
      "}"
      "QLabel#downloadTaskTitle { font-weight: 600; }"
      "QProgressBar#downloadTaskProgress { border: none; border-radius: 4px; "
      "background: palette(alternate-base); min-height: 8px; max-height: 8px; }"
      "QProgressBar#downloadTaskProgress::chunk { "
      "background: palette(highlight); border-radius: 4px; }"));

  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(16, 14, 16, 14);
  layout->setSpacing(8);
  auto *heading = new QHBoxLayout;
  title_ = new QLabel(this);
  title_->setObjectName(QStringLiteral("downloadTaskTitle"));
  title_->setWordWrap(true);
  title_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  status_ = new QLabel(this);
  status_->setObjectName(QStringLiteral("downloadTaskStatus"));
  heading->addWidget(title_, 1);
  heading->addWidget(status_, 0, Qt::AlignTop);
  layout->addLayout(heading);

  progress_ = new QProgressBar(this);
  progress_->setObjectName(QStringLiteral("downloadTaskProgress"));
  progress_->setAccessibleName(tr("下载进度"));
  progress_->setTextVisible(false);
  layout->addWidget(progress_);

  size_ = new QLabel(this);
  size_->setObjectName(QStringLiteral("downloadTaskSize"));
  directory_ = new QLabel(this);
  directory_->setObjectName(QStringLiteral("downloadTaskDirectory"));
  directory_->setWordWrap(true);
  directory_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  error_ = new QLabel(this);
  error_->setObjectName(QStringLiteral("downloadTaskError"));
  error_->setWordWrap(true);
  error_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  error_->setTextInteractionFlags(Qt::TextSelectableByMouse);
  for (QLabel *label : {title_, status_, size_, directory_, error_})
    label->setTextFormat(Qt::PlainText);
  layout->addWidget(size_);
  layout->addWidget(directory_);
  layout->addWidget(error_);
  refresh();
}

void DownloadTaskWidget::refresh() {
  if (!task_) {
    title_->setText(tr("未绑定下载任务"));
    status_->clear();
    progress_->setRange(0, 1000);
    progress_->setValue(0);
    size_->clear();
    directory_->clear();
    error_->hide();
    return;
  }

  QString title = task_->fileName();
  if (title.isEmpty() && !task_->urls().isEmpty())
    title = QUrl(task_->urls().first()).fileName(QUrl::FullyDecoded);
  if (title.isEmpty())
    title = tr("下载任务");
  title_->setText(title);
  title_->setToolTip(title);
  setAccessibleName(title);
  status_->setText(stateText(task_->state()));

  const qint64 completed = qMax(qint64{0}, task_->completedBytes());
  const qint64 total = qMax(qint64{0}, task_->totalBytes());
  const bool complete = task_->state() == DownloadTask::State::Complete;
  const int progress =
      complete    ? 1000
      : total > 0 ? static_cast<int>(1000.0L * qMin(completed, total) / total)
                  : 0;
  if (total == 0 && task_->state() == DownloadTask::State::Active) {
    // 服务器尚未提供总大小时，用忙碌动画表示下载仍在进行。
    progress_->setRange(0, 0);
  } else {
    progress_->setRange(0, 1000);
    progress_->setValue(progress);
  }
  size_->setText(total > 0 ? tr("%1 / %2 · %3%")
                                 .arg(bytesText(completed), bytesText(total))
                                 .arg(progress / 10)
                           : tr("已下载 %1").arg(bytesText(completed)));
  progress_->setAccessibleDescription(size_->text());
  const QString directory =
      task_->directory().isEmpty() ? tr("默认下载目录") : task_->directory();
  directory_->setText(tr("保存到：%1").arg(directory));
  directory_->setToolTip(directory);
  error_->setText(task_->error());
  error_->setVisible(!task_->error().isEmpty());
}
