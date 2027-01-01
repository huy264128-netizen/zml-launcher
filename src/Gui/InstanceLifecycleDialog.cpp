#include "Gui/InstanceLifecycleDialog.hpp"
#include "Gui/PackExportDialog.hpp"
#include "GameInstance/LoaderDisplayName.hpp"
#include <QComboBox>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QGridLayout>
#include <QGroupBox>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QListView>
#include <QLocale>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QStringListModel>
#include <QTabWidget>
#include <QTextDocument>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>
#include <QtConcurrentRun>

namespace lc = zml::lifecycle;
namespace {
QLabel *label(const QString &text) {
  auto *widget = new QLabel(text);
  widget->setTextFormat(Qt::PlainText);
  widget->setWordWrap(true);
  return widget;
}

QString requestName(QWidget *parent, const QString &title, const QString &prompt, const QString &initial) {
  QInputDialog dialog(parent);
  dialog.setWindowTitle(title);
  dialog.setLabelText(prompt);
  dialog.setTextValue(initial);
  dialog.setOkButtonText(QObject::tr("确定"));
  dialog.setCancelButtonText(QObject::tr("取消"));
  return dialog.exec() == QDialog::Accepted ? dialog.textValue().trimmed() : QString{};
}

QString humanSize(qint64 bytes) {
  const QLocale locale;
  return bytes < 1024 ? locale.toString(bytes) + QStringLiteral(" B") : locale.formattedDataSize(bytes);
}

QTreeWidget *table(const char *id, const QStringList &columns, int stretch) {
  auto *list = new QTreeWidget;
  list->setObjectName(id);
  list->setRootIsDecorated(false);
  list->setUniformRowHeights(true);
  list->setAlternatingRowColors(true);
  list->setHeaderLabels(columns);
  list->header()->setStretchLastSection(false);
  list->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
  list->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
  list->header()->setSectionResizeMode(stretch, QHeaderView::Stretch);
  return list;
}
} // namespace

