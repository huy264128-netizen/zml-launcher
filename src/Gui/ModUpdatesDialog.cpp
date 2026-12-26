#include "Gui/ModUpdatesDialog.hpp"
#include "Gui/CurseForgeSettings.hpp"
#include "ModSource/CurseForgeSource.hpp"
#include <QCheckBox>
#include <QComboBox>
#include <QFileDialog>
#include <QHeaderView>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QtConcurrentRun>
#include <algorithm>

using namespace ModUpdate;
namespace {
QString versionLabel(const ModRelease &version) {
  QString text = version.version;
  if (text.isEmpty())
    text = version.releaseId;
  else if (version.releaseId != text)
    text += " · " + version.releaseId;
  if (version.channel == ModRelease::Channel::Beta)
    text += " · Beta";
  if (version.channel == ModRelease::Channel::Alpha)
    text += " · Alpha";
  return text;
}
} // namespace

ModUpdatesDialog::ModUpdatesDialog(DownloadManager &downloads, Target current,
                                   QList<Target> packs, QStringList selection,
                                   QWidget *parent)
    : QDialog(parent), downloads(downloads), current(std::move(current)),
      packs(std::move(packs)), selection(std::move(selection)) {
  setObjectName("modUpdatesDialog");
  setWindowTitle(
      tr("模组和整合包更新 · %1").arg(this->current.instance.dirName()));
  resize(810, 550);
  auto *layout = new QVBoxLayout(this);
  layout->setSpacing(10);
  auto button = [this](const QString &label, const char *name) {
    auto *value = new QPushButton(label, this);
    value->setAutoDefault(false);
    value->setObjectName(name);
    return value;
  };
  auto *toolbar = new QHBoxLayout;
  mode = new QComboBox(this);
  mode->setObjectName("updateMode");
  mode->setAccessibleName(tr("更新范围"));
  mode->addItems({tr("当前实例的模组"), tr("当前实例的整合包"),
                  tr("此游戏目录的整合包"), tr("撤销上次更新")});
  channel = new QComboBox(this);
  channel->setObjectName("updateChannel");
  channel->setAccessibleName(tr("发布渠道"));
  channel->addItems({tr("仅稳定版"), tr("含 Beta"), tr("含 Beta 和 Alpha")});
  source = new QComboBox(this);
  source->setObjectName("updateSource");
  source->setAccessibleName(tr("更新来源"));
  source->addItem("Modrinth", "modrinth");
  source->addItem("CurseForge", "curseforge");
  toolbar->addWidget(mode);
  toolbar->addWidget(source);
  toolbar->addWidget(channel);
  toolbar->addStretch();
  localButton = button(tr("选择本地包…"), "localModpackUpdate");
  checkButton = button(tr("检查更新"), "checkUpdates");
  toolbar->addWidget(localButton);
  toolbar->addWidget(checkButton);
  layout->addLayout(toolbar);
  hint = new QLabel(this);
  hint->setTextFormat(Qt::PlainText);
  hint->setWordWrap(true);
  layout->addWidget(hint);
  optionalFiles = new QCheckBox(tr("包含清单中全部可选文件"), this);
  optionalFiles->setObjectName("updateIncludeOptional");
  layout->addWidget(optionalFiles);
  table = new QTreeWidget(this);
  table->setAccessibleName(tr("可用更新"));
  table->setObjectName("updateCandidates");
  table->setRootIsDecorated(false);
  table->setAlternatingRowColors(true);
  table->setHeaderLabels({tr("项目"), tr("当前版本"), tr("更新到")});
  table->header()->setSectionResizeMode(QHeaderView::Stretch);
  table->setSelectionMode(QAbstractItemView::SingleSelection);
  layout->addWidget(table, 3);
  auto *tools = new QHBoxLayout;
  all = button(tr("全选"), "selectAllUpdates");
  none = button(tr("清空"), "clearUpdates");
  previewButton = button(tr("预览变更"), "previewUpdates");
  tools->addWidget(all);
  tools->addWidget(none);
  tools->addStretch();
  tools->addWidget(previewButton);
  layout->addLayout(tools);
  changes = new QPlainTextEdit(this);
  changes->setPlaceholderText(tr("预览后，可在这里核对文件变更和依赖。"));
  changes->setObjectName("updateChanges");
  changes->setReadOnly(true);
  layout->addWidget(changes, 3);
  status = new QLabel(this);
  status->setObjectName("updateStatus");
  status->setWordWrap(true);
  status->setTextFormat(Qt::PlainText);
  layout->addWidget(status);
  auto *actions = new QHBoxLayout;
  closeButton = button(tr("关闭"), "closeUpdates");
  applyButton = button(tr("应用更新"), "applyUpdates");
  actions->addWidget(closeButton);
  migrate = button(tr("跨版本迁移…"), "migrateFromUpdates");
  actions->addWidget(migrate);
  connect(migrate, &QPushButton::clicked, this, [this] {
    if (!busy) emit migrationRequested();
  });
  actions->addStretch();
  actions->addWidget(applyButton);
  layout->addLayout(actions);

  const auto resetScope = [this] {
    const QSignalBlocker block(optionalFiles);
    optionalFiles->setChecked(false);
    reset();
  };
  connect(mode, &QComboBox::currentIndexChanged, this, resetScope);
  connect(source, &QComboBox::currentIndexChanged, this, resetScope);
  connect(optionalFiles, &QCheckBox::toggled, this, &ModUpdatesDialog::reset);
  connect(channel, &QComboBox::currentIndexChanged, this,
          &ModUpdatesDialog::reset);
  connect(checkButton, &QPushButton::clicked, this, &ModUpdatesDialog::check);
  connect(localButton, &QPushButton::clicked, this,
          &ModUpdatesDialog::localPack);
  connect(closeButton, &QPushButton::clicked, this, &ModUpdatesDialog::reject);
  connect(table, &QTreeWidget::itemChanged, this,
          &ModUpdatesDialog::invalidate);
  for (auto *control : {all, none})
    connect(control, &QPushButton::clicked, this, [this, control] {
      const QSignalBlocker block(table);
      for (int i = 0; i < table->topLevelItemCount(); ++i) {
        auto *item = table->topLevelItem(i);
        if (item->flags().testFlag(Qt::ItemIsUserCheckable))
          item->setCheckState(0, control == all ? Qt::Checked : Qt::Unchecked);
      }
      invalidate();
    });
  connect(previewButton, &QPushButton::clicked, this,
          &ModUpdatesDialog::buildPreview);
  connect(applyButton, &QPushButton::clicked, this, [this] {
    if (busy || plans.isEmpty() || !std::ranges::all_of(plans, &SourcePlan::executable))
      return;
    applying = true;
    messages.clear();
    setBusy(true);
    applyNext();
  });
  // 先让用户选择范围与渠道。仅做本地关联或撤销时不查询在线服务。
  if (!this->current.versionAsInstance &&
      (this->current.loader.isEmpty() ||
       (this->selection.isEmpty() &&
        QFileInfo::exists(
            this->current.instance.filePath("zml/modpack.json")))))
    mode->setCurrentIndex(Pack);
  else
    reset();
}

