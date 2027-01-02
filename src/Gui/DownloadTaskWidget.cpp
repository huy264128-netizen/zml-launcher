#include "CardGlass_p.hpp"
#include "Gui/DownloadTaskWidget.hpp"
#include "LauncherSpacing_p.hpp"

#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QProgressBar>
#include <QPushButton>
#include <QMessageBox>
#include <QPainter>
#include <QStyle>
#include <QTextDocument>
#include <QVBoxLayout>
#include <utility>

namespace {
using Action = DownloadTask::Action;
using State = DownloadTask::State;

// 文件名或目录中有整行都放不下的片段时，仅在显示时折行，保留原文。
class FileLabel final : public QLabel {
public:
  using QLabel::QLabel;

  int heightForWidth(int width) const override {
    if (bounds(width, Qt::TextWordWrap).width() <= width)
      return QLabel::heightForWidth(width);
    return bounds(width, Qt::TextWrapAnywhere).height();
  }

protected:
  void paintEvent(QPaintEvent *event) override {
    const int width = contentsRect().width();
    if (bounds(width, Qt::TextWordWrap).width() <= width)
      return QLabel::paintEvent(event);
    QPainter painter(this);
    style()->drawItemText(&painter, contentsRect(),
                          int(alignment()) | Qt::TextWrapAnywhere, palette(),
                          isEnabled(), text(), foregroundRole());
  }

private:
  QRect bounds(int width, int flags) const {
    return fontMetrics().boundingRect(QRect(0, 0, width, 0), flags, text());
  }
};

QString stateText(DownloadTask::State state) {
  switch (state) {
  case DownloadTask::State::Waiting:
    return DownloadTaskWidget::tr("排队中");
  case DownloadTask::State::Active:
    return DownloadTaskWidget::tr("下载中");
  case DownloadTask::State::Paused:
    return DownloadTaskWidget::tr("已暂停");
  case DownloadTask::State::Complete:
    return DownloadTaskWidget::tr("下载完成");
  case DownloadTask::State::Retryable:
    return DownloadTaskWidget::tr("可手动重试");
  case DownloadTask::State::Failed:
    return DownloadTaskWidget::tr("下载失败");
  case DownloadTask::State::Removed:
    return DownloadTaskWidget::tr("已取消");
  }
  return {};
}
} // namespace

QString DownloadTaskWidget::sizeText(qint64 bytes) {
  const QLocale locale;
  // 不足 1 KiB 时 Qt 会拼入系统语言的单位（如“1 bytes”）。保留本地数字格式。
  if (bytes < 1024)
    return locale.toString(qMax(qint64{0}, bytes)) + QStringLiteral(" B");
  return locale.formattedDataSize(bytes, 2, QLocale::DataSizeIecFormat);
}

