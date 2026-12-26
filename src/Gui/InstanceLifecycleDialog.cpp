#include "Gui/InstanceLifecycleDialog.hpp"
#include "Gui/PackExportDialog.hpp"
#include <QComboBox>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFutureWatcher>
#include <QGridLayout>
#include <QGroupBox>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QListView>
#include <QLocale>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QStringListModel>
#include <QTabWidget>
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

QString humanSize(qint64 bytes) { return QLocale().formattedDataSize(bytes); }

QTreeWidget *table(const char *id, const QStringList &columns, int stretch) {
  auto *list = new QTreeWidget;
  list->setObjectName(id);
  list->setRootIsDecorated(false);
  list->setUniformRowHeights(true);
  list->setAlternatingRowColors(true);
  list->setHeaderLabels(columns);
  list->header()->setStretchLastSection(false);
  list->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
  list->header()->setSectionResizeMode(stretch, QHeaderView::Stretch);
  return list;
}
} // namespace

InstanceLifecycleDialog::InstanceLifecycleDialog(QDir directory, std::optional<QDir> selected,
                                                 QWidget *parent)
    : QDialog(parent), root(std::move(directory)), game(selected.value_or(QDir{})) {
  setObjectName("instanceLifecycleDialog");
  setWindowTitle(tr("实例备份与存档"));
  resize(730, 525);
  auto *layout = new QVBoxLayout(this);
  auto *heading =
      label(selected ? tr("当前实例 · %1").arg(game.dirName()) : tr("导入到 %1").arg(root.absolutePath()));
  auto font = heading->font();
  font.setBold(true);
  font.setPointSize(font.pointSize() + 2);
  heading->setFont(font);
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
  auto *source = new QGroupBox(tr("当前实例"));
  auto *grid = new QGridLayout(source);
  grid->addWidget(button(tr("复制实例…"), "lifecycleCopy",
                         [this] {
                           const auto name = requestName(this, tr("复制实例"), tr("新的独立实例名称"),
                                                         tr("%1 副本").arg(game.dirName()));
                           if (!name.isEmpty())
                             preview([game = game, name] { return lc::previewCopy(game, name); });
                         }),
                  0, 0);
  grid->addWidget(button(tr("创建全量快照…"), "lifecycleSnapshot", [this] { snapshot(); }), 0, 1);
  grid->addWidget(button(tr("恢复备份…"), "lifecycleRestore",
                         [this] {
                           const auto path = QFileDialog::getOpenFileName(this, tr("选择同名实例的完整备份"),
                                                                          {}, tr("ZML 备份 (*.zip)"));
                           if (!path.isEmpty())
                             preview([game = game, path] { return lc::previewRestore(game, path); });
                         }),
                  0, 2);
  grid->addWidget(button(tr("完整备份…"), "lifecycleBackup", [this] { saveZip(lc::ArchiveKind::Backup); }), 1,
                  0);
  grid->addWidget(label(tr("保存为 ZML ZIP，包含存档、截图、模组、资源包与游戏配置。")), 1, 1, 1, 2);
  grid->addWidget(
      button(tr("ZML 便携导出…"), "lifecycleExport", [this] { saveZip(lc::ArchiveKind::Export); }), 2, 0);
  grid->addWidget(
      label(tr(
          "导出 ZML ZIP，排除存档、截图和本机游戏选项。配置仍可能包含私人信息，分享前请检查内容与分发许可。")),
      2, 1, 1, 2);
  grid->addWidget(
      button(tr("导出 Prism ZIP…"), "lifecycleExportPrism", [this] { saveZip(lc::ArchiveKind::Prism); }), 3,
      0);
  grid->addWidget(label(tr("便携导出为 Prism / MultiMC 格式。保留禁用模组，略过禁用的资源包和光影包。")), 3,
                  1, 1, 2);
  grid->addWidget(button(tr("保存配置版本…"), "lifecycleCaptureVersion", [this] { snapshot({}, true); }), 4,
                  0);
  grid->addWidget(label(tr("记录版本、运行参数、模组和配置。回滚配置时保留当前存档和截图。")), 4, 1, 1, 2);
  grid->addWidget(button(tr("导出 Modrinth 整合包…"), "lifecycleExportMrpack", [this] {
    if (findChild<PackExportDialog *>()) return;
    auto *dialog = new PackExportDialog(game, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->open();
  }), 5, 0);
  grid->addWidget(label(tr("核对来源，预览 .mrpack 清单并逐项选择配置。")), 5, 1, 1, 2);
  source->setEnabled(selected.has_value());
  stack->addWidget(source);
  auto *imports = new QGroupBox(tr("导入为新实例"));
  auto *choices = new QGridLayout(imports);
  choices->addWidget(
      button(tr("打开 ZML / Prism ZIP…"), "lifecycleImport", [this] { importInstance(false); }), 0, 0);
  choices->addWidget(
      button(tr("迁移 Prism / MultiMC 目录…"), "lifecycleMigrate", [this] { importInstance(true); }), 0, 1);
  choices->addWidget(label(tr("迁移时选择含 mmc-pack.json 的实例目录。仅处理本地文件，不执行外部启动命令。")),
                     1, 0, 1, 2);
  stack->addWidget(imports);
  stack->addWidget(label(
      selected ? tr("本机全量快照包括存档和运行配置。账号、Java 路径、JVM 参数及自定义客户端不随 ZIP 迁移。")
               : tr("管理现有实例时，请先在实例树中双击实例。")));
  stack->addStretch();
  tabs->addTab(actions, tr("复制与迁移"));

  auto *historyPage = new QWidget;
  auto *historyLayout = new QVBoxLayout(historyPage);
  historyLayout->addWidget(
      label(tr("全量快照独立记录实例文件和存档。比较时重新扫描磁盘，可发现其他程序的改动。")));
  history = table("lifecycleHistory", {tr("创建时间"), tr("范围"), tr("说明"), tr("文件数"), tr("大小")}, 2);
  historyLayout->addWidget(history, 1);
  auto *historyRow = new QHBoxLayout;
  historyRow->addWidget(button(tr("创建全量快照…"), "lifecycleNewFull", [this] { snapshot(); }));
  historyRow->addWidget(button(tr("刷新"), "lifecycleRefreshSnapshots", [this] { reloadSnapshots(); }));
  historyRow->addStretch();
  compareDisk = button(tr("比较磁盘变化…"), "lifecycleCompareDisk", [this] { compare(false); });
  historyRow->addWidget(compareDisk);
  recover = button(tr("预览恢复…"), "lifecycleRollback", [this] { recoverSnapshot(); });
  historyRow->addWidget(recover);
  historyLayout->addLayout(historyRow);
  tabs->addTab(historyPage, tr("全量与存档快照"));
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
  auto *buttons = new QHBoxLayout(worldActions);
  buttons->setContentsMargins(0, 0, 0, 0);
  buttons->addWidget(button(tr("打开目录"), "worldOpen", [this] {
    const auto name = selectedWorld();
    const auto folder = QFileInfo(game.filePath("saves/" + name));
    if (name.isEmpty() || !folder.isDir() || folder.isSymLink() || folder.isJunction() ||
        folder.dir().canonicalPath() != game.canonicalPath() + "/saves" ||
        !QDesktopServices::openUrl(QUrl::fromLocalFile(folder.absoluteFilePath())))
      status->setText(tr("无法打开存档目录，请先刷新。"));
  }));
  buttons->addWidget(button(tr("复制…"), "worldCopy", [this] { importWorld(true, selectedWorld()); }));
  buttons->addWidget(button(tr("重命名…"), "worldRename", [this] {
    const auto world = selectedWorld();
    const auto name = requestName(this, tr("重命名文件夹"), tr("新文件夹名（游戏内世界名保持不变）"), world);
    if (name.isEmpty() || world == name)
      return;
    run(
        tr("正在重命名…"), [game = game, world, name] { return lc::renameWorld(game, world, name); },
        [this](const auto &) {
          status->setText(tr("已重命名存档文件夹。"));
          reloadWorlds();
        });
  }));
  buttons->addWidget(button(tr("快照…"), "worldSnapshot", [this] { snapshot(selectedWorld()); }));
  buttons->addWidget(
      button(tr("导出 ZIP…"), "worldExport", [this] { saveZip(lc::ArchiveKind::Backup, selectedWorld()); }));
  buttons->addWidget(button(tr("移出存档…"), "worldArchive", [this] {
    const auto world = selectedWorld();
    QMessageBox box(
        QMessageBox::Question, tr("移出存档"),
        tr("为「%1」创建快照，然后移出 saves 文件夹。稍后可以从“全量与存档快照”恢复。").arg(world),
        QMessageBox::Yes | QMessageBox::Cancel, this);
    box.setTextFormat(Qt::PlainText);
    box.button(QMessageBox::Yes)->setText(tr("创建快照并移出"));
    box.button(QMessageBox::Cancel)->setText(tr("取消"));
    box.setDefaultButton(QMessageBox::Cancel);
    if (box.exec() != QMessageBox::Yes)
      return;
    run(
        tr("正在保存恢复点…"), [game = game, world] { return lc::archiveWorld(game, world); },
        [this](const auto &) {
          status->setText(tr("存档已移出，快照已保留。"));
          reloadWorlds();
        });
  }));
  worldLayout->addWidget(worldActions);
  tabs->addTab(saves, tr("本地存档"));
  tabs->setTabEnabled(2, selected.has_value());

  auto *configPage = new QWidget;
  auto *configLayout = new QVBoxLayout(configPage);
  configLayout->addWidget(
      label(tr("跟踪 Minecraft、加载器、Java、JVM 参数、模组状态和配置文件。回滚时保留存档与截图。")));
  auto *configActions = new QHBoxLayout;
  configActions->addWidget(
      button(tr("保存当前配置…"), "lifecycleNewVersion", [this] { snapshot({}, true); }));
  configActions->addWidget(button(tr("刷新"), "lifecycleRefreshVersions", [this] { reloadVersions(); }));
  configActions->addStretch();
  configLayout->addLayout(configActions);
  versions = table("lifecycleVersions",
                   {tr("版本"), tr("保存时间"), tr("说明"), tr("来源"), tr("新增 / 修改 / 删除")}, 2);
  configLayout->addWidget(versions, 1);
  auto *versionRow = new QHBoxLayout;
  versionRow->addWidget(label(tr("与所选版本比较")));
  compareTarget = new QComboBox;
  compareTarget->setObjectName("lifecycleCompareTarget");
  compareTarget->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
  compareTarget->setMinimumContentsLength(12);
  versionRow->addWidget(compareTarget, 1);
  compareVersion = button(tr("查看差异…"), "lifecycleCompareVersion", [this] { compare(true); });
  versionRow->addWidget(compareVersion);
  recoverVersion = button(tr("预览回滚…"), "lifecycleRollbackVersion", [this] { recoverSnapshot(true); });
  versionRow->addWidget(recoverVersion);
  configLayout->addLayout(versionRow);
  tabs->addTab(configPage, tr("配置版本历史"));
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
  connect(tabs, &QTabWidget::currentChanged, this, [this](int index) {
    if (index == 1)
      reloadSnapshots();
    if (index == 2)
      reloadWorlds();
    if (index == 3)
      reloadVersions();
  });
  updateActions();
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
  if (!busy)
    QDialog::reject();
}

void InstanceLifecycleDialog::setBusy(bool value) {
  busy = value;
  tabs->setEnabled(!value);
  closeButton->setEnabled(!value);
  progress->setVisible(value);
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
        int unavailable = 0;
        for (const auto &item : *items) {
          if (!item.error.isEmpty()) {
            auto *invalid = new QTreeWidgetItem(history, {tr("不可用"), tr("校验失败"), item.error});
            invalid->setDisabled(true);
            invalid->setToolTip(0, item.path.toHtmlEscaped());
            invalid->setToolTip(2, item.error.toHtmlEscaped());
            ++unavailable;
            continue;
          }
          auto *row = new QTreeWidgetItem(
              history, {item.created.toLocalTime().toString("yyyy-MM-dd HH:mm:ss"),
                        item.world.isEmpty() ? tr("整个实例") : tr("存档 · %1").arg(item.world), item.label,
                        QString::number(item.files), humanSize(item.bytes)});
          row->setData(0, Qt::UserRole, item.path);
          row->setData(1, Qt::UserRole, item.world);
          row->setToolTip(0, item.path.toHtmlEscaped());
          if (!first)
            first = row;
        }
        if (first)
          history->setCurrentItem(first);
        status->setText(unavailable ? tr("%1 个快照清单不可用，其他快照仍可预览。").arg(unavailable)
                        : items->isEmpty()
                            ? tr("还没有快照。可在本页创建全量快照，或为本地存档单独创建快照。")
                            : tr("共 %1 个本地快照。选择一项查看恢复范围。").arg(items->size()));
      });
}

