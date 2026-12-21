#include "Gui/DownloadTestPage.hpp"
#include "Download/DownloadManager.hpp"
#include "Gui/DownloadListWidget.hpp"
#include "Gui/DownloadTaskWidget.hpp"

#include <QDir>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QStandardPaths>
#include <QTimer>
#include <QVBoxLayout>
#include <utility>

namespace {
constexpr qint64 MiB = 1024 * 1024;

// 演示后端只在内存中发布状态，所有任务和真实下载任务使用相同的共享指针。
class PreviewDownloadManager final : public DownloadManager {
public:
  explicit PreviewDownloadManager(QObject *parent) : DownloadManager(parent) {
    const QString directory = QDir(QStandardPaths::writableLocation(
                                       QStandardPaths::AppLocalDataLocation))
                                  .filePath(QStringLiteral("minecraft"));
    addSample("minecraft-1.21.1-client.jar", directory,
              DownloadTask::State::Active, 42 * MiB, 128 * MiB);
    addSample("assets-index.json", directory, DownloadTask::State::Waiting, 0,
              256 * 1024);
    addSample(tr("高清材质包.zip"), directory, DownloadTask::State::Paused,
              64 * MiB, 256 * MiB);
    addSample("lwjgl-3.3.3.jar", directory, DownloadTask::State::Complete,
              8 * MiB, 8 * MiB);
    addSample("fabric-installer.jar", directory, DownloadTask::State::Failed,
              2 * MiB, 12 * MiB, tr("连接超时，请稍后重试。"));
    addSample(tr("旧版模组缓存.zip"), directory, DownloadTask::State::Removed,
              5 * MiB, 48 * MiB);
    addSample(tr("正在接收的数据包.bin"), directory,
              DownloadTask::State::Active, 3 * MiB, 0);
  }

  DownloadTaskPtr download(QStringList urls, QString directory,
                           QString fileName) override {
    return DownloadTaskPtr::create(std::move(urls), std::move(directory),
                                   std::move(fileName));
  }

  void refreshTask(const DownloadTaskPtr &task) override {
    if (task)
      emit taskChanged(task);
  }

  QList<DownloadTaskPtr> tasks() const {
    QList<DownloadTaskPtr> tasks;
    for (const auto &sample : samples_)
      tasks.append(sample.task);
    return tasks;
  }

  void advance() {
    for (const auto &sample : samples_) {
      const auto &task = sample.task;
      if (task->state() != DownloadTask::State::Active)
        continue;
      const qint64 total = task->totalBytes();
      qint64 completed = task->completedBytes() + MiB / 2;
      if (total > 0)
        completed = qMin(completed, total);
      updateTask(task,
                 total > 0 && completed == total ? DownloadTask::State::Complete
                                                 : DownloadTask::State::Active,
                 completed, total);
    }
  }

  void reset() {
    for (const auto &sample : samples_)
      updateTask(sample.task, sample.state, sample.completed, sample.total,
                 sample.error);
  }

private:
  struct Sample {
    DownloadTaskPtr task;
    DownloadTask::State state;
    qint64 completed;
    qint64 total;
    QString error;
  };
  QList<Sample> samples_;

  void addSample(const QString &name, const QString &directory,
                 DownloadTask::State state, qint64 completed, qint64 total,
                 const QString &error = {}) {
    auto task = download({QStringLiteral("https://example.invalid/") + name},
                         directory, name);
    samples_.append({task, state, completed, total, error});
    updateTask(task, state, completed, total, error);
  }
};
} // namespace

