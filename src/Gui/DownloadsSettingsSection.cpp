#include "Gui/DownloadsSettingsSection.hpp"
#include "Download/DownloadManager.hpp"
#include <QApplication>
#include <QBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStyle>
#include <utility>

namespace {
QLabel *label(QWidget *parent, const QString &text = {}, bool heading = false) {
  auto *result = new QLabel(text, parent);
  result->setTextFormat(Qt::PlainText);
  result->setWordWrap(true);
  if (heading) {
    auto font = result->font();
    font.setWeight(QFont::DemiBold);
    result->setFont(font);
  }
  return result;
}
} // namespace

SettingsPage::Page DownloadsSettingsSection::page(DownloadManager &downloads,
                                                  WriteAccess mayWrite,
                                                  Bind bind) {
  return {"downloads", tr("下载与网络"),
          QApplication::style()->standardIcon(QStyle::SP_DriveNetIcon), 40,
          [manager = QPointer<DownloadManager>(&downloads),
           mayWrite = std::move(mayWrite),
           bind = std::move(bind)](QWidget *parent) {
            auto *section =
                new DownloadsSettingsSection(manager, mayWrite, parent);
            if (bind)
              bind(*section);
            return section;
          }};
}

DownloadsSettingsSection::DownloadsSettingsSection(DownloadManager *downloads,
                                                   WriteAccess access,
                                                   QWidget *parent)
    : SettingsSection(SaveMode::Managed, parent), manager(downloads),
      mayWrite(std::move(access)) {
  setObjectName("downloadsSettingsSection");
  auto *column = new QVBoxLayout(this);
  column->setContentsMargins(2, 4, 6, 4);
  column->setSpacing(10);
  auto *permission = new QHBoxLayout;
  accessNotice = label(this);
  accessNotice->setObjectName("downloadsAccessNotice");
  checkAccess = new QPushButton(tr("重新检查"), this);
  checkAccess->setObjectName("downloadsCheckAccess");
  permission->addWidget(accessNotice, 1);
  permission->addWidget(checkAccess);
  column->addLayout(permission);

  limitRow = new QWidget(this);
  auto *row = new QHBoxLayout(limitRow);
  row->setContentsMargins(0, 0, 0, 0);
  auto *caption = label(limitRow, tr("并发上限"), true);
  limit = new QSpinBox(limitRow);
  limit->setObjectName("settingsDownloadConcurrency");
  limit->setAccessibleName(caption->text());
  limit->setAccessibleDescription(
      tr("与下载中心同步，立即生效，仅限本次运行。"));
  limit->setRange(1, DownloadManager::maxConcurrency);
  limit->setKeyboardTracking(false);
  caption->setBuddy(limit);
  row->addWidget(caption);
  row->addWidget(limit);
  row->addStretch();
  column->addWidget(limitRow);
  limitNotice = label(this);
  limitNotice->setObjectName("downloadsLimitNotice");
  column->addWidget(limitNotice);

  column->addStretch();

  connect(this, &SettingsSection::refreshRequested, this,
          &DownloadsSettingsSection::refreshAvailability);
  connect(this, &SettingsSection::stateChanged, this,
          &DownloadsSettingsSection::updateControls);
  connect(checkAccess, &QPushButton::clicked, this,
          &DownloadsSettingsSection::refreshAvailability);
  if (manager) {
    connect(manager, &DownloadManager::concurrencyChanged, this, [this] {
      limitRejected = false;
      refreshAvailability();
    });
    connect(manager, &QObject::destroyed, this, [this] {
      manager.clear();
      refreshAvailability();
    });
  }
  connect(limit, &QSpinBox::valueChanged, this,
          &DownloadsSettingsSection::changeConcurrency);
}

bool DownloadsSettingsSection::authorized() const {
  return manager && manager->thread() == thread() && mayWrite && mayWrite();
}

void DownloadsSettingsSection::refreshAvailability() {
  if (state().busy)
    return;
  const bool writable = authorized();
  const bool available = manager && manager->thread() == thread();
  accessNotice->setVisible(!writable);
  if (!available)
    accessNotice->setText(tr("下载服务不可用，无法修改本次运行的设置。"));
  else if (!mayWrite)
    accessNotice->setText(tr("无法确认修改权限，下载设置暂时只读。"));
  else if (!writable)
    accessNotice->setText(tr("当前无权修改下载设置，权限恢复后可重新检查。"));
  checkAccess->setVisible(!writable && available && bool(mayWrite));

  confirmedLimit = available ? manager->concurrency() : 0;
  const bool supported =
      confirmedLimit >= limit->minimum() && confirmedLimit <= limit->maximum();
  {
    const QSignalBlocker block(limit);
    limitRow->setVisible(supported);
    // 键盘输入尚未确认时，撤回权限也要撤销控件里的临时数字。
    if (supported && (!writable || limit->value() != confirmedLimit))
      limit->setValue(confirmedLimit);
  }
  limitNotice->setVisible(available);
  if (!supported) {
    limitRejected = false;
    limitNotice->setText(tr("当前下载后端不支持调整并发上限。"));
  } else if (limitRejected) {
    limitNotice->setText(
        tr("未能调整本次运行的并发上限，已恢复下载中心的当前值。请重试。"));
  } else {
    limitNotice->setText(
        tr("可同时下载 1–%1 个文件。更改与下载中心同步，"
           "立即生效，仅限本次运行。调低上限不会中断正在下载的文件。")
            .arg(DownloadManager::maxConcurrency));
  }

  setState({.writable = writable,
            .error = !available ? Error::Load : limitRejected ? Error::Save : Error::None});
  updateControls();
}

void DownloadsSettingsSection::updateControls() {
  const QSignalBlocker block(limit);
  limit->setEnabled(canWrite() && !limitRow->isHidden());
}

void DownloadsSettingsSection::changeConcurrency(int value) {
  if (!canWrite() || !authorized() || limitRow->isHidden() ||
      value == confirmedLimit) {
    refreshAvailability();
    return;
  }
  // 其他入口的调整优先。同步通知可能在 setConcurrency 返回前发出。
  const QPointer<DownloadsSettingsSection> guard(this);
  const bool accepted = manager->concurrency() == confirmedLimit &&
                        manager->setConcurrency(value);
  if (!guard)
    return;
  limitRejected = !accepted || !manager || manager->concurrency() != value;
  refreshAvailability();
}