void InstanceLifecycleDialog::reloadVersions() {
  versions->clear();
  compareTarget->clear();
  compareTarget->addItem(tr("当前磁盘"));
  updateActions();
  run(
      tr("正在读取配置版本…"), [game = game] { return lc::configurationVersions(game); },
      [this](const auto &items) {
        const QStringList sources{tr("手动"), tr("恢复前"), tr("更新"), tr("同步")};
        QTreeWidgetItem *first = nullptr;
        int unavailable = 0;
        for (const auto &item : *items) {
          const auto name = "V" + QString::number(item.sequence);
          const auto counts =
              tr("%1 / %2 / %3").arg(item.changes.added).arg(item.changes.modified).arg(item.changes.removed);
          auto *row = new QTreeWidgetItem(versions,
                                          {name + (item.restarted                          ? tr(" · 重建基线")
                                                   : item.baseline && item.error.isEmpty() ? tr(" · 基线")
                                                                                           : QString{}),
                                           item.created.toLocalTime().toString("yyyy-MM-dd HH:mm:ss"),
                                           item.error.isEmpty() ? item.label : item.error,
                                           item.error.isEmpty() ? sources.value(int(item.source)) : QString{},
                                           item.error.isEmpty() ? counts : tr("不可用")});
          row->setData(0, Qt::UserRole, item.path);
          row->setToolTip(2, row->text(2).toHtmlEscaped());
          if (!item.error.isEmpty()) {
            ++unavailable;
            row->setDisabled(true);
            continue;
          }
          if (!first)
            first = row;
          compareTarget->addItem(name + " · " + item.label, item.path);
        }
        if (first)
          versions->setCurrentItem(first);
        status->setText(
            items->isEmpty() ? tr("还没有配置历史。请先保存当前配置作为基线。")
            : unavailable
                ? tr("%1 个配置版本不可用，请检查快照目录。").arg(unavailable)
                : tr("共 %1 个配置版本。变更数量包括版本字段、运行选项和文件。").arg(items->size()));
      });
}

