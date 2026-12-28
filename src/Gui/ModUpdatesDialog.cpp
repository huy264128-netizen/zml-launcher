#include "Gui/ModUpdatesDialog.hpp"
#include "../Download/InstanceTaskObserver_p.hpp"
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
#include <QTextDocument>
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
  channel->addItems({tr("仅稳定版"), tr("稳定版和 Beta 版"), tr("稳定版、Beta 版和 Alpha 版")});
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
  toolbar->addWidget(checkButton);
  layout->addLayout(toolbar);
  hint = new QLabel(this);
  hint->setTextFormat(Qt::PlainText);
  hint->setWordWrap(true);
  layout->addWidget(hint);
  optionalFiles = new QCheckBox(tr("一并安装清单中的所有可选文件"), this);
  optionalFiles->setObjectName("updateIncludeOptional");
  layout->addWidget(optionalFiles);
  table = new QTreeWidget(this);
  table->setAccessibleName(tr("可用更新"));
  table->setObjectName("updateCandidates");
  table->setRootIsDecorated(false);
  table->setAlternatingRowColors(true);
  table->setHeaderLabels({tr("项目"), tr("当前版本"), tr("更新到")});
  table->header()->setSectionResizeMode(QHeaderView::Stretch);
  table->header()->setSectionResizeMode(1, QHeaderView::Interactive);
  table->setColumnWidth(1, table->header()->sectionSizeHint(1) +
                              2 * table->fontMetrics().height());
  table->setSelectionMode(QAbstractItemView::SingleSelection);
  layout->addWidget(table, 3);
  auto *tools = new QHBoxLayout;
  all = button(tr("全选"), "selectAllUpdates");
  none = button(tr("取消全选"), "clearUpdates");
  previewButton = button(tr("预览变更"), "previewUpdates");
  tools->addWidget(all);
  tools->addWidget(none);
  tools->addStretch();
  tools->addWidget(localButton);
  tools->addWidget(previewButton);
  layout->addLayout(tools);
  changes = new QPlainTextEdit(this);
  changes->setPlaceholderText(tr("选择更新并点击「预览变更」，在这里核对将新增、替换或移除的文件。"));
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
      status->setText(tr("正在取消，请等待文件检查或保存完成…"));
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
  status->setText(tr("尚未设置 CurseForge API 密钥，本次未连接 CurseForge。"));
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
  localButton->setText(recorded ? tr("选择新版整合包…") : tr("关联原整合包…"));
  checkButton->setText(action == Undo ? tr("预览撤销") : tr("检查更新"));
  applyButton->setText(action == Undo ? tr("确认撤销") : tr("应用更新"));
  for (QWidget *w : QList<QWidget *>{table, all, none, previewButton})
    w->setVisible(action != Undo && !localOnly);
  if (action == Mods)
    hint->setText(tr("仅检查已启用且来源为 %1 的模组和前置。").arg(source->currentText()));
  else if (localOnly)
    hint->setText(current.versionAsInstance
        ? tr("版本绑定实例无法直接更新整合包。可在「跨版本迁移」中创建独立副本。")
        : tr("请选择可信的 CurseForge ZIP 或 manifest.json 文件。"
             "启动器会向 CurseForge 核对文件分发权限。如需更换游戏或加载器版本，"
             "请使用「跨版本迁移」。"));
  else if (action == Undo)
    hint->setText(
        tr("仅撤销当前实例的上一次更新。请核对下方将还原的文件，撤销后无法重做。"));
  else {
    const auto scope =
        action == Packs ? tr("此游戏目录下各独立实例") : tr("当前实例");
    hint->setText(
        tr("检查更新时，会将%1所用整合包的 SHA-512 校验值发送给 Modrinth。预览时会下载新版 .mrpack 文件。")
            .arg(scope));
    if (action == Pack && !recorded)
      changes->setPlainText(
          tr("未找到整合包来源。请点击「关联原整合包」，选择当前版本的原始 .mrpack 文件并核对。"));
  }
  setBusy(false);
  if (action == Undo)
    check();
  else
    status->setText(localOnly ? tr("选择本地整合包或清单文件，预览将要变动的文件。")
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
  status->setText(tr("选择已更改，请重新预览变更。"));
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
  status->setText(tr("正在向 %1 查询可用版本…").arg(curse ? "CurseForge" : "Modrinth"));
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
    entry->setToolTip(0, Qt::convertFromPlainText(
        text + '\n' + item.project.projectId + '\n' + item.fileName));
    entry->setToolTip(1, Qt::convertFromPlainText(entry->text(1)));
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
    versions->setAccessibleName(tr("更新到") + " · " + text);
    if (catalog)
      versions->addItem(tr("自动（优先最新兼容版）"), QString{});
    for (const auto &version : item.upgrades)
      versions->addItem(versionLabel(version), version.releaseId);
    const auto updateTip = [versions] {
      versions->setToolTip(Qt::convertFromPlainText(versions->currentText()));
    };
    connect(versions, &QComboBox::currentTextChanged, versions, updateTip);
    updateTip();
    table->setItemWidget(entry, 2, versions);
    // 树项的上下留白会挤占内嵌下拉框的文字区域。
    const auto cell = table->indexFromItem(entry, 2);
    const int padding = table->sizeHintForIndex(cell).height() -
                        table->fontMetrics().height();
    entry->setSizeHint(2, {0, versions->sizeHint().height() + std::max(0, padding)});
    connect(versions, &QComboBox::currentIndexChanged, this,
            &ModUpdatesDialog::invalidate);
  }
  changes->setPlainText(messages.join('\n'));
  status->setText(tr("已检查 %1 项，%2 项有更新。%3")
                      .arg(rows.size())
                      .arg(count)
                      .arg(catalog && !catalog->errors.isEmpty()
                               ? tr("部分项目无法核实，请查看上方详情。")
                           : count ? tr("请勾选要更新的项目，再点击「预览变更」。")
                           : catalog && !rows.isEmpty()
                               ? tr("不勾选更新时，可点击「检查依赖」查找已安装版本缺少的前置。")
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
    status->setText(tr("正在检查新版模组和保留的模组所需的前置…"));
    catalog->target.allowMetadataRanges = downloads.supportsMetadataRanges();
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
      item.candidate.archiveSha512,
      zml::downloads::forInstance(downloads, item.target.instance, onTask()),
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
            ? tr("确认撤销后会还原列出的文件，无法重做本次更新。")
            : tr("请先备份存档，并确认文件来源可信。应用后只能撤销本次更新。"));
  else
    status->setText(tr("无需更改文件，或存在尚未解决的冲突。请查看上方预览。"));
}

void ModUpdatesDialog::applyNext() {
  if (plans.isEmpty() || cancelled->load()) {
    if (!plans.isEmpty())
      messages << tr("其余实例未作更改。");
    plans.clear();
    rows.clear();
    table->clear();
    catalog.reset();
    applying = false;
    recorded = QFileInfo::exists(current.instance.filePath("zml/modpack.json"));
    localButton->setText(recorded ? tr("选择新版整合包…") : tr("关联原整合包…"));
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
      downloads, zml::downloads::forInstance(downloads, instance, onTask()),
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
