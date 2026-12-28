#include "Gui/InstanceAutomationDialog.hpp"
#include "LauncherSpacing_p.hpp"
#include "Gui/InstanceSyncDialog.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QTabWidget>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>

using namespace zml::automation;

namespace {
QLabel *note(QWidget *parent, const QString &text = {}) {
  auto *label = new QLabel(text, parent);
  label->setWordWrap(true);
  label->setTextFormat(Qt::PlainText);
  label->setTextInteractionFlags(Qt::TextSelectableByMouse);
  return label;
}

QString resultToolTip(const QString &text) {
  // 保留原始换行和连续空格，让普通长句可折行，并把路径和外部错误当作纯文本。
  return QStringLiteral(R"(<span style="white-space: pre-wrap">%1</span>)").arg(text.toHtmlEscaped());
}

bool confirm(QWidget *parent, QString title, QString text) {
  QMessageBox question(QMessageBox::Question, title, text, QMessageBox::Yes | QMessageBox::No, parent);
  question.setObjectName("automationConfirm");
  question.setOption(QMessageBox::Option::DontUseNativeDialog);
  question.setTextFormat(Qt::PlainText);
  question.button(QMessageBox::Yes)->setText(title);
  question.button(QMessageBox::No)->setText(InstanceAutomationDialog::tr("取消"));
  question.setDefaultButton(QMessageBox::No);
  return question.exec() == QMessageBox::Yes;
}

QString triggerName(Trigger trigger) {
  switch (trigger) {
  case Trigger::BeforeInstall: return InstanceAutomationDialog::tr("安装前");
  case Trigger::BeforeUpdate: return InstanceAutomationDialog::tr("更新前");
  case Trigger::BeforeDisable: return InstanceAutomationDialog::tr("禁用前");
  case Trigger::Scheduled: return InstanceAutomationDialog::tr("定时快照");
  case Trigger::GameExit: return InstanceAutomationDialog::tr("游戏退出");
  }
  return {};
}

QString stageName(Stage stage) {
  switch (stage) {
  case Stage::Queued: return InstanceAutomationDialog::tr("已排队");
  case Stage::Snapshot: return InstanceAutomationDialog::tr("正在比较并保存快照…");
  case Stage::WaitingForSync: return InstanceAutomationDialog::tr("正在等待同步…");
  case Stage::Checking: return InstanceAutomationDialog::tr("正在检查存储服务…");
  case Stage::Previewing: return InstanceAutomationDialog::tr("正在预览本机和云端差异…");
  case Stage::Applying: return InstanceAutomationDialog::tr("正在同步。保存最后的更改时无法取消。");
  }
  return {};
}
} // namespace

