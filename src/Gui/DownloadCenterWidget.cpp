#include "Gui/DownloadCenterWidget.hpp"
#include "Gui/DownloadListWidget.hpp"
#include "Gui/DownloadTaskWidget.hpp"

#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QVBoxLayout>

namespace {
using Action = DownloadTask::Action;
using Category = DownloadTask::Category;
using State = DownloadTask::State;
enum Filter { All, Running, Paused, Errors, Completed, Cancelled };

QString sizeText(qint64 bytes) {
  return QLocale().formattedDataSize(bytes, 2, QLocale::DataSizeIecFormat);
}
} // namespace

DownloadCenterWidget::DownloadCenterWidget(DownloadManager &downloads,
                                           QWidget *parent)
    : QWidget(parent), manager_(&downloads) {
  setObjectName("downloadCenter");
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(20, 16, 20, 16);
  layout->setSpacing(8);

  auto *heading = new QHBoxLayout;
  auto *title = new QLabel(tr("下载中心"), this);
  auto font = title->font();
  font.setBold(true);
  font.setPointSize(17);
  title->setFont(font);
  heading->addWidget(title, 1);
  auto *concurrencyLabel = new QLabel(tr("并发上限"), this);
  concurrency_ = new QSpinBox(this);
  concurrency_->setObjectName("downloadConcurrency");
  concurrency_->setAccessibleName(concurrencyLabel->text());
  concurrency_->setRange(1, DownloadManager::maxConcurrency);
  concurrency_->setValue(downloads.concurrency());
  concurrency_->setKeyboardTracking(false);
  concurrency_->setToolTip(
      tr("仅本次运行有效。调低上限不会中断正在下载的文件。"));
  concurrencyLabel->setBuddy(concurrency_);
  concurrencyLabel->setVisible(downloads.concurrency() > 0);
  concurrency_->setVisible(downloads.concurrency() > 0);
  heading->addWidget(concurrencyLabel);
  heading->addWidget(concurrency_);
  layout->addLayout(heading);

  summary_ = new QLabel(this);
  summary_->setObjectName("downloadSummary");
  summary_->setWordWrap(true);
  layout->addWidget(summary_);
  progress_ = new QProgressBar(this);
  progress_->setObjectName("downloadOverallProgress");
  progress_->setAccessibleName(tr("总下载进度"));
  progress_->setTextVisible(false);
  layout->addWidget(progress_);
  sizes_ = new QLabel(this);
  sizes_->setObjectName("downloadTotals");
  sizes_->setWordWrap(true);
  sizes_->setToolTip(tr("统计本次会话中仍在列表的任务，排除失败和已取消项。"
                        "保留最近的 %1 条结束记录，优先保留错误。")
                         .arg(DownloadManager::historyLimit));
  layout->addWidget(sizes_);

  auto *actions = new QHBoxLayout;
  pause_ = new QPushButton(tr("全部暂停"), this);
  pause_->setObjectName("downloadPauseAll");
  resume_ = new QPushButton(tr("全部继续"), this);
  resume_->setObjectName("downloadResumeAll");
  cancel_ = new QPushButton(tr("全部取消…"), this);
  cancel_->setObjectName("downloadCancelAll");
  clear_ = new QPushButton(tr("清除已结束"), this);
  clear_->setToolTip(tr("只移除已结束的记录，不删除文件。"));
  clear_->setObjectName("downloadClearFinished");
  actions->addWidget(pause_);
  actions->addWidget(resume_);
  actions->addWidget(cancel_);
  actions->addStretch();
  actions->addWidget(clear_);
  layout->addLayout(actions);

  notice_ = new QLabel(this);
  notice_->setObjectName("downloadNotice");
  notice_->setTextFormat(Qt::PlainText);
  notice_->setWordWrap(true);
  notice_->hide();
  layout->addWidget(notice_);

  auto *filters = new QHBoxLayout;
  search_ = new QLineEdit(this);
  search_->setObjectName("downloadSearch");
  search_->setPlaceholderText(tr("搜索文件名或来源"));
  search_->setAccessibleName(search_->placeholderText());
  search_->setClearButtonEnabled(true);
  state_ = new QComboBox(this);
  state_->setObjectName("downloadStateFilter");
  state_->setAccessibleName(tr("任务状态"));
  state_->addItem(tr("全部状态"), All);
  state_->addItem(tr("下载与等待"), Running);
  state_->addItem(tr("已暂停"), Paused);
  state_->addItem(tr("失败与待重试"), Errors);
  state_->addItem(tr("下载完成"), Completed);
  state_->addItem(tr("已取消"), Cancelled);
  category_ = new QComboBox(this);
  category_->setObjectName("downloadCategoryFilter");
  category_->setAccessibleName(tr("下载分类"));
  category_->addItem(tr("全部分类"), -1);
  for (auto category :
       {Category::Game, Category::Manifest, Category::Java,
        Category::LauncherUpdate, Category::Mod, Category::ModUpdate,
        Category::Resource, Category::Other})
    category_->addItem(DownloadTaskWidget::categoryText(category),
                       int(category));
  filters->addWidget(search_, 1);
  filters->addWidget(category_);
  filters->addWidget(state_);
  layout->addLayout(filters);

  list_ = new DownloadListWidget(&downloads, this);
  list_->setKeepCompleted(true);
  layout->addWidget(list_, 1);
  connect(&downloads, &DownloadManager::taskAdded, list_,
          &DownloadListWidget::addTask);
  for (const auto &task : downloads.tasks())
    list_->addTask(task);

  connect(&downloads, &DownloadManager::taskAdded, this,
          &DownloadCenterWidget::refresh);
  connect(&downloads, &DownloadManager::taskChanged, this,
          &DownloadCenterWidget::refresh);
  connect(&downloads, &DownloadManager::taskForgotten, this,
          &DownloadCenterWidget::refresh);
  connect(&downloads, &QObject::destroyed, this, [this] {
    manager_.clear();
    notice_->setText(tr("下载服务已关闭，只能查看已有记录。"));
    notice_->show();
    refresh();
  });
  connect(&downloads, &DownloadManager::concurrencyChanged, this,
          [this](int value) {
            const QSignalBlocker blocker(concurrency_);
            concurrency_->setValue(value);
          });
  connect(concurrency_, &QSpinBox::valueChanged, this, [this](int value) {
    if (manager_ && !manager_->setConcurrency(value)) {
      const QSignalBlocker blocker(concurrency_);
      concurrency_->setValue(manager_->concurrency());
      notice_->setText(tr("无法调整并发上限，请稍后重试。"));
      notice_->show();
    }
  });
  connect(clear_, &QPushButton::clicked, &downloads,
          &DownloadManager::clearFinished);
  connect(pause_, &QPushButton::clicked, this, [this] {
    if (manager_)
      controlAll(Action::Pause, manager_->tasks());
  });
  connect(resume_, &QPushButton::clicked, this, [this] {
    if (manager_)
      controlAll(Action::Resume, manager_->tasks());
  });
  connect(cancel_, &QPushButton::clicked, this,
          &DownloadCenterWidget::confirmCancelAll);
  connect(search_, &QLineEdit::textChanged, this,
          &DownloadCenterWidget::applyFilter);
  connect(category_, &QComboBox::currentIndexChanged, this,
          &DownloadCenterWidget::applyFilter);
  connect(state_, &QComboBox::currentIndexChanged, this,
          &DownloadCenterWidget::applyFilter);
  refresh();
}