InstanceLifecycleDialog::InstanceLifecycleDialog(QDir directory, std::optional<QDir> selected,
                                                 QWidget *parent)
    : QDialog(parent), root(std::move(directory)), game(selected.value_or(QDir{})) {
  setObjectName("instanceLifecycleDialog");
  setWindowTitle(tr("复制、备份与存档"));
  resize(730, 525);
  auto *layout = new QVBoxLayout(this);
  auto *heading = label({});
  auto font = heading->font();
  font.setBold(true);
  font.setPointSize(font.pointSize() + 2);
  heading->setFont(font);
  const auto target = selected ? game.dirName() : QDir::toNativeSeparators(root.absolutePath());
  const auto title = selected ? tr("当前实例 · %1") : tr("导入到 %1");
  const auto metrics = heading->fontMetrics();
  heading->setText(title.arg(metrics.elidedText(target, Qt::ElideMiddle, 20 * metrics.averageCharWidth())));
  heading->setToolTip(Qt::convertFromPlainText(title.arg(target)));
  heading->setAccessibleName(title.arg(target));
  layout->addWidget(heading);
  tabs = new QTabWidget;
  tabs->setObjectName("lifecycleTabs");
  layout->addWidget(tabs, 1);
  auto button = [this](const QString &text, const char *name, auto action) {
    auto *item = new QPushButton(text);
    item->setObjectName(name);
    item->setAutoDefault(false);
    connect(item, &QPushButton::clicked, this, action);
    return item;
  };

  auto *actions = new QWidget;
  auto *stack = new QVBoxLayout(actions);
  stack->setContentsMargins(6, 2, 6, 2);
  auto *source = new QGroupBox(tr("当前实例"));
  // 内嵌在管理页时宽度较小，长按钮或说明可以独占一行。
  auto form = [](QWidget *parent) {
    auto *rows = new QFormLayout(parent);
    rows->setRowWrapPolicy(QFormLayout::WrapLongRows);
    rows->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    return rows;
  };
  auto *current = form(source);
  auto *copy = button(tr("复制实例…"), "lifecycleCopy", [this] {
    const auto name = requestName(this, tr("复制实例"), tr("新的独立实例名称"), tr("%1 副本").arg(game.dirName()));
    if (!name.isEmpty())
      preview([game = game, name] { return lc::previewCopy(game, name); });
  });
  const auto snapshotButton = [&](const char *name) {
    auto *item = button(tr("创建实例快照…"), name, [this] { snapshot(); });
    item->setToolTip(tr("保存当前实例的配置、模组、存档和截图。快照与实例存放在同一游戏目录。"));
    return item;
  };
  current->addRow(copy, snapshotButton("lifecycleSnapshot"));
  auto *restore = button(tr("恢复完整备份…"), "lifecycleRestore", [this] {
    const auto path = QFileDialog::getOpenFileName(this, tr("选择同名实例的完整备份"), {}, tr("ZML 备份 (*.zip)"));
    if (!path.isEmpty())
      preview([game = game, path] { return lc::previewRestore(game, path); });
  });
  current->addRow(restore, button(tr("保存完整备份…"), "lifecycleBackup", [this] { saveZip(lc::ArchiveKind::Backup); }));
  current->addRow(label(tr("将存档、截图、模组、资源包和游戏配置保存为 ZIP 文件。")));
  const auto action = [current](QPushButton *button, const QString &description) {
    auto *text = label(description);
    text->setMinimumWidth(180);
    current->addRow(button, text);
  };
  action(button(tr("导出 ZML 便携包…"), "lifecycleExport", [this] { saveZip(lc::ArchiveKind::Export); }),
         tr("不含存档、截图和本机游戏选项。分享前请检查隐私信息和分发许可。"));
  action(button(tr("导出 Prism ZIP…"), "lifecycleExportPrism", [this] { saveZip(lc::ArchiveKind::Prism); }),
         tr("不含存档、截图和本机选项。已禁用的内容中只保留模组。"));
  action(button(tr("创建配置修订版…"), "lifecycleCaptureVersion", [this] { snapshot({}, true); }),
         tr("记录版本、运行参数、模组和配置。回滚配置时保留当前存档和截图。"));
  action(button(tr("导出 Modrinth 整合包…"), "lifecycleExportMrpack", [this] {
    if (findChild<PackExportDialog *>()) return;
    auto *dialog = new PackExportDialog(game, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->open();
  }), tr("核对文件来源，选择要分享的配置，并预览 .mrpack 文件清单。"));
  stack->addWidget(source);
  if (!selected) {
    source->setEnabled(false);
    source->hide();
  }
  auto *imports = new QGroupBox(tr("导入为新实例"));
  auto *choices = form(imports);
  auto *openZip = button(tr("导入实例 ZIP…"), "lifecycleImport", [this] { importInstance(false); });
  choices->addRow(openZip, button(tr("迁移 Prism / MultiMC 目录…"), "lifecycleMigrate", [this] { importInstance(true); }));
  choices->addRow(label(tr("从文件夹迁移时，请选择含 mmc-pack.json 的实例目录。")));
  stack->addWidget(imports);
  stack->addWidget(label(
      selected ? tr("支持 ZML、Prism 和 MultiMC。不会导入账号、Java 路径、JVM 参数和自定义客户端。")
               : tr("这里可以导入新实例。要管理现有实例，请先在首页双击选择该实例。")));
  stack->addStretch();
  // 复制与导入的表单较长，让它单独滚动，保持子标签和底部状态可见。
  auto *actionScroll = new QScrollArea;
  actionScroll->setFrameShape(QFrame::NoFrame);
  actionScroll->setWidgetResizable(true);
  actionScroll->setWidget(actions);
  tabs->addTab(actionScroll, tr("复制与迁移"));

  auto *historyPage = new QWidget;
  auto *historyLayout = new QVBoxLayout(historyPage);
  history = table("lifecycleHistory", {tr("创建时间"), tr("范围"), tr("说明"), tr("文件数"), tr("大小")}, 2);
  // 世界名称没有长度固定的显示宽度，不能把说明和文件信息推到表格末端。
  history->header()->setMaximumSectionSize(260);
  auto *historyActions = new QHBoxLayout;
  historyActions->addWidget(snapshotButton("lifecycleNewFull"));
  historyActions->addWidget(button(tr("刷新"), "lifecycleRefreshSnapshots", [this] { reloadSnapshots(); }));
  historyActions->addStretch();
  historyLayout->addLayout(historyActions);
  historyLayout->addWidget(history, 1);
  auto *historyRow = new QHBoxLayout;
  historyRow->addStretch();
  compareDisk = button(tr("与当前文件比较…"), "lifecycleCompareDisk", [this] { compare(false); });
  historyRow->addWidget(compareDisk);
  recover = button(tr("预览恢复快照…"), "lifecycleRollback", [this] { recoverSnapshot(); });
  historyRow->addWidget(recover);
  historyLayout->addLayout(historyRow);
  tabs->addTab(historyPage, tr("实例与世界快照"));
  tabs->setTabEnabled(1, selected.has_value());

  auto *saves = new QWidget;
  auto *worldLayout = new QVBoxLayout(saves);
  auto *importsRow = new QHBoxLayout;
  importsRow->addWidget(button(tr("导入世界 ZIP…"), "worldImportZip", [this] { importWorld(false); }));
  importsRow->addWidget(button(tr("导入存档文件夹…"), "worldImportDir", [this] { importWorld(true); }));
  importsRow->addStretch();
  importsRow->addWidget(button(tr("刷新"), "worldRefresh", [this] { reloadWorlds(); }));
  worldLayout->addLayout(importsRow);
  worlds = table("lifecycleWorlds", {tr("存档文件夹"), tr("上次保存"), tr("大小")}, 0);
  worldLayout->addWidget(worlds, 1);
  worldActions = new QWidget;
  auto *buttons = new QGridLayout(worldActions);
  buttons->setDefaultPositioning(2, Qt::Horizontal);
  buttons->setContentsMargins(0, 0, 0, 0);
  buttons->addWidget(button(tr("打开存档文件夹"), "worldOpen", [this] {
    const auto name = selectedWorld();
    const auto folder = QFileInfo(game.filePath("saves/" + name));
    if (name.isEmpty() || !folder.isDir() || folder.isSymLink() || folder.isJunction() ||
        folder.dir().canonicalPath() != game.canonicalPath() + "/saves" ||
        !QDesktopServices::openUrl(QUrl::fromLocalFile(folder.absoluteFilePath())))
      status->setText(tr("无法打开存档目录，请先刷新。"));
  }));
  buttons->addWidget(button(tr("复制…"), "worldCopy", [this] { importWorld(true, selectedWorld()); }));
  buttons->addWidget(button(tr("重命名文件夹…"), "worldRename", [this] {
    const auto world = selectedWorld();
    const auto name = requestName(this, tr("重命名文件夹"), tr("新文件夹名（游戏内世界名保持不变）"), world);
    if (name.isEmpty() || world == name)
      return;
    run(
        tr("正在重命名…"), [game = game, world, name] { return lc::renameWorld(game, world, name); },
        [this](const auto &) {
          status->setText(tr("已重命名存档文件夹。"));
          emit contentsChanged();
          reloadWorlds();
        });
  }));
  buttons->addWidget(button(tr("创建世界快照…"), "worldSnapshot", [this] { snapshot(selectedWorld()); }));
  buttons->addWidget(
      button(tr("导出 ZIP…"), "worldExport", [this] { saveZip(lc::ArchiveKind::Backup, selectedWorld()); }));
  buttons->addWidget(button(tr("移出存档…"), "worldArchive", [this] {
    const auto world = selectedWorld();
    QMessageBox box(
        QMessageBox::Question, tr("移出存档"),
        tr("先为「%1」创建世界快照，再将它移出游戏的存档列表。以后可在「实例与世界快照」中恢复。").arg(world),
        QMessageBox::Yes | QMessageBox::Cancel, this);
    box.setTextFormat(Qt::PlainText);
    box.button(QMessageBox::Yes)->setText(tr("创建快照并移出"));
    box.button(QMessageBox::Cancel)->setText(tr("取消"));
    box.setDefaultButton(QMessageBox::Cancel);
    if (box.exec() != QMessageBox::Yes)
      return;
    run(
        tr("正在创建世界快照并移出存档…"), [game = game, world] { return lc::archiveWorld(game, world); },
        [this](const auto &) {
          status->setText(tr("存档已移出，快照已保留。"));
          emit contentsChanged();
          reloadWorlds();
        });
  }));
  worldLayout->addWidget(worldActions);
  tabs->addTab(saves, tr("本地存档"));
  tabs->setTabEnabled(2, selected.has_value());

  auto *configPage = new QWidget;
  auto *configLayout = new QVBoxLayout(configPage);
  configLayout->addWidget(
      label(tr("选择要恢复的修订版，可先对比变化。回滚只还原版本、模组和配置，保留当前存档和截图。")));
  auto *configActions = new QHBoxLayout;
  configActions->addWidget(
      button(tr("创建修订版…"), "lifecycleNewVersion", [this] { snapshot({}, true); }));
  configActions->addWidget(button(tr("刷新"), "lifecycleRefreshVersions", [this] { reloadVersions(); }));
  configActions->addStretch();
  configLayout->addLayout(configActions);
  versions = table("lifecycleVersions",
                   {tr("修订版"), tr("保存时间"), tr("说明"), tr("来源"), tr("新增 / 修改 / 删除")}, 2);
  configLayout->addWidget(versions, 1);
  auto *versionRow = new QHBoxLayout;
  versionRow->addWidget(label(tr("对比目标")));
  compareTarget = new QComboBox;
  compareTarget->setObjectName("lifecycleCompareTarget");
  compareTarget->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
  compareTarget->setMinimumContentsLength(12);
  connect(compareTarget, &QComboBox::currentTextChanged, this, [this](const QString &text) {
    compareTarget->setToolTip(text.isEmpty() ? QString{} : Qt::convertFromPlainText(text));
  });
  versionRow->addWidget(compareTarget, 1);
  configLayout->addLayout(versionRow);
  auto *versionActions = new QHBoxLayout;
  versionActions->addStretch();
  compareVersion = button(tr("查看差异…"), "lifecycleCompareVersion", [this] { compare(true); });
  versionActions->addWidget(compareVersion);
  recoverVersion = button(tr("预览回滚配置…"), "lifecycleRollbackVersion", [this] { recoverSnapshot(true); });
  versionActions->addWidget(recoverVersion);
  configLayout->addLayout(versionActions);
  tabs->addTab(configPage, tr("配置时间线"));
  tabs->setTabEnabled(3, selected.has_value());

  status = label(tr("请先关闭正在使用这些文件的游戏或其他启动器。"));
  status->setObjectName("lifecycleStatus");
  status->setTextInteractionFlags(Qt::TextSelectableByMouse);
  layout->addWidget(status);
  auto *bottom = new QHBoxLayout;
  progress = new QProgressBar;
  progress->setRange(0, 0);
  progress->hide();
  bottom->addWidget(progress, 1);
  bottom->addStretch();
  closeButton = button(tr("关闭"), "lifecycleClose", [this] { reject(); });
  bottom->addWidget(closeButton);
  layout->addLayout(bottom);
  connect(history, &QTreeWidget::itemSelectionChanged, this, &InstanceLifecycleDialog::updateActions);
  connect(versions, &QTreeWidget::itemSelectionChanged, this, &InstanceLifecycleDialog::updateActions);
  connect(compareTarget, &QComboBox::currentIndexChanged, this, &InstanceLifecycleDialog::updateActions);
  connect(worlds, &QTreeWidget::itemSelectionChanged, this, &InstanceLifecycleDialog::updateActions);
  connect(tabs, &QTabWidget::currentChanged, this, &InstanceLifecycleDialog::refreshCurrentTab);
  updateActions();
}

void InstanceLifecycleDialog::refreshCurrentTab() {
  if (busy) return;
  switch (tabs->currentIndex()) {
  case 1: reloadSnapshots(); break;
  case 2: reloadWorlds(); break;
  case 3: reloadVersions(); break;
  }
}

int InstanceLifecycleDialog::heightForWidth(int width) const {
  return isWindow() ? QDialog::heightForWidth(width) : layout()->totalMinimumHeightForWidth(width);
}

void InstanceLifecycleDialog::embedIn(QScrollArea *page) {
  setWindowFlags(Qt::Widget);
  closeButton->hide();
  layout()->setContentsMargins(6, 6, 6, 6);
  page->setWidget(this);
}

void InstanceLifecycleDialog::showSnapshots() {
  if (!busy && tabs->isTabEnabled(1))
    tabs->setCurrentIndex(1);
}

template <class Work, class Done>
void InstanceLifecycleDialog::run(const QString &message, Work work, Done done) {
  if (busy)
    return;
  status->setText(message);
  setBusy(true);
  using Result = std::invoke_result_t<Work>;
  auto *watcher = new QFutureWatcher<Result>(this);
  connect(watcher, &QFutureWatcher<Result>::finished, this, [this, watcher, done = std::move(done)] {
    const auto outcome = watcher->result();
    watcher->deleteLater();
    setBusy(false);
    if (!outcome)
      status->setText(outcome.error());
    else {
      status->clear();
      done(outcome);
    }
  });
  watcher->setFuture(QtConcurrent::run(std::move(work)));
}

void InstanceLifecycleDialog::reject() {
  if (!busy && isWindow())
    QDialog::reject();
}

void InstanceLifecycleDialog::setBusy(bool value) {
  busy = value;
  tabs->setEnabled(!value);
  closeButton->setEnabled(!value);
  progress->setVisible(value);
  emit busyChanged(value);
}

void InstanceLifecycleDialog::updateActions() {
  worldActions->setEnabled(!worlds->selectedItems().isEmpty());
  recover->setEnabled(!history->selectedItems().isEmpty());
  compareDisk->setEnabled(recover->isEnabled());
  const auto selected = versions->selectedItems();
  recoverVersion->setEnabled(!selected.isEmpty());
  compareVersion->setEnabled(!selected.isEmpty() &&
                             selected.front()->data(0, Qt::UserRole) != compareTarget->currentData());
}

QString InstanceLifecycleDialog::selectedWorld() const {
  const auto rows = worlds->selectedItems();
  return rows.isEmpty() ? QString{} : rows.front()->text(0);
}

void InstanceLifecycleDialog::reloadSnapshots() {
  history->clear();
  updateActions();
  run(
      tr("正在读取快照清单…"), [game = game] { return lc::snapshots(game); },
      [this](const auto &items) {
        QTreeWidgetItem *first = nullptr;
        qsizetype unavailable = 0;
        for (const auto &item : *items) {
          if (!item.error.isEmpty()) {
            auto *invalid = new QTreeWidgetItem(history, {tr("不可用"), tr("校验失败"), item.error});
            invalid->setDisabled(true);
            invalid->setToolTip(0, Qt::convertFromPlainText(QDir::toNativeSeparators(item.path)));
            invalid->setToolTip(2, Qt::convertFromPlainText(item.error));
            ++unavailable;
            continue;
          }
          auto *row = new QTreeWidgetItem(
              history, {item.created.toLocalTime().toString("yyyy-MM-dd HH:mm:ss"),
                        item.world.isEmpty() ? tr("实例快照") : tr("世界快照 · %1").arg(item.world), item.label,
                        QString::number(item.files), humanSize(item.bytes)});
          row->setData(0, Qt::UserRole, item.path);
          row->setData(1, Qt::UserRole, item.world);
          row->setToolTip(0, Qt::convertFromPlainText(QDir::toNativeSeparators(item.path)));
          if (!item.world.isEmpty()) row->setToolTip(1, Qt::convertFromPlainText(row->text(1)));
          if (!item.label.isEmpty()) row->setToolTip(2, Qt::convertFromPlainText(item.label));
          if (!first)
            first = row;
        }
        if (first)
          history->setCurrentItem(first);
        if (unavailable) {
          status->setText((first ? tr("无法读取 %1 个快照，其他快照仍可预览。")
                                 : tr("无法读取 %1 个快照，请检查快照目录。")).arg(unavailable));
        } else {
          status->setText(items->isEmpty()
                              ? tr("暂无快照。可在这里创建实例快照，或在「本地存档」为单个世界创建快照。")
                              : tr("共 %1 个快照").arg(items->size()));
        }
      });
}

void InstanceLifecycleDialog::reloadVersions() {
  versions->clear();
  compareTarget->clear();
  compareTarget->addItem(tr("当前配置"));
  updateActions();
  run(
      tr("正在读取配置修订版…"), [game = game] { return lc::configurationVersions(game); },
      [this](const auto &items) {
        const QStringList sources{tr("手动"), tr("恢复前"), tr("更新"), tr("同步")};
        QTreeWidgetItem *first = nullptr;
        qsizetype unavailable = 0;
        for (const auto &item : *items) {
          const auto name = "V" + QString::number(item.sequence);
          const auto counts =
              tr("%1 / %2 / %3").arg(item.changes.added).arg(item.changes.modified).arg(item.changes.removed);
          auto *row = new QTreeWidgetItem(versions,
                                          {name + (item.restarted                          ? tr(" · 新的完整记录")
                                                   : item.baseline && item.error.isEmpty() ? tr(" · 完整记录")
                                                                                           : QString{}),
                                           item.created.toLocalTime().toString("yyyy-MM-dd HH:mm:ss"),
                                           item.error.isEmpty() ? item.label : item.error,
                                           item.error.isEmpty() ? sources.value(int(item.source)) : QString{},
                                           item.error.isEmpty() ? counts : tr("不可用")});
          row->setData(0, Qt::UserRole, item.path);
          if (!row->text(2).isEmpty()) row->setToolTip(2, Qt::convertFromPlainText(row->text(2)));
          if (item.restarted)
            row->setToolTip(0, tr("此前的记录不可用。此修订版完整保存了当时的配置，变更数量按空配置计算。"));
          else if (item.baseline && item.error.isEmpty())
            row->setToolTip(0, tr("此修订版包含完整配置，不依赖更早的修订版。"));
          if (!item.error.isEmpty()) {
            ++unavailable;
            row->setDisabled(true);
            continue;
          }
          if (!first)
            first = row;
          const auto description = name + " · " + item.label;
          compareTarget->addItem(description, item.path);
          compareTarget->setItemData(compareTarget->count() - 1, Qt::convertFromPlainText(description), Qt::ToolTipRole);
        }
        if (first)
          versions->setCurrentItem(first);
        status->setText(
            items->isEmpty() ? tr("暂无配置修订版。点击「创建修订版」保存当前配置。")
            : unavailable
                ? tr("%1 个配置修订版不可用，请检查快照目录。").arg(unavailable)
                : tr("共 %1 个配置修订版").arg(items->size()));
      });
}

void InstanceLifecycleDialog::compare(bool configuration) {
  const auto selected = (configuration ? versions : history)->selectedItems();
  if (selected.isEmpty())
    return;
  const auto from = selected.front()->data(0, Qt::UserRole).toString();
  const auto to = configuration ? compareTarget->currentData().toString() : QString{};
  run(
      to.isEmpty() ? tr("正在读取并校验当前文件…") : tr("正在读取并比较配置修订版…"),
      [game = game, from, to] { return lc::compareSnapshots(game, from, to); },
      [this, configuration](const auto &changes) { showDifference(*changes, configuration); });
}

void InstanceLifecycleDialog::reloadWorlds() {
  worlds->clear();
  updateActions();
  run(
      tr("正在读取存档…"), [game = game] { return lc::worlds(game); },
      [this](const auto &items) {
        qsizetype unavailable = 0;
        for (const auto &world : *items) {
          auto *row =
              new QTreeWidgetItem(worlds, {world.name, world.modified.toString("yyyy-MM-dd HH:mm:ss"),
                                           world.error.isEmpty() ? humanSize(world.bytes) : tr("暂不可用")});
          if (!world.error.isEmpty()) {
            ++unavailable;
            row->setDisabled(true);
            for (int column = 0; column < worlds->columnCount(); ++column)
              row->setToolTip(column, Qt::convertFromPlainText(world.name + '\n' + world.error));
          } else {
            row->setToolTip(0, Qt::convertFromPlainText(world.name));
          }
        }
        if (unavailable) {
          status->setText(tr("%1 个存档暂不可用。将鼠标悬停在对应行查看原因。").arg(unavailable));
          return;
        }
        status->setText(items->isEmpty() ? tr("暂未找到存档。可导入世界 ZIP，或选择包含 level.dat 的存档文件夹。")
                                         : tr("共 %1 个存档").arg(items->size()));
      });
}

void InstanceLifecycleDialog::snapshot(const QString &world, bool configuration) {
  const auto title = configuration ? tr("创建配置修订版")
                                   : world.isEmpty() ? tr("创建实例快照") : tr("创建世界快照");
  const auto description = requestName(this, title, tr("说明"),
                                       configuration ? tr("手动保存") : world.isEmpty() ? tr("实例快照") : world);
  if (description.isEmpty())
    return;
  run(
      configuration ? tr("正在创建并校验配置修订版…") : tr("正在创建并校验快照…"),
      [game = game, description, world, configuration] {
        if (configuration)
          return lc::createConfigurationVersion(game, description);
        return world.isEmpty() ? lc::createSnapshot(game, description)
                               : lc::createWorldSnapshot(game, world, description);
      },
      [this, configuration](const auto &) {
        emit contentsChanged();
        const auto page = configuration ? 3 : 1;
        if (tabs->currentIndex() != page)
          tabs->setCurrentIndex(page);
        else if (configuration)
          reloadVersions();
        else
          reloadSnapshots();
      });
}

void InstanceLifecycleDialog::saveZip(lc::ArchiveKind kind, const QString &world) {
  const auto suffix = kind == lc::ArchiveKind::Prism    ? "-prism"
                      : kind == lc::ArchiveKind::Export ? "-export"
                                                        : "-backup";
  const auto stem = world.isEmpty() ? game.dirName() + suffix : world;
  const auto name = stem + '-' + QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss") + ".zip";
  const auto file = QFileDialog::getSaveFileName(this, tr("保存到新文件"), name, tr("ZIP 文件 (*.zip)"),
                                                 nullptr, QFileDialog::DontConfirmOverwrite);
  if (file.isEmpty())
    return;
  const auto path = file.endsWith(".zip", Qt::CaseInsensitive) ? file : file + ".zip";
  run(
      tr("正在打包并校验文件…"),
      [game = game, path, kind, world] {
        if (!world.isEmpty())
          return lc::exportWorld(game, world, path);
        return lc::writeArchive(game, path, kind);
      },
      [this, path](const auto &) { status->setText(tr("已保存到 %1").arg(QDir::toNativeSeparators(path))); });
}

void InstanceLifecycleDialog::importInstance(bool prism) {
  const auto path =
      prism ? QFileDialog::getExistingDirectory(this, tr("选择含 mmc-pack.json 的目录"))
            : QFileDialog::getOpenFileName(this, tr("导入实例"), {}, tr("ZML / Prism / MultiMC (*.zip)"));
  if (path.isEmpty())
    return;
  const auto name = requestName(this, tr("导入实例"), tr("新的独立实例名称"),
                                prism ? QDir(path).dirName() : QFileInfo(path).completeBaseName());
  if (!name.isEmpty())
    preview([root = root, path, name] { return lc::previewImport(root, path, name); });
}

void InstanceLifecycleDialog::importWorld(bool directory, const QString &copy) {
  const auto path = !copy.isEmpty() ? game.filePath("saves/" + copy)
                    : directory
                        ? QFileDialog::getExistingDirectory(this, tr("选择含 level.dat 的文件夹"))
                        : QFileDialog::getOpenFileName(this, tr("导入世界"), {}, tr("世界 ZIP (*.zip)"));
  if (path.isEmpty())
    return;
  const auto suggested = !copy.isEmpty() ? tr("%1 副本").arg(copy)
                         : directory     ? QDir(path).dirName()
                                         : QFileInfo(path).completeBaseName();
  const auto name =
      requestName(this, tr("导入或复制世界"), tr("存档文件夹名称（同名时可先预览哪些文件会被替换或移除）"), suggested);
  if (name.isEmpty())
    return;
  preview([game = game, name, path, copying = !copy.isEmpty()]() -> lc::Result<Preview> {
    auto result = lc::previewWorldRestore(game, name, path);
    if (copying && result && !result->createsTarget())
      return std::unexpected(InstanceLifecycleDialog::tr("复制存档需要新的文件夹名称。"));
    return result;
  });
}

void InstanceLifecycleDialog::recoverSnapshot(bool configuration) {
  const auto rows = (configuration ? versions : history)->selectedItems();
  if (rows.isEmpty())
    return;
  const auto path = rows.front()->data(0, Qt::UserRole).toString();
  auto world = rows.front()->data(1, Qt::UserRole).toString();
  if (!world.isEmpty()) {
    world = requestName(this, tr("恢复世界快照"), tr("目标文件夹名（输入新名称可保留当前存档）"), world);
    if (world.isEmpty())
      return;
  }
  preview([game = game, path, world] {
    return world.isEmpty() ? lc::previewRestore(game, path) : lc::previewWorldRestore(game, world, path);
  });
}

void InstanceLifecycleDialog::preview(std::function<lc::Result<Preview>()> prepare) {
  run(tr("正在校验来源和目标，生成文件清单…"), std::move(prepare),
      [this](const auto &plan) { confirm(*plan); });
}

void InstanceLifecycleDialog::confirm(const Preview &plan) {
  if (!plan.createsTarget() && plan.added().isEmpty() && plan.changed().isEmpty() &&
      plan.removed().isEmpty()) {
    status->setText(tr("内容完全一致，无需恢复。"));
    return;
  }
  QDialog dialog(this);
  dialog.setObjectName("lifecyclePreview");
  dialog.setWindowTitle(tr("核对文件变更"));
  dialog.resize(620, 470);
  auto *layout = new QVBoxLayout(&dialog);
  const auto target = plan.world().isEmpty() ? plan.instance() : plan.instance() + "/saves/" + plan.world();
  const auto summary = tr("来源：%1\n目标：%2\n来源文件总大小：%3").arg(plan.format(), target, humanSize(plan.bytes()));
  const auto margins = layout->contentsMargins();
  if (dialog.fontMetrics().horizontalAdvance(target) > dialog.width() - margins.left() - margins.right()) {
    // QLabel 不会在连续长文件名中间换行。保留可核对、可复制的完整目标。
    auto *text = new QPlainTextEdit(summary);
    text->setReadOnly(true);
    text->setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    text->setMaximumHeight(7 * text->fontMetrics().lineSpacing());
    layout->addWidget(text);
  } else {
    layout->addWidget(label(summary));
  }
  if (plan.world().isEmpty()) {
    const auto versions = plan.versions();
    QStringList items{"Minecraft " + versions.value("minecraftVersion").toString()};
    for (auto it = versions.begin(); it != versions.end(); ++it) {
      if (it.key() == "minecraftVersion" || it.value().toString().isEmpty())
        continue;
      const auto loader = it.key().chopped(7);
      items.append(zml::loaderDisplayName(loader) + ' ' + it.value().toString());
    }
    layout->addWidget(label(items.join(" · ") + tr("。启动时会尝试补装缺少的版本和加载器。")));
  }
  auto *files = new QTabWidget;
  auto addList = [files](const QString &title, const QStringList &values) {
    if (values.isEmpty())
      return;
    auto *view = new QListView;
    view->setUniformItemSizes(true);
    view->setModel(new QStringListModel(values, view));
    view->setEditTriggers(QAbstractItemView::NoEditTriggers);
    files->addTab(view, title + QStringLiteral(" (%1)").arg(values.size()));
  };
  addList(tr("将替换"), plan.changed());
  addList(tr("将移除"), plan.removed());
  addList(tr("将新增"), plan.added());
  layout->addWidget(files, 1);
  layout->addWidget(label(plan.createsTarget() ? tr("将在新文件夹中创建副本，原文件保持不变。")
                          : plan.configurationOnly()
                              ? tr("先保存当前配置，再回滚到所选修订版。存档和截图会保留。")
                              : tr("恢复前会自动创建快照。如需撤销，可在「实例与世界快照」恢复这份快照。")));
  layout->addWidget(label(tr("模组、脚本和数据包可能执行代码。请确认文件来源可信。")));
  auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
  QString action;
  if (!plan.world().isEmpty())
    action = plan.createsTarget() ? tr("创建存档") : tr("替换存档");
  else if (plan.configurationOnly())
    action = tr("回滚配置");
  else
    action = plan.createsTarget() ? tr("创建实例") : tr("恢复实例");
  auto *apply = buttons->addButton(action, QDialogButtonBox::AcceptRole);
  apply->setObjectName("lifecycleApply");
  apply->setAutoDefault(false);
  buttons->button(QDialogButtonBox::Cancel)->setText(tr("取消"));
  buttons->button(QDialogButtonBox::Cancel)->setDefault(true);
  connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
  layout->addWidget(buttons);
  if (dialog.exec() != QDialog::Accepted) {
    status->setText(tr("已取消，实例未改变。"));
    return;
  }
  run(
      tr("正在复核文件并写入…"), [plan] { return lc::restore(plan); },
      [this, plan](const auto &result) {
        if (!plan.world().isEmpty()) {
          emit contentsChanged();
          if (tabs->currentIndex() == 2)
            reloadWorlds();
          else
            tabs->setCurrentIndex(2);
          return;
        }
        published = plan.instance();
        completion = result->isEmpty() ? tr("已创建实例 %1。").arg(published)
                     : plan.configurationOnly()
                         ? tr("已回滚「%1」的配置。如需撤销，请在「配置时间线」恢复回滚前的修订版。").arg(published)
                         : tr("已恢复「%1」。如需撤销，请在「实例与世界快照」恢复操作前的快照。").arg(published);
        accept();
      });
}