InstanceAutomationDialog::InstanceAutomationDialog(InstanceAutomation &automation,
    zml::storage::SyncTarget instance, QWidget *parent)
    : QDialog(parent), service(&automation), target(std::move(instance)) {
  setObjectName("instanceAutomationDialog");
  setWindowTitle(tr("实例自动化 · %1").arg(target.game.dirName()));
  resize(710, 555);
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(LauncherSpacing::dialog);
  layout->setSpacing(10);
  auto *tabs = new QTabWidget(this);
  tabs->setObjectName("automationTabs");
  layout->addWidget(tabs, 1);
  // 表单单独滚动，窄窗口中保留状态和操作按钮。
  auto *scroll = new QScrollArea(tabs);
  scroll->setFrameShape(QFrame::NoFrame);
  scroll->setWidgetResizable(true);
  settings = new QWidget;
  scroll->setWidget(settings);
  tabs->addTab(scroll, tr("自动化设置"));
  auto *form = new QVBoxLayout(settings);
  form->setContentsMargins(LauncherSpacing::card);
  form->setSpacing(10);

  auto *changes = new QGroupBox(tr("变更前保存配置修订版（不含存档）"), settings);
  auto *options = new QHBoxLayout(changes);
  auto check = [](QWidget *group, const QString &name, const QString &text) {
    auto *box = new QCheckBox(text, group);
    box->setObjectName(name);
    return box;
  };
  beforeInstall = check(changes, "autoBeforeInstall", tr("安装模组前"));
  beforeUpdate = check(changes, "autoBeforeUpdate", tr("更新前"));
  beforeDisable = check(changes, "autoBeforeDisable", tr("禁用模组前"));
  for (auto *box : {beforeInstall, beforeUpdate, beforeDisable}) options->addWidget(box);
  form->addWidget(changes);

  auto *full = new QGroupBox(tr("实例快照"), settings);
  auto *schedule = new QFormLayout(full);
  onExit = check(full, "autoOnExit", tr("退出游戏后保存快照，包含存档和截图"));
  schedule->addRow(onExit);
  interval = new QSpinBox(full);
  interval->setObjectName("autoInterval");
  interval->setRange(0, 7 * 24 * 60);
  interval->setSuffix(tr(" 分钟"));
  interval->setSpecialValueText(tr("关闭", "off"));
  schedule->addRow(tr("定时快照间隔"), interval);
  keep = new QSpinBox(full);
  keep->setObjectName("autoKeepFull");
  keep->setRange(0, 1000);
  const auto updateSuffix = [this](int count) {
    keep->setSuffix(count == 1 ? tr(" 份", "one snapshot") : tr(" 份"));
  };
  updateSuffix(keep->value());
  connect(keep, &QSpinBox::valueChanged, this, updateSuffix);
  keep->setSpecialValueText(tr("不提醒"));
  schedule->addRow(tr("快照数量提醒上限"), keep);
  schedule->addRow(note(full, tr("定时快照仅在启动器运行时生效，游戏中会推迟到退出后保存。超过提醒上限只会提示，不会自动删除旧快照。")));
  form->addWidget(full);

  auto *cloud = new QGroupBox(tr("游戏正常退出后同步"), settings);
  auto *syncLayout = new QFormLayout(cloud);
  sync = new QComboBox(cloud);
  sync->setObjectName("autoSync");
  sync->addItem(tr("关闭", "off"), int(SyncMode::Off));
  sync->addItem(tr("仅预览差异"), int(SyncMode::Preview));
  sync->addItem(tr("只允许上传"), int(SyncMode::Upload));
  sync->addItem(tr("只允许下载"), int(SyncMode::Download));
  sync->addItem(tr("允许双向传输"), int(SyncMode::Both));
  syncLayout->addRow(tr("自动同步方式"), sync);
  destination = note(cloud);
  destination->setObjectName("autoDestination");
  syncLayout->addRow(destination);
  form->addWidget(cloud);
  form->addStretch();

  auto *records = new QWidget(tabs);
  tabs->addTab(records, tr("本次运行的任务记录"));
  auto *logLayout = new QVBoxLayout(records);
  history = new QTreeWidget(records);
  history->setObjectName("autoHistory");
  history->setRootIsDecorated(false);
  history->setAlternatingRowColors(true);
  history->setHeaderLabels({tr("完成时间"), tr("触发条件"), tr("结果")});
  history->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
  history->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
  history->setWordWrap(true);
  logLayout->addWidget(history);
  logLayout->addWidget(note(records, tr("在「复制、备份与存档」中查看配置时间线或恢复快照。")));

  status = note(this);
  status->setObjectName("autoStatus");
  layout->addWidget(status);
  auto *buttons = new QHBoxLayout;
  auto button = [this, buttons](const QString &name, const QString &text) {
    auto *item = new QPushButton(text, this);
    item->setObjectName(name);
    item->setAutoDefault(false);
    buttons->addWidget(item);
    return item;
  };
  reviewButton = button("autoReview", tr("云同步…"));
  retryButton = button("autoRetry", tr("重试任务"));
  cancelButton = button("autoCancelTask", tr("取消任务"));
  buttons->addStretch();
  resetButton = button("autoReset", tr("关闭并重置…"));
  saveButton = button("autoSave", tr("保存"));
  auto *close = button("autoClose", tr("关闭"));
  connect(close, &QPushButton::clicked, this, &QDialog::reject);
  connect(saveButton, &QPushButton::clicked, this, &InstanceAutomationDialog::save);
  connect(reviewButton, &QPushButton::clicked, this, &InstanceAutomationDialog::review);
  connect(resetButton, &QPushButton::clicked, this, &InstanceAutomationDialog::reset);
  connect(sync, &QComboBox::currentIndexChanged, this, [this, scroll] {
    refresh();
    // 切换方向后，等布局更新再显示需要核对的同步范围。
    if (scroll->isVisible())
      QTimer::singleShot(0, scroll, [this, scroll] { scroll->ensureWidgetVisible(destination, 0, 4); });
  });
  connect(retryButton, &QPushButton::clicked, this, [this] {
    if (!service) return;
    const auto result = service->retry(target.game);
    if (!result) setStatus(result.error());
    refresh();
  });
  connect(cancelButton, &QPushButton::clicked, this, [this] {
    if (!service) return;
    const bool requested = service->cancel(service->activeJob(target.game));
    setStatus(requested ? tr("正在取消。已保存的快照会保留。") : tr("任务已完成或正在保存，无法取消。"));
  });
  connect(service, &InstanceAutomation::stageChanged, this, [this](QUuid, const QDir &game, Stage stage) {
    if (game != target.game) return;
    setStatus(stageName(stage));
    refresh();
  });
  connect(service, &InstanceAutomation::finished, this, [this](const Report &report) {
    if (report.game != target.game) return;
    setStatus(report.message);
    refresh();
  });
  connect(service, &QObject::destroyed, this, &QDialog::reject);
  layout->addLayout(buttons);
  load();
}