DownloadTestPage::DownloadTestPage(QWidget *parent) : QWidget(parent) {
  auto *manager = new PreviewDownloadManager(this);
  const auto tasks = manager->tasks();
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(24, 20, 24, 20);
  layout->setSpacing(16);
  auto *title = new QLabel(tr("下载组件预览"), this);
  QFont titleFont = title->font();
  titleFont.setPointSize(18);
  titleFont.setBold(true);
  title->setFont(titleFont);
  layout->addWidget(title);
  auto *description = new QLabel(
      tr("演示数据 · 进度自动变化，可查看不同状态与空列表效果。"), this);
  description->setWordWrap(true);
  layout->addWidget(description);

  auto *controls = new QHBoxLayout;
  auto *toggleAnimation = new QPushButton(tr("暂停动画"), this);
  toggleAnimation->setObjectName(QStringLiteral("togglePreviewAnimation"));
  auto *restart = new QPushButton(tr("重播"), this);
  restart->setObjectName(QStringLiteral("restartDownloadPreview"));
  auto *toggleList = new QPushButton(tr("清空列表"), this);
  toggleList->setObjectName(QStringLiteral("toggleDownloadList"));
  controls->addWidget(toggleAnimation);
  controls->addWidget(restart);
  controls->addWidget(toggleList);
  controls->addStretch();
  layout->addLayout(controls);

  auto *columns = new QHBoxLayout;
  columns->setSpacing(18);
  auto *singleColumn = new QVBoxLayout;
  singleColumn->setSpacing(12);
  singleColumn->addWidget(new QLabel(tr("单个下载任务"), this));
  auto *singleCard = new DownloadTaskWidget(tasks.first(), this);
  singleColumn->addWidget(singleCard);
  singleColumn->addWidget(new QLabel(tr("总大小未知"), this));
  auto *unknownCard = new DownloadTaskWidget(tasks.last(), this);
  singleColumn->addWidget(unknownCard);
  auto *hint = new QLabel(
      tr("左侧任务与右侧列表共享进度，暂停和重播会同时更新两处。"), this);
  hint->setWordWrap(true);
  singleColumn->addWidget(hint);
  singleColumn->addStretch();
  columns->addLayout(singleColumn, 1);

  auto *list = new DownloadListWidget(manager, this);
  // 最后一项用于左侧的未知大小示例，其余六项展示全部下载状态。
  const auto restoreList = [list, tasks]() {
    for (qsizetype i = 0; i + 1 < tasks.size(); ++i)
      list->addTask(tasks[i]);
  };
  restoreList();
  columns->addWidget(list, 2);
  layout->addLayout(columns, 1);

  connect(manager, &DownloadManager::taskChanged, singleCard,
          [singleCard](const DownloadTaskPtr &task) {
            if (task == singleCard->task())
              singleCard->refresh();
          });
  connect(manager, &DownloadManager::taskChanged, unknownCard,
          [unknownCard](const DownloadTaskPtr &task) {
            if (task == unknownCard->task())
              unknownCard->refresh();
          });

  auto *timer = new QTimer(this);
  timer->setObjectName(QStringLiteral("downloadPreviewTimer"));
  timer->setInterval(150);
  connect(timer, &QTimer::timeout, manager,
          [manager]() { manager->advance(); });
  connect(toggleAnimation, &QPushButton::clicked, this,
          [timer, toggleAnimation]() {
            if (timer->isActive()) {
              timer->stop();
              toggleAnimation->setText(tr("继续动画"));
            } else {
              timer->start();
              toggleAnimation->setText(tr("暂停动画"));
            }
          });
  connect(toggleList, &QPushButton::clicked, this,
          [list, toggleList, restoreList]() {
            if (list->taskCount() == 0) {
              restoreList();
              toggleList->setText(tr("清空列表"));
            } else {
              list->clear();
              toggleList->setText(tr("恢复列表"));
            }
          });
  connect(restart, &QPushButton::clicked, this,
          [manager, timer, list, toggleList, toggleAnimation, restoreList]() {
            manager->reset();
            if (list->taskCount() == 0)
              restoreList();
            toggleList->setText(tr("清空列表"));
            toggleAnimation->setText(tr("暂停动画"));
            timer->start();
          });
  timer->start();
}