void DownloadCenterWidget::applyFilter() {
  const int category = category_->currentData().toInt();
  const int filter = state_->currentData().toInt();
  const auto search = search_->text().trimmed();
  list_->setFilter([category, filter, search](const DownloadTask &task) {
    if (category != -1 && category != int(task.category()))
      return false;
    if (!search.isEmpty() &&
        !task.displayName().contains(search, Qt::CaseInsensitive) &&
        task.sourceHosts().filter(search, Qt::CaseInsensitive).isEmpty())
      return false;
    switch (filter) {
    case Running:
      return task.state() == State::Waiting || task.state() == State::Active;
    case Paused:
      return task.state() == State::Paused;
    case Errors:
      return task.state() == State::Failed || task.state() == State::Retryable;
    case Completed:
      return task.state() == State::Complete;
    case Cancelled:
      return task.state() == State::Removed;
    default:
      return true;
    }
  });
}

void DownloadCenterWidget::refresh() {
  const auto stats = manager_ ? manager_->summary() : DownloadSummary{};
  bool pause = false, resume = false, cancel = false;
  if (manager_) {
    for (const auto &task : manager_->tasks()) {
      pause |= manager_->can(task, Action::Pause);
      resume |= manager_->can(task, Action::Resume);
      cancel |= manager_->can(task, Action::Cancel);
      if (pause && resume && cancel)
        break;
    }
  }
  pause_->setEnabled(pause);
  resume_->setEnabled(resume);
  cancel_->setEnabled(cancel);
  clear_->setEnabled(stats.finished() != 0);
  concurrency_->setEnabled(manager_ != nullptr);
  summary_->setText(tr("下载中 %1  ·  等待 %2  ·  暂停 %3  ·  待重试 %4  ·  "
                       "完成 %5  ·  失败 %6  ·  取消 %7")
                        .arg(stats.active)
                        .arg(stats.waiting)
                        .arg(stats.paused)
                        .arg(stats.retryable)
                        .arg(stats.complete)
                        .arg(stats.failed)
                        .arg(stats.cancelled));
  const int progress =
      stats.knownTotal > 0
          ? int(1000.0L * stats.knownReceived / stats.knownTotal)
      : stats.complete && !stats.unfinished() ? 1000
                                              : 0;
  const bool busy = stats.unknownSize > 0 && stats.active > 0;
  progress_->setVisible(stats.unfinished() > 0 || stats.complete > 0);
  sizes_->setVisible(stats.unfinished() > 0 || stats.complete > 0);
  summary_->setVisible(stats.unfinished() > 0 || stats.finished() > 0);
  progress_->setRange(0, busy ? 0 : 1000);
  progress_->setValue(stats.unfinished() ? qMin(progress, 999) : progress);
  const QString totals =
      stats.unknownSize
          ? tr("已接收 %1  ·  %2 项大小未知")
                .arg(sizeText(stats.received))
                .arg(stats.unknownSize)
          : tr("%1 / %2  ·  %3%")
                .arg(sizeText(stats.knownReceived), sizeText(stats.knownTotal))
                .arg(progress_->value() / 10);
  sizes_->setText(
      tr("%1  ·  %2/s").arg(totals, sizeText(stats.bytesPerSecond)));
  progress_->setAccessibleDescription(sizes_->text());
}