void InstanceAutomationDialog::setStatus(const QString &text) {
  status->setText(text);
  status->setAccessibleName(text);
  const auto metrics = status->fontMetrics();
  const int available = qMin(width(), 710) - LauncherSpacing::dialog.left() - LauncherSpacing::dialog.right();
  if (status->minimumSizeHint().width() > available || status->heightForWidth(available) > 5 * metrics.lineSpacing()) {
    status->setText(metrics.elidedText(text.simplified(), Qt::ElideMiddle, available));
    status->setToolTip(resultToolTip(text));
  } else {
    status->setToolTip({});
  }
}

void InstanceAutomationDialog::load() {
  if (!service) return;
  const auto result = service->policy(target.game);
  invalidPolicy = !result;
  const auto policy = result.value_or(Policy{});
  beforeInstall->setChecked(policy.beforeInstall);
  beforeUpdate->setChecked(policy.beforeUpdate);
  beforeDisable->setChecked(policy.beforeDisable);
  onExit->setChecked(policy.fullOnExit);
  interval->setValue(policy.intervalMinutes);
  keep->setValue(policy.keepFull);
  sync->setCurrentIndex(sync->findData(int(policy.sync)));
  const auto reports = service->history(target.game);
  if (!result) setStatus(result.error());
  else if (!service->activeJob(target.game).isNull()) setStatus(tr("任务进行中，关闭窗口不会停止任务。"));
  else if (policy.sync != SyncMode::Off && !service->hasApproval(target.game))
    setStatus(tr("自动同步已暂停。请核对存储账号、同步位置和方向，再保存自动化设置。"));
  else if (!reports.isEmpty()) setStatus(reports.first().message);
  else setStatus(tr("关闭窗口会放弃未保存的更改。"));
  refresh();
}