DownloadTaskWidget::DownloadTaskWidget(DownloadTaskPtr task, QWidget *parent)
    : QFrame(parent), task_(std::move(task)) {
  setObjectName(QStringLiteral("downloadTaskCard"));
  new zml::render::CardGlass(this, 10);
  setFrameShape(QFrame::StyledPanel);
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Maximum);
  // 卡片外观由主窗口样式表统一提供（LauncherStyle_p.hpp）。

  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(LauncherSpacing::card);
  layout->setSpacing(LauncherSpacing::gap);
  auto *heading = new QHBoxLayout;
  title_ = new FileLabel(this);
  title_->setObjectName(QStringLiteral("downloadTaskTitle"));
  title_->setWordWrap(true);
  title_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  status_ = new QLabel(this);
  status_->setObjectName(QStringLiteral("downloadTaskStatus"));
  heading->addWidget(title_, 1);
  heading->addWidget(status_, 0, Qt::AlignTop);
  layout->addLayout(heading);

  source_ = new QLabel(this);
  source_->setObjectName("downloadTaskSource");
  source_->setWordWrap(true);
  source_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  auto *details = new QHBoxLayout;
  details->addWidget(source_, 1);
  layout->addLayout(details);

  progress_ = new QProgressBar(this);
  progress_->setObjectName(QStringLiteral("downloadTaskProgress"));
  progress_->setAccessibleName(tr("下载进度"));
  progress_->setTextVisible(false);
  layout->addWidget(progress_);

  size_ = new QLabel(this);
  size_->setObjectName(QStringLiteral("downloadTaskSize"));
  size_->setWordWrap(true);
  size_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  directory_ = new FileLabel(this);
  directory_->setObjectName(QStringLiteral("downloadTaskDirectory"));
  directory_->setWordWrap(true);
  directory_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  error_ = new QLabel(this);
  error_->setObjectName(QStringLiteral("downloadTaskError"));
  error_->setWordWrap(true);
  error_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  error_->setTextInteractionFlags(Qt::TextSelectableByMouse);
  for (QLabel *label : {title_, status_, source_, size_, directory_, error_})
    label->setTextFormat(Qt::PlainText);
  layout->addWidget(size_);
  layout->addWidget(directory_);
  layout->addWidget(error_);

  toggle_ = new QPushButton(tr("暂停"), this);
  toggle_->setObjectName("downloadToggle");
  cancel_ = new QPushButton(tr("取消下载…"), this);
  cancel_->setObjectName("downloadCancel");
  retry_ = new QPushButton(tr("重试"), this);
  retry_->setObjectName("downloadRetry");
  for (auto *button : {toggle_, retry_, cancel_})
    details->addWidget(button);
  connect(toggle_, &QPushButton::clicked, this, [this] {
    if (task_)
      control(task_->state() == State::Paused ? Action::Resume : Action::Pause);
  });
  connect(cancel_, &QPushButton::clicked, this, &DownloadTaskWidget::confirmCancel);
  connect(retry_, &QPushButton::clicked, this, [this] { control(Action::Retry); });
  refresh();
}

QString DownloadTaskWidget::categoryText(DownloadTask::Category category) {
  using Category = DownloadTask::Category;
  switch (category) {
  case Category::Game: return tr("游戏安装");
  case Category::Manifest: return tr("版本列表");
  case Category::Java: return tr("Java 运行时");
  case Category::LauncherUpdate: return tr("启动器更新");
  case Category::Mod: return tr("模组安装");
  case Category::ModUpdate: return tr("模组与整合包更新");
  case Category::Resource: return tr("资源下载");
  case Category::Other: return tr("其他下载");
  }
  return {};
}

void DownloadTaskWidget::setManager(DownloadManager *manager) {
  manager_ = manager;
  refresh();
}

void DownloadTaskWidget::confirmCancel() {
  if (!manager_ || !manager_->can(task_, Action::Cancel))
    return;
  auto *box = new QMessageBox(QMessageBox::Question, tr("取消下载"),
                              tr("确定取消「%1」的下载？").arg(title_->text()),
                              QMessageBox::Yes | QMessageBox::No, this);
  box->button(QMessageBox::Yes)->setText(tr("取消下载"));
  box->button(QMessageBox::No)->setText(tr("保留任务"));
  box->setObjectName("downloadCancelConfirmation");
  box->setTextFormat(Qt::PlainText);
  box->setInformativeText(tr("关联的安装或更新可能会中止。已完成的其他文件会保留。"));
  box->setDefaultButton(QMessageBox::No);
  box->setAttribute(Qt::WA_DeleteOnClose);
  connect(box, &QMessageBox::finished, this, [this](int result) {
    if (result == QMessageBox::Yes && manager_ && manager_->can(task_, Action::Cancel))
      control(Action::Cancel);
  });
  box->open();
}