void DownloadCenterWidget::confirmCancelAll() {
  if (!manager_)
    return;
  const auto tasks = manager_->tasks();
  int count = 0;
  for (const auto &task : tasks)
    if (manager_->can(task, Action::Cancel))
      ++count;
  auto *box = new QMessageBox(QMessageBox::Question, tr("取消全部下载"),
                              tr("确定取消 %1 项未结束的下载？").arg(count),
                              QMessageBox::Yes | QMessageBox::No, this);
  box->setObjectName("downloadCancelAllConfirmation");
  box->setInformativeText(tr(
      "包括筛选隐藏的任务。关联的安装或更新可能会中止，已完成的文件会保留。"));
  box->setDefaultButton(QMessageBox::No);
  box->setAttribute(Qt::WA_DeleteOnClose);
  connect(box, &QMessageBox::finished, this, [this, tasks](int result) {
    if (result == QMessageBox::Yes)
      controlAll(Action::Cancel, tasks);
  });
  box->open();
}

void DownloadCenterWidget::controlAll(Action action,
                                      const QList<DownloadTaskPtr> &snapshot) {
  const QPointer<DownloadCenterWidget> guard(this);
  int rejected = 0;
  for (const auto &task : snapshot) {
    if (!manager_ || !manager_->can(task, action))
      continue;
    const bool accepted = action == Action::Pause ? manager_->pauseTask(task)
                          : action == Action::Resume
                              ? manager_->resumeTask(task)
                              : manager_->cancelTask(task);
    if (!guard || !manager_)
      return;
    if (!accepted)
      ++rejected;
  }
  notice_->setVisible(rejected != 0);
  if (rejected)
    notice_->setText(
        tr("%1 个任务未受理操作，请检查状态后重试。").arg(rejected));
}