void InstanceAutomationDialog::refresh() {
  if (!service) return;
  const bool busy = !service->activeJob(target.game).isNull();
  settings->setEnabled(!busy && !invalidPolicy);
  saveButton->setEnabled(settings->isEnabled());
  resetButton->setEnabled(!busy);
  reviewButton->setEnabled(!busy && service->storageManager());
  retryButton->setVisible(service->canRetry(target.game));
  cancelButton->setVisible(busy);
  const auto mode = SyncMode(sync->currentData().toInt());
  if (mode == SyncMode::Off)
    destination->setText(tr("要启用自动同步，请先在「云同步」中选择账号和同步内容。"));
  else {
    const auto current = service->approval(target.game, mode);
    destination->setText(current ? current->description.section('\n', 1) : current.error());
  }
  // 即使平台样式尚未重新计算表单行高，也不能截掉将被授权的目标和范围。
  const int lines = 1 + int(destination->text().count('\n'));
  destination->setMinimumHeight(destination->fontMetrics().lineSpacing() * lines + 4);
  history->clear();
  for (const auto &report : service->history(target.game)) {
    const auto snapshot = report.snapshot.path.isEmpty() ? QString{} :
        (report.snapshot.reused ? tr("内容未变，沿用快照 · ") : tr("已保存快照 · "));
    auto *row = new QTreeWidgetItem(history, {report.finishedAt.toLocalTime().toString("HH:mm:ss"),
                                            triggerName(report.trigger), snapshot + report.message});
    auto details = row->text(2);
    if (!report.snapshot.path.isEmpty())
      details += '\n' + QDir::toNativeSeparators(report.snapshot.path);
    row->setToolTip(2, resultToolTip(details));
    row->setData(2, Qt::AccessibleDescriptionRole, details);
  }
}

void InstanceAutomationDialog::save() {
  if (!service || invalidPolicy) return;
  Policy policy{beforeInstall->isChecked(), beforeUpdate->isChecked(), beforeDisable->isChecked(),
                onExit->isChecked(), interval->value(), SyncMode(sync->currentData().toInt()), keep->value()};
  Approval approved;
  if (policy.sync != SyncMode::Off) {
    const auto current = service->approval(target.game, policy.sync);
    if (!current) return setStatus(current.error());
    const auto warning = policy.sync == SyncMode::Preview
        ? tr("游戏正常退出后会比较本机和云端的文件，不会上传或下载实例内容。")
        : tr("游戏正常退出后会按所选方向自动传输新增内容。存档可能包含玩家资料和数据包。遇到文件冲突、需要覆盖文件或发现不受信任的模组时，自动同步会停止。");
    if (!confirm(this, tr("保存自动同步设置"), current->description + "\n\n" + warning + tr("\n确认保存这些设置吗？"))) return;
    approved = *current;
  }
  if (!service) return;
  const auto saved = service->savePolicy(target.game, policy, approved);
  if (!saved) return setStatus(saved.error());
  accept();
}

void InstanceAutomationDialog::review() {
  if (!service || !service->storageManager()) return;
  auto *dialog = new InstanceSyncDialog(*service->storageManager(), target, this);
  if (const auto reserved = service->reserveManualSync(*dialog); !reserved) {
    dialog->deleteLater();
    return setStatus(reserved.error());
  }
  dialog->setAttribute(Qt::WA_DeleteOnClose);
  connect(dialog, &QDialog::finished, this, [this, dialog](int result) {
    if (!service) return;
    refresh();
    const auto requested = dialog->requestedVersion();
    if (result == QDialog::Accepted && requested) {
      setStatus(tr("请在「基本设置」中核对游戏版本和加载器。尚未保存或安装。"));
      emit versionRequested(*requested);
      return;
    }
    setStatus(tr("更改同步账号或内容后，请重新保存自动化设置。"));
  });
  dialog->open();
}

void InstanceAutomationDialog::reset() {
  if (!service || !confirm(this, tr("关闭并重置自动化"),
      tr("关闭所有自动任务并恢复默认设置？已保存的快照和云同步关联会保留。"))) return;
  if (!service) return;
  const auto saved = service->savePolicy(target.game, {});
  if (!saved) return setStatus(saved.error());
  load();
  setStatus(tr("已关闭该实例的自动化。"));
}
