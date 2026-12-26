#include "Gui/InstanceAutomationDialog.hpp"
#include "Gui/InstanceSyncDialog.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QSpinBox>
#include <QTabWidget>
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

bool confirm(QWidget *parent, QString title, QString text) {
  QMessageBox question(QMessageBox::Question, title, text, QMessageBox::Yes | QMessageBox::No, parent);
  question.setObjectName("automationConfirm");
  question.setOption(QMessageBox::Option::DontUseNativeDialog);
  question.setTextFormat(Qt::PlainText);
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
  case Stage::Applying: return InstanceAutomationDialog::tr("正在同步，最终发布期间无法取消。");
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
  layout->setContentsMargins(18, 16, 18, 16);
  layout->setSpacing(10);
  auto *tabs = new QTabWidget(this);
  tabs->setObjectName("automationTabs");
  layout->addWidget(tabs, 1);
  settings = new QWidget(tabs);
  tabs->addTab(settings, tr("自动化策略"));
  auto *form = new QVBoxLayout(settings);
  form->setContentsMargins(14, 12, 14, 12);
  form->setSpacing(10);

  auto *changes = new QGroupBox(tr("变更前保存配置版本"), settings);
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

  auto *full = new QGroupBox(tr("全量快照"), settings);
  auto *schedule = new QFormLayout(full);
  onExit = check(full, "autoOnExit", tr("退出游戏后保存，包含存档和截图"));
  schedule->addRow(onExit);
  interval = new QSpinBox(full);
  interval->setObjectName("autoInterval");
  interval->setRange(0, 7 * 24 * 60);
  interval->setSuffix(tr(" 分钟"));
  interval->setSpecialValueText(tr("关闭", "off"));
  schedule->addRow(tr("启动器运行期间，每隔"), interval);
  keep = new QSpinBox(full);
  keep->setObjectName("autoKeepFull");
  keep->setRange(0, 1000);
  keep->setSuffix(tr(" 份"));
  keep->setSpecialValueText(tr("不限制"));
  schedule->addRow(tr("建议保留的全量快照"), keep);
  schedule->addRow(note(full, tr("运行中的实例会延后到退出时备份。内容相同时复用快照。保留数量仅用于回收建议，不自动删除。")));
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
  syncLayout->addRow(tr("允许的操作"), sync);
  destination = note(cloud);
  destination->setObjectName("autoDestination");
  syncLayout->addRow(destination);
  form->addWidget(cloud);
  form->addStretch();

  auto *records = new QWidget(tabs);
  tabs->addTab(records, tr("本次会话记录"));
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
  logLayout->addWidget(note(records, tr("在“复制、备份与存档”中比较或恢复快照。重试会重新扫描文件，不会再次安装或更新模组。")));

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
  resetButton = button("autoReset", tr("重置…"));
  saveButton = button("autoSave", tr("保存"));
  auto *close = button("autoClose", tr("关闭"));
  connect(close, &QPushButton::clicked, this, &QDialog::reject);
  connect(saveButton, &QPushButton::clicked, this, &InstanceAutomationDialog::save);
  connect(reviewButton, &QPushButton::clicked, this, &InstanceAutomationDialog::review);
  connect(resetButton, &QPushButton::clicked, this, &InstanceAutomationDialog::reset);
  connect(sync, &QComboBox::currentIndexChanged, this, &InstanceAutomationDialog::refresh);
  connect(retryButton, &QPushButton::clicked, this, [this] {
    if (!service) return;
    const auto result = service->retry(target.game);
    if (!result) status->setText(result.error());
    refresh();
  });
  connect(cancelButton, &QPushButton::clicked, this, [this] {
    if (!service) return;
    const bool requested = service->cancel(service->activeJob(target.game));
    status->setText(requested ? tr("已请求取消。已经提交的快照会保留。") : tr("任务正在发布或已经结束。"));
  });
  connect(service, &InstanceAutomation::stageChanged, this, [this](QUuid, const QDir &game, Stage stage) {
    if (game != target.game) return;
    status->setText(stageName(stage));
    refresh();
  });
  connect(service, &InstanceAutomation::finished, this, [this](const Report &report) {
    if (report.game != target.game) return;
    status->setText(report.message);
    refresh();
  });
  connect(service, &QObject::destroyed, this, &QDialog::reject);
  layout->addLayout(buttons);
  load();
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
  if (!result) status->setText(result.error());
  else if (!service->activeJob(target.game).isNull()) status->setText(tr("任务进行中，关闭窗口不会停止任务。"));
  else if (policy.sync != SyncMode::Off && !service->hasApproval(target.game))
    status->setText(tr("自动同步已暂停。请检查账号、目标和允许的方向，重新保存后生效。"));
  else if (!reports.isEmpty()) status->setText(reports.first().message);
  else status->setText(tr("策略只作用于此实例。关闭窗口会放弃未保存的设置。"));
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
    destination->setText(tr("请先在“云同步”中选择账号和同步范围。冲突、覆盖和模组信任均需手动确认。"));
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
        (report.snapshot.reused ? tr("已复用快照 · ") : tr("已保存快照 · "));
    auto *row = new QTreeWidgetItem(history, {report.finishedAt.toLocalTime().toString("HH:mm:ss"),
                                            triggerName(report.trigger), snapshot + report.message});
    row->setToolTip(2, report.snapshot.path.toHtmlEscaped());
  }
}