ModUpdatesDialog::~ModUpdatesDialog() {
  if (cancelled)
    cancelled->store(true);
}
void ModUpdatesDialog::reject() {
  if (busy) {
    cancelled->store(true);
    if (applying) {
      status->setText(tr("已请求取消。正在等待当前文件校验或实例发布结束…"));
      return;
    }
  }
  QDialog::reject();
}

void ModUpdatesDialog::enableMigration() {
  migrationEnabled = true;
  migrate->setVisible(mode->currentIndex() == Pack);
}

bool ModUpdatesDialog::isCurse() const {
  return (mode->currentIndex() == Mods || mode->currentIndex() == Pack) &&
         source->currentData() == "curseforge";
}

bool ModUpdatesDialog::ensureSource() {
  if (!isCurse() || CurseForgeSource::available()) return true;
  configureCurseForge(this);
  if (CurseForgeSource::available()) return true;
  status->setText(tr("未配置 CurseForge，未发送请求。"));
  return false;
}

void ModUpdatesDialog::reset() {
  if (busy) return;
  catalog.reset();
  plans.clear();
  rows.clear();
  table->clear();
  changes->clear();
  messages.clear();
  status->clear();
  const int action = mode->currentIndex();
  recorded = QFileInfo::exists(current.instance.filePath("zml/modpack.json"));
  const bool localOnly = action == Pack && isCurse();
  source->setVisible(action == Mods || action == Pack);
  optionalFiles->setVisible(localOnly && !current.versionAsInstance);
  channel->setVisible(action != Undo && !localOnly);
  checkButton->setVisible(!localOnly);
  migrate->setVisible(action == Pack && migrationEnabled);
  localButton->setVisible(action == Pack && !current.versionAsInstance);
  localButton->setText(recorded ? tr("选择新版文件…") : tr("关联原整合包…"));
  checkButton->setText(action == Undo ? tr("预览撤销") : tr("检查更新"));
  applyButton->setText(action == Undo ? tr("确认撤销") : tr("应用更新"));
  for (QWidget *w : QList<QWidget *>{table, all, none, previewButton})
    w->setVisible(action != Undo && !localOnly);
  if (action == Mods)
    hint->setText(tr("检查时向 %1 查询有来源记录的已启用模组及其依赖。"
                     "未记录来源和已禁用的模组不会自动更新。").arg(source->currentText()));
  else if (localOnly)
    hint->setText(current.versionAsInstance
        ? tr("原位更新要求独立实例。可使用跨版本迁移创建副本。")
        : tr("选择可信的 CurseForge ZIP 或 manifest.json。按项目和文件编号核对分发权限。"
             "更换游戏或加载器版本请使用跨版本迁移。"));
  else if (action == Undo)
    hint->setText(
        tr("只撤销当前实例的上一次更新。先核对文件和版本，不访问网络。"));
  else {
    const auto scope =
        action == Packs ? tr("此目录内各独立实例") : tr("当前实例");
    hint->setText(
        tr("点击检查更新会向已启用的 Modrinth 源发送%1的原始整合包 "
           "SHA-512。预览需要下载新版 .mrpack。每个实例分别发布和撤销。")
            .arg(scope));
    if (action == Pack && !recorded)
      changes->setPlainText(
          tr("未找到来源记录。可选择当前版本的原始 .mrpack，核对文件后关联。"));
  }
  setBusy(false);
  if (action == Undo)
    check();
  else
    status->setText(localOnly ? tr("选择本地清单后预览变更。")
                              : tr("选择范围和渠道后点击「检查更新」。"));
}