void InstanceLifecycleDialog::compare(bool configuration) {
  const auto selected = (configuration ? versions : history)->selectedItems();
  if (selected.isEmpty())
    return;
  const auto from = selected.front()->data(0, Qt::UserRole).toString();
  const auto to = configuration ? compareTarget->currentData().toString() : QString{};
  run(
      to.isEmpty() ? tr("正在读取磁盘并校验文件…") : tr("正在重建配置版本并比较…"),
      [game = game, from, to] { return lc::compareSnapshots(game, from, to); },
      [this, configuration](const auto &changes) { showDifference(*changes, configuration); });
}

void InstanceLifecycleDialog::reloadWorlds() {
  worlds->clear();
  updateActions();
  run(
      tr("正在读取存档…"), [game = game] { return lc::worlds(game); },
      [this](const auto &items) {
        int unavailable = 0;
        for (const auto &world : *items) {
          auto *row =
              new QTreeWidgetItem(worlds, {world.name, world.modified.toString("yyyy-MM-dd HH:mm:ss"),
                                           world.error.isEmpty() ? humanSize(world.bytes) : tr("暂不可用")});
          if (!world.error.isEmpty()) {
            ++unavailable;
            row->setDisabled(true);
            for (int column = 0; column < worlds->columnCount(); ++column)
              row->setToolTip(column, world.error.toHtmlEscaped());
          }
        }
        if (unavailable) {
          status->setText(tr("%1 个存档暂不可用。将鼠标悬停在对应行查看原因。").arg(unavailable));
          return;
        }
        status->setText(items->isEmpty() ? tr("未发现含 level.dat 的本地存档。")
                                         : tr("共 %1 个存档。可从“全量与存档快照”恢复。").arg(items->size()));
      });
}

