#include "Gui/DownloadListWidget.hpp"
#include "Gui/DownloadTaskWidget.hpp"

#include <QHBoxLayout>
#include <QLabel>
#include <QScrollArea>
#include <QVBoxLayout>

namespace {
bool isFinished(DownloadTask::State state) {
  return state == DownloadTask::State::Complete ||
         state == DownloadTask::State::Failed ||
         state == DownloadTask::State::Removed;
}
} // namespace

DownloadListWidget::DownloadListWidget(DownloadManager *manager,
                                       QWidget *parent)
    : QFrame(parent), refreshTimer_(this) {
  setObjectName(QStringLiteral("downloadListCard"));
  setFrameShape(QFrame::StyledPanel);
  setStyleSheet(
      QStringLiteral("QFrame#downloadListCard { background: palette(window); "
                     "border: 1px solid palette(mid); border-radius: 12px; }"));
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(16, 16, 16, 16);
  layout->setSpacing(12);
  auto *heading = new QHBoxLayout;
  auto *title = new QLabel(tr("下载"), this);
  QFont titleFont = title->font();
  titleFont.setBold(true);
  title->setFont(titleFont);
  count_ = new QLabel(this);
  count_->setObjectName(QStringLiteral("downloadTaskCount"));
  heading->addWidget(title, 1);
  heading->addWidget(count_);
  layout->addLayout(heading);

  empty_ = new QLabel(tr("暂无下载任务"), this);
  empty_->setAlignment(Qt::AlignCenter);
  layout->addWidget(empty_, 1);
  scroll_ = new QScrollArea(this);
  scroll_->setWidgetResizable(true);
  scroll_->setFrameShape(QFrame::NoFrame);
  scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  auto *contents = new QWidget(scroll_);
  cardsLayout_ = new QVBoxLayout(contents);
  // 动态增删卡片后更新内容最小高度，让滚动区域滚动而不压缩卡片。
  cardsLayout_->setSizeConstraint(QLayout::SetMinAndMaxSize);
  cardsLayout_->setContentsMargins(0, 0, 0, 0);
  cardsLayout_->setSpacing(10);
  cardsLayout_->setAlignment(Qt::AlignTop);
  scroll_->setWidget(contents);
  layout->addWidget(scroll_, 1);

  refreshTimer_.setInterval(1000);
  connect(&refreshTimer_, &QTimer::timeout, this,
          &DownloadListWidget::refreshTasks);
  setManager(manager);
}

void DownloadListWidget::setManager(DownloadManager *manager) {
  disconnect(changedConnection_);
  disconnect(destroyedConnection_);
  manager_ = manager;
  if (manager_) {
    changedConnection_ = connect(manager_, &DownloadManager::taskChanged, this,
                                 [this](const DownloadTaskPtr &task) {
                                   // 只更新已展示的任务，移除卡片后不因迟到的
                                   // RPC 响应重新添加。
                                   if (auto *card = widgetForTask(task)) {
                                     card->refresh();
                                     if (task->state() ==
                                             DownloadTask::State::Complete &&
                                         !hasActiveDownloads()) {
                                       clear();
                                       return;
                                     }
                                     updateSummary();
                                   }
                                 });
    destroyedConnection_ =
        connect(manager_, &QObject::destroyed, this, [this]() {
          manager_.clear();
          refreshTimer_.stop();
        });
  }
  updateSummary();
}

DownloadTaskWidget *
DownloadListWidget::widgetForTask(const DownloadTaskPtr &task) const {
  return cards_.value(task.data(), nullptr);
}

void DownloadListWidget::addTask(const DownloadTaskPtr &task) {
  if (!task)
    return;
  if (auto *card = widgetForTask(task)) {
    card->refresh();
  } else {
    auto *newCard = new DownloadTaskWidget(task);
    cards_.insert(task.data(), newCard);
    cardsLayout_->addWidget(newCard);
  }
  updateSummary();
}

void DownloadListWidget::removeTask(const DownloadTaskPtr &task) {
  if (auto *card = cards_.take(task.data())) {
    cardsLayout_->removeWidget(card);
    card->hide();
    card->deleteLater();
  }
  updateSummary();
}

void DownloadListWidget::clear() {
  const auto cards = cards_.values();
  cards_.clear();
  for (auto *card : cards) {
    cardsLayout_->removeWidget(card);
    card->hide();
    card->deleteLater();
  }
  updateSummary();
}

bool DownloadListWidget::hasActiveDownloads() const {
  for (auto *card : cards_) {
    const auto task = card->task();
    if (task && !isFinished(task->state()))
      return true;
  }
  return false;
}

void DownloadListWidget::updateSummary() {
  count_->setText(tr("%1 个任务").arg(cards_.size()));
  empty_->setVisible(cards_.isEmpty());
  scroll_->setVisible(!cards_.isEmpty());
  bool needsRefresh = false;
  for (auto *card : cards_) {
    const auto task = card->task();
    if (task && !task->gid().isEmpty() && !isFinished(task->state())) {
      needsRefresh = true;
      break;
    }
  }
  if (manager_ && needsRefresh) {
    if (!refreshTimer_.isActive())
      refreshTimer_.start();
  } else {
    refreshTimer_.stop();
  }
}

void DownloadListWidget::refreshTasks() {
  // 使用共享指针快照，避免同步信号增删卡片时使遍历失效。
  QList<DownloadTaskPtr> tasks;
  for (auto *card : cards_) {
    const auto task = card->task();
    if (task && !task->gid().isEmpty() && !isFinished(task->state()))
      tasks.append(task);
  }
  QPointer<DownloadManager> manager = manager_;
  for (const auto &task : tasks) {
    if (!manager)
      return;
    manager->refreshTask(task);
  }
}