void ModUpdatesDialog::setBusy(bool value) {
  busy = value;
  if (busy)
    cancelled = std::make_shared<std::atomic_bool>(false);
  mode->setEnabled(!busy);
  source->setEnabled(!busy);
  migrate->setEnabled(!busy);
  optionalFiles->setEnabled(!busy);
  channel->setEnabled(!busy);
  table->setEnabled(!busy);
  checkButton->setEnabled(!busy);
  localButton->setEnabled(!busy);
  closeButton->setText(busy ? tr("取消") : tr("关闭"));
  refreshSelection();
  applyButton->setEnabled(!busy && !plans.isEmpty() &&
                          std::ranges::all_of(plans, &SourcePlan::executable));
}

void ModUpdatesDialog::refreshSelection() {
  const bool choices = std::ranges::any_of(
      rows, [](const Row &row) { return !row.candidate.upgrades.isEmpty(); });
  all->setEnabled(!busy && choices);
  none->setEnabled(!busy && choices);
  bool checked = false;
  for (int i = 0; i < table->topLevelItemCount(); ++i)
    if (table->topLevelItem(i)->checkState(0) == Qt::Checked) {
      checked = true;
      break;
    }
  const bool dependencies = catalog && !catalog->projects.isEmpty() && !checked;
  previewButton->setText(dependencies ? tr("检查依赖") : tr("预览变更"));
  if (mode->currentIndex() == Mods)
    applyButton->setText(dependencies ? tr("补装必需前置") : tr("应用更新"));
  previewButton->setEnabled(!busy && (checked || dependencies) &&
                            (!catalog || catalog->errors.isEmpty()));
}

void ModUpdatesDialog::invalidate() {
  plans.clear();
  applyButton->setEnabled(false);
  if (busy)
    return;
  refreshSelection();
  changes->setPlainText(messages.join('\n'));
  status->setText(tr("选择已改变，请重新预览。"));
}