void InstanceLifecycleDialog::snapshot(const QString &world, bool configuration) {
  const auto description = requestName(this, configuration ? tr("保存配置版本") : tr("创建快照"), tr("说明"),
                                       configuration     ? tr("手动保存")
                                       : world.isEmpty() ? tr("全量快照")
                                                         : world);
  if (description.isEmpty())
    return;
  run(
      tr("正在创建并校验快照…"),
      [game = game, description, world, configuration] {
        if (configuration)
          return lc::createConfigurationVersion(game, description);
        return world.isEmpty() ? lc::createSnapshot(game, description)
                               : lc::createWorldSnapshot(game, world, description);
      },
      [this, configuration](const auto &) {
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
      requestName(this, tr("导入或复制世界"), tr("目标存档文件夹名（同名时先预览替换范围）"), suggested);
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
  dialog.setWindowTitle(tr("确认文件变化"));
  dialog.resize(620, 470);
  auto *layout = new QVBoxLayout(&dialog);
  const auto target = plan.world().isEmpty() ? plan.instance() : plan.instance() + "/saves/" + plan.world();
  layout->addWidget(label(tr("%1 → %2\n源文件合计 %3").arg(plan.format(), target, humanSize(plan.bytes()))));
  if (plan.world().isEmpty()) {
    const auto versions = plan.versions();
    QStringList items{"Minecraft " + versions.value("minecraftVersion").toString()};
    for (auto it = versions.begin(); it != versions.end(); ++it)
      if (it.key() != "minecraftVersion")
        items.append(it.key().chopped(7) + ' ' + it.value().toString());
    layout->addWidget(label(items.join(" · ") + tr("。缺失的托管依赖将在启动时按需补装。")));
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
  layout->addWidget(label(plan.createsTarget() ? tr("将在新目录创建副本，保留原始数据。")
                          : plan.configurationOnly()
                              ? tr("先自动保存当前配置，再回滚所选版本。保留所有存档和截图。")
                              : tr("恢复前自动创建快照。可在“全量与存档快照”撤销。")));
  layout->addWidget(label(tr("模组、脚本和数据包可能执行代码。请确认文件来源可信。")));
  auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
  auto *apply = buttons->addButton(plan.createsTarget() ? tr("确认创建") : tr("确认恢复"),
                                   QDialogButtonBox::AcceptRole);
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
          if (tabs->currentIndex() == 2)
            reloadWorlds();
          else
            tabs->setCurrentIndex(2);
          return;
        }
        published = plan.instance();
        completion = result->isEmpty() ? tr("已创建实例 %1。").arg(published)
                     : plan.configurationOnly()
                         ? tr("已回滚 %1 的配置。可从“配置版本历史”撤销。").arg(published)
                         : tr("已恢复 %1。可从“全量与存档快照”撤销。").arg(published);
        accept();
      });
}