void InstanceAutomationDialog::save() {
  if (!service || invalidPolicy) return;
  Policy policy{beforeInstall->isChecked(), beforeUpdate->isChecked(), beforeDisable->isChecked(),
                onExit->isChecked(), interval->value(), SyncMode(sync->currentData().toInt()), keep->value()};
  Approval approved;
  if (policy.sync != SyncMode::Off) {
    const auto current = service->approval(target.game, policy.sync);
    if (!current) return status->setText(current.error());
    const auto warning = policy.sync == SyncMode::Preview
        ? tr("退出后会连接该位置读取差异，不传输实例内容。")
        : tr("退出后允许自动传输新增内容。存档可能含玩家资料和数据包。遇到冲突、覆盖或不受信任的模组将停止。");
    if (!confirm(this, tr("确认退出后的操作"), current->description + "\n\n" + warning + tr("\n保存此策略吗？"))) return;
    approved = *current;
  }
  if (!service) return;
  const auto saved = service->savePolicy(target.game, policy, approved);
  if (!saved) return status->setText(saved.error());
  accept();
}

void InstanceAutomationDialog::review() {
  if (!service || !service->storageManager()) return;
  auto *dialog = new InstanceSyncDialog(*service->storageManager(), target, this);
  if (const auto reserved = service->reserveManualSync(*dialog); !reserved) {
    dialog->deleteLater();
    return status->setText(reserved.error());
  }
  dialog->setAttribute(Qt::WA_DeleteOnClose);
  connect(dialog, &QDialog::finished, this, [this, dialog](int result) {
    if (!service) return;
    refresh();
    const auto requested = dialog->requestedVersion();
    if (result == QDialog::Accepted && requested) {
      status->setText(tr("请在基本设置中核对版本清单。尚未保存或安装。"));
      emit versionRequested(*requested);
      return;
    }
    status->setText(tr("如果账号或范围有变化，请重新核对并保存策略。"));
  });
  dialog->open();
}

void InstanceAutomationDialog::reset() {
  if (!service || !confirm(this, tr("重置此实例的策略"),
      tr("关闭全部自动化并重置策略文件？已保存的快照和云同步绑定会保留。"))) return;
  if (!service) return;
  const auto saved = service->savePolicy(target.game, {});
  if (!saved) return status->setText(saved.error());
  load();
  status->setText(tr("已关闭该实例的自动化。"));
}