void ModUpdatesDialog::check() {
  if (busy || (isCurse() && mode->currentIndex() == Pack) || !ensureSource())
    return;
  catalog.reset();
  plans.clear();
  messages.clear();
  rows.clear();
  table->clear();
  changes->clear();
  setBusy(true);
  const auto action = mode->currentIndex();
  const auto scope = static_cast<ModRelease::Channel>(channel->currentIndex());
  if (action == Undo) {
    status->setText(tr("正在核对上次更新…"));
    (void)QtConcurrent::run(planUndo, current).then(this, [this](Plan value) {
      plans.append(value);
      displayPlans();
    });
    return;
  }
  const bool curse = isCurse();
  status->setText(tr("正在检查 %1 发布版本…").arg(curse ? "CurseForge" : "Modrinth"));
  if (action == Mods) {
    (void)QtConcurrent::run([t = current, scope, flag = cancelled, curse] {
      return checkSourceMods(t, curse ? curseForge(flag) : modrinth(flag), scope);
    }).then(this, [this](Catalog value) {
      catalog = std::move(value);
      QList<Row> result;
      for (const auto &item : std::as_const(catalog->projects)) {
        current.index.rememberRelease(item.project, item.current);
        result.append({current, item});
      }
      showRows(std::move(result), catalog->errors + catalog->notes);
    });
    return;
  }
  (void)QtConcurrent::run([targets =
                               action == Packs ? packs : QList<Target>{current},
                           scope, flag = cancelled] {
    auto source = modrinth(flag);
    QList<Row> result;
    QStringList errors;
    for (const auto &t : targets) {
      if (flag->load())
        break;
      auto item = checkPack(t, source, scope);
      if (!item)
        errors << t.instance.dirName() + " · " + item.error();
      else
        result.append({t, *item});
    }
    return std::make_pair(result, errors);
  }).then(this, [this](std::pair<QList<Row>, QStringList> result) {
    showRows(std::move(result.first), std::move(result.second));
  });
}

void ModUpdatesDialog::showRows(QList<Row> result, QStringList notes) {
  const QSignalBlocker block(table);
  rows = std::move(result);
  messages = std::move(notes);
  int count = 0;
  for (const auto &row : std::as_const(rows)) {
    const auto &item = row.candidate;
    const auto text = catalog
                          ? item.title
                          : row.target.instance.dirName() + " · " + item.title;
    auto *entry = new QTreeWidgetItem(
        table, {text, versionLabel(item.current), tr("无可用更新")});
    entry->setToolTip(
        0, (item.project.projectId + "\n" + item.fileName).toHtmlEscaped());
    if (item.upgrades.isEmpty()) {
      entry->setFlags(entry->flags() & ~Qt::ItemIsUserCheckable);
      continue;
    }
    ++count;
    entry->setCheckState(0, !catalog || selection.isEmpty() ||
                                    selection.contains(item.fileName)
                                ? Qt::Checked
                                : Qt::Unchecked);
    auto *versions = new QComboBox(table);
    versions->setObjectName("updateVersion");
    for (const auto &version : item.upgrades)
      versions->addItem(versionLabel(version), version.releaseId);
    table->setItemWidget(entry, 2, versions);
    connect(versions, &QComboBox::currentIndexChanged, this,
            &ModUpdatesDialog::invalidate);
  }
  changes->setPlainText(messages.join('\n'));
  status->setText(tr("已检查 %1 项，%2 项有更新。%3")
                      .arg(rows.size())
                      .arg(count)
                      .arg(catalog && !catalog->errors.isEmpty()
                               ? tr("存在未能核对的项目，请查看详情。")
                           : count ? tr("勾选后预览变更。")
                           : catalog && !rows.isEmpty()
                               ? tr("可以单独检查已安装版本的依赖。")
                               : QString{}));
  setBusy(false);
}

void ModUpdatesDialog::localPack() {
  if (busy || mode->currentIndex() != Pack || current.versionAsInstance) return;
  const bool curse = isCurse();
  const auto path = QFileDialog::getOpenFileName(
      this, localButton->text(), {}, curse ? tr("CurseForge 整合包 (*.zip *.json)")
                                          : tr("Modrinth 整合包 (*.mrpack *.zip)"));
  if (path.isEmpty() || !ensureSource())
    return;
  rows.clear();
  table->clear();
  plans.clear();
  setBusy(true);
  status->setText(tr("正在核对整合包与本地文件…"));
  const auto optional = optionalFiles->isChecked() ? OptionalFiles::IncludeAll
                                                   : OptionalFiles::KeepInstalled;
  (void)QtConcurrent::run([t = current, path, associate = !recorded, curse,
                           optional, flag = cancelled]() -> SourcePlan {
    if (!curse) return planPack(t, path, associate);
    return associate ? associateCurseForgePack(t, path, optional, flag)
                     : planCurseForgePack(t, path, optional, flag);
  }).then(this, [this](SourcePlan value) {
    plans.append(value);
    applyButton->setText(recorded ? tr("应用更新") : tr("确认关联"));
    displayPlans();
  });
}