void DownloadTaskWidget::control(Action action) {
  if (!manager_ || !task_)
    return;
  const QPointer<DownloadTaskWidget> guard(this);
  const auto task = task_;
  bool accepted = false;
  switch (action) {
  case Action::Pause: accepted = manager_->pauseTask(task); break;
  case Action::Resume: accepted = manager_->resumeTask(task); break;
  case Action::Cancel: accepted = manager_->cancelTask(task); break;
  case Action::Retry: accepted = bool(manager_->retryTask(task)); break;
  case Action::None: break;
  }
  if (!guard)
    return;
  refresh();
  if (!accepted) {
    error_->setText(tr("操作失败，请检查下载状态和保存位置后重试。"));
    error_->show();
  }
}

void DownloadTaskWidget::refresh() {
  auto can = [this](Action action) { return manager_ && manager_->can(task_, action); };
  toggle_->setVisible(can(Action::Pause) || can(Action::Resume));
  cancel_->setVisible(can(Action::Cancel));
  retry_->setVisible(can(Action::Retry));
  if (!task_) {
    title_->setText(tr("暂无下载任务"));
    progress_->setRange(0, 1000);
    progress_->setValue(0);
    return;
  }

  const auto title = task_->displayName().isEmpty() ? tr("下载任务") : task_->displayName();
  title_->setText(title);
  title_->setToolTip(Qt::convertFromPlainText(title));
  setAccessibleName(title);
  toggle_->setText(task_->state() == State::Paused ? tr("继续") : tr("暂停"));
  auto status = stateText(task_->state());
  if (task_->state() == State::Retryable)
    status = tr("请在 %1 秒内重试").arg(task_->retrySecondsLeft());
  switch (task_->pendingAction()) {
  case Action::Pause: status = tr("正在暂停…"); break;
  case Action::Resume: status = tr("正在恢复下载…"); break;
  case Action::Cancel: status = tr("正在取消…"); break;
  default: break;
  }
  status_->setText(status);
  QStringList info{categoryText(task_->category())};
  if (task_->id())
    info << tr("下载编号 %1").arg(task_->id());
  const auto &hosts = task_->sourceHosts();
  if (hosts.size() == 1)
    info << hosts.first();
  else if (!hosts.isEmpty())
    info << tr("%1 等 %2 个来源").arg(hosts.first()).arg(hosts.size());
  source_->setToolTip(hosts.join('\n').toHtmlEscaped());
  if (task_->attempt() > 1)
    info << tr("第 %1 次尝试").arg(task_->attempt());
  source_->setText(info.join(" · "));

  const auto completed = task_->completedBytes();
  const auto total = task_->totalBytes();
  const bool complete = task_->state() == State::Complete;
  const int progress = complete ? 1000 :
      total > 0 ? qMin(999, int(1000.0L * qMin(completed, total) / total)) : 0;
  if (total == 0 && task_->state() == State::Active) {
    progress_->setRange(0, 0);
  } else {
    progress_->setRange(0, 1000);
    progress_->setValue(progress);
  }
  QString sizes = total > 0 ? tr("%1 / %2 · %3%")
                                 .arg(sizeText(completed), sizeText(total))
                                 .arg(progress / 10)
                           : tr("已下载 %1").arg(sizeText(completed));
  if (task_->state() == State::Active)
    sizes += tr(" · %1/s").arg(sizeText(task_->bytesPerSecond()));
  size_->setText(sizes);
  progress_->setAccessibleDescription(sizes);
  const auto directory = task_->directory().isEmpty() ? tr("默认下载目录") : task_->directory();
  directory_->setVisible(!task_->isManaged());
  directory_->setText(tr("保存到 %1").arg(directory));
  if (task_->isManaged() && complete)
    status_->setToolTip(tr("文件已下载。请在发起下载的页面查看文件校验和安装结果。"));
  directory_->setToolTip(Qt::convertFromPlainText(directory));
  QString error = task_->error();
  if (task_->state() == State::Retryable)
    error += tr("  请在倒计时结束前点击「重试」，超时后本次下载将结束。");
  if (task_->isManaged() && task_->isTerminal() && !complete)
    error += tr("  如需重试，请在发起下载的页面重新操作。");
  error_->setText(error);
  error_->setVisible(!error.isEmpty());
}