void ModUpdatesDialog::buildPreview() {
  if (busy || !ensureSource()) return;
  selected.clear();
  plans.clear();
  QMap<QString, QString> pick;
  for (int i = 0; i < table->topLevelItemCount(); ++i) {
    auto *item = table->topLevelItem(i);
    auto *combo = qobject_cast<QComboBox *>(table->itemWidget(item, 2));
    if (!combo || item->checkState(0) != Qt::Checked)
      continue;
    selected.append({i, combo->currentIndex()});
    pick.insert(rows.at(i).candidate.fileName, combo->currentData().toString());
  }
  if (!catalog && selected.isEmpty()) {
    status->setText(tr("请先勾选需要更新的整合包。"));
    return;
  }
  setBusy(true);
  changes->clear();
  if (catalog) {
    status->setText(tr("正在检查所选版本与所有保留模组的依赖…"));
    (void)QtConcurrent::run([value = *catalog, pick, flag = cancelled, curse = isCurse()] {
      return planSourceMods(value, pick, curse ? curseForge(flag) : modrinth(flag));
    }).then(this, [this](SourcePlan value) {
      plans.append(value);
      displayPlans();
    });
  } else
    nextPack();
}

TaskAdded ModUpdatesDialog::onTask() {
  return [self = QPointer<ModUpdatesDialog>(this)](DownloadTaskPtr task) {
    if (self)
      emit self->taskAdded(task);
  };
}
void ModUpdatesDialog::nextPack() {
  if (selected.isEmpty()) {
    displayPlans();
    return;
  }
  auto [row, version] = selected.takeFirst();
  const auto &item = rows.at(row);
  status->setText(
      tr("正在获取和核对整合包 · %1").arg(item.target.instance.dirName()));
  previewRemotePack(
      downloads, item.target, item.candidate.upgrades.at(version),
      item.candidate.archiveSha512, onTask(),
      [self = QPointer<ModUpdatesDialog>(this)](Plan plan) {
        if (!self || self->cancelled->load())
          return;
        self->plans.append(plan);
        self->nextPack();
      },
      cancelled);
}
void ModUpdatesDialog::displayPlans() {
  QStringList sections;
  for (const auto &plan : std::as_const(plans))
    sections.append(plan.preview());
  changes->setPlainText(sections.join("\n\n"));
  setBusy(false);
  if (applyButton->isEnabled())
    status->setText(
        mode->currentIndex() == Undo
            ? tr("确认后恢复原文件。")
            : tr("仅应用可信来源。确认后会替换上次撤销记录，建议先备份存档。"));
  else
    status->setText(tr("没有可执行的变更，或预览中存在冲突。"));
}

void ModUpdatesDialog::applyNext() {
  if (plans.isEmpty() || cancelled->load()) {
    if (!plans.isEmpty())
      messages << tr("其余实例未执行。");
    plans.clear();
    rows.clear();
    table->clear();
    catalog.reset();
    applying = false;
    recorded = QFileInfo::exists(current.instance.filePath("zml/modpack.json"));
    localButton->setText(recorded ? tr("选择新版文件…") : tr("关联原整合包…"));
    applyButton->setText(mode->currentIndex() == Undo ? tr("确认撤销")
                                                      : tr("应用更新"));
    changes->setPlainText(messages.join('\n'));
    status->setText(messages.isEmpty() ? tr("已取消。") : messages.last());
    setBusy(false);
    return;
  }
  auto plan = plans.takeFirst();
  const auto instance = plan.instance();
  status->setText(tr("正在校验并应用变更 · %1").arg(instance.dirName()));
  plan.apply(
      downloads, onTask(),
      [self = QPointer<ModUpdatesDialog>(this), instance](Result<void> result) {
        if (!self)
          return;
        if (result) {
          self->messages << instance.dirName() + tr(" · 已完成。");
          emit self->updated(instance.absolutePath());
        } else
          self->messages << instance.dirName() + tr(" · 未完成 · ") +
                                result.error();
        if (self) self->applyNext();
      },
      cancelled, beforeWrite);
}
