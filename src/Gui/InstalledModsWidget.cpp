#include "LauncherSpacing_p.hpp"
#include "Gui/InstalledModsWidget.hpp"
#include "CardStrip_p.hpp"
#include "Gui/Clipboard.hpp"
#include "GameInstance/LoaderDisplayName.hpp"
#include "Gui/InstalledModsModel.hpp"
#include "InstalledCards_p.hpp"
#include "ModDependencyPreview_p.hpp"
#include <QComboBox>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QDragEnterEvent>
#include <QFileDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QShortcut>
#include <QSortFilterProxyModel>
#include <QTableView>
#include <QTextDocument>
#include <QVBoxLayout>
#include <QtConcurrentRun>
#include <algorithm>

namespace {
class ModFilterModel final : public QSortFilterProxyModel {
public:
  using QSortFilterProxyModel::QSortFilterProxyModel;
  int scope = 0;

protected:
  bool filterAcceptsRow(int row, const QModelIndex &parent) const override {
    const auto index = sourceModel()->index(row, 0, parent);
    const auto enabled = index.data(InstalledModsModel::EnabledRole).toBool();
    if ((scope == 1 && !enabled) || (scope == 2 && enabled) ||
        (scope == 3 && !index.data(InstalledModsModel::WarningRole).toBool()))
      return false;
    return QSortFilterProxyModel::filterAcceptsRow(row, parent);
  }
};

QStringList localJars(const QMimeData *mime) {
  QStringList paths;
  for (const auto &url : mime->urls()) {
    if (!url.isLocalFile() ||
        !url.toLocalFile().endsWith(".jar", Qt::CaseInsensitive))
      return {};
    paths.append(url.toLocalFile());
  }
  paths.removeDuplicates();
  return paths;
}

bool confirm(QWidget *parent, const QString &title, const QString &text,
             const QStringList &files, const QString &action = {}) {
  QMessageBox box(QMessageBox::Warning, title, {},
                  QMessageBox::Ok | QMessageBox::Cancel, parent);
  box.setTextFormat(Qt::PlainText);
  box.button(QMessageBox::Ok)->setText(action.isEmpty() ? title : action);
  box.button(QMessageBox::Cancel)->setText(InstalledModsWidget::tr("取消"));
  box.setText(text);
  box.setInformativeText(
      files.mid(0, 5).join('\n') +
      (files.size() > 5 ? QStringLiteral("\n…") : QString{}));
  if (files.size() > 5)
    box.setDetailedText(files.join('\n'));
  box.setDefaultButton(QMessageBox::Cancel);
  return box.exec() == QMessageBox::Ok;
}

} // namespace

InstalledModsWidget::InstalledModsWidget(QWidget *parent) : QWidget(parent) {
  setAcceptDrops(true);
  auto *layout = new QVBoxLayout(this);
  layout->setSpacing(LauncherSpacing::gap);
  auto *toolbar = new QHBoxLayout;
  auto button = [this](const QString &text, const char *name) {
    auto *b = new QPushButton(text, this);
    b->setObjectName(name);
    return b;
  };
  add = button(tr("添加本地模组…"), "importLocalMods");
  download = button(tr("下载模组"), "downloadMods");
  updates = button(tr("检查更新…"), "checkModUpdates");
  updates->setToolTip(tr("检查模组和整合包更新，或撤销上次更新"));
  auto *open = button(tr("打开模组文件夹"), "openModsDirectory");
  refresh = button(tr("刷新模组列表"), "refreshInstalledMods");
  download->setProperty("primary", true);
  InstalledCards::iconButton(open, LauncherIcon::Folder);
  InstalledCards::iconButton(refresh, LauncherIcon::Refresh);
  toolbar->setSpacing(5);
  toolbar->addWidget(download);
  toolbar->addWidget(add);
  toolbar->addWidget(updates);
  toolbar->addStretch();
  toolbar->addWidget(open);
  toolbar->addWidget(refresh);
  auto *tools = new QVBoxLayout;
  tools->addLayout(toolbar);
  auto *filters = new QHBoxLayout;
  search = new QLineEdit(this);
  search->setObjectName("installedModsSearch");
  search->setAccessibleName(tr("搜索已安装模组"));
  search->setClearButtonEnabled(true);
  search->setPlaceholderText(tr("搜索模组名称、模组 ID 或文件名"));
  search->setToolTip(search->placeholderText());
  filter = new QComboBox(this);
  filter->setObjectName("installedModsFilter");
  filter->setAccessibleName(tr("筛选模组状态"));
  filter->addItems({tr("全部模组"), tr("已启用"), tr("已禁用"), tr("有警告")});
  filters->addWidget(search, 1);
  filters->addWidget(filter);
  tools->addLayout(filters);
  layout->addWidget(cardStrip(tools));

  model = new InstalledModsModel(this);
  auto *filtered = new ModFilterModel(this);
  proxy = filtered;
  proxy->setSourceModel(model);
  proxy->setSortCaseSensitivity(Qt::CaseInsensitive);
  proxy->setFilterCaseSensitivity(Qt::CaseInsensitive);
  proxy->setFilterRole(InstalledModsModel::SearchRole);
  table = new QTableView(this);
  table->setModel(proxy);
  new InstalledCards::Delegate(table, InstalledModsModel::Name, InstalledModsModel::State,
      [](const QModelIndex &index) {
        return InstalledCards::Content{
          index.data(Qt::DecorationRole).value<QImage>(),
          index.data(InstalledModsModel::BadgeRole).toString(),
          index.data(InstalledModsModel::SummaryRole).toString(),
          ResourceKind::Mod, index.data(InstalledModsModel::WarningRole).toBool()};
      }, [this](const QModelIndex &state) {
        const bool enabled = state.data(InstalledModsModel::EnabledRole).toBool();
        proxy->setData(state, enabled ? Qt::Unchecked : Qt::Checked, Qt::CheckStateRole);
      });
  table->setObjectName("installedModsTable");
  table->setAccessibleName(tr("已安装模组"));
  table->setSelectionBehavior(QAbstractItemView::SelectRows);
  table->setSelectionMode(QAbstractItemView::ExtendedSelection);
  table->setEditTriggers(QAbstractItemView::NoEditTriggers);
  InstalledCards::addSorting(table, filters, "installedMods", InstalledModsModel::Name);
  table->setContextMenuPolicy(Qt::CustomContextMenu);
  auto *overlay = new QVBoxLayout(table->viewport());
  empty = new QLabel(table->viewport());
  empty->setObjectName("installedModsEmpty");
  empty->setAlignment(Qt::AlignCenter);
  empty->setWordWrap(true);
  empty->setAttribute(Qt::WA_TransparentForMouseEvents);
  overlay->addWidget(empty, 0, Qt::AlignCenter);
  layout->addWidget(table, 1);

  auto *actions = new QHBoxLayout;
  counts = new QLabel(this);
  counts->setObjectName("installedModsCounts");
  actions->addWidget(counts, 1);
  selectedCount = new QLabel(this);
  selectedCount->setObjectName("installedModsSelected");
  actions->addWidget(selectedCount, 1);
  enable = button(tr("启用"), "enableMods");
  disable = button(tr("禁用"), "disableMods");
  preview = button(tr("预览依赖变化…"), "previewModDependencies");
  preview->setToolTip(tr("查看切换启用状态对其他模组的影响。已启用的将禁用，已禁用的将启用。预览不会修改文件。"));
  details = button(tr("模组详情"), "showModDetails");
  remove = button(tr("卸载"), "uninstallMods");
  actions->setSpacing(5);
  for (auto *b : {preview, enable, disable, details, remove}) {
    b->setProperty("modAction", true);
    actions->addWidget(b);
  }
  counts->setMinimumHeight(preview->sizeHint().height());
  auto *footer = new QVBoxLayout;
  footer->addLayout(actions);
  status = new QLabel(this);
  status->setObjectName("installedModsStatus");
  status->setTextFormat(Qt::PlainText);
  status->setWordWrap(true);
  auto *progress = new QHBoxLayout;
  progress->addWidget(status, 1);
  cancelCheck = button(tr("取消检查"), "cancelModDependencyCheck");
  cancelCheck->hide();
  progress->addWidget(cancelCheck);
  footer->addLayout(progress);
  layout->addWidget(cardStrip(footer));

  connect(search, &QLineEdit::textChanged, this, [this](const QString &text) {
    proxy->setFilterFixedString(text.trimmed());
    updateCounts();
  });
  connect(filter, &QComboBox::currentIndexChanged, this,
          [this, filtered](int scope) {
            filtered->scope = scope;
            filtered->invalidate();
            updateCounts();
          });
  connect(table->selectionModel(), &QItemSelectionModel::selectionChanged, this,
          &InstalledModsWidget::updateActions);
  connect(table, &QTableView::customContextMenuRequested, this,
          &InstalledModsWidget::contextMenu);
  connect(table, &QTableView::doubleClicked, this,
          [this](const QModelIndex &index) {
            showDetails(model->at(proxy->mapToSource(index).row()));
          });
  connect(model, &InstalledModsModel::toggleRequested, this,
          [this](int row, bool checked) {
            run(checked ? Action::Enable : Action::Disable, {model->at(row)});
          });
  connect(enable, &QPushButton::clicked, this,
          [this] { run(Action::Enable, selection()); });
  connect(disable, &QPushButton::clicked, this,
          [this] { run(Action::Disable, selection()); });
  connect(preview, &QPushButton::clicked, this,
          [this] { run(Action::Toggle, selection(), {}, true); });
  connect(cancelCheck, &QPushButton::clicked, this, [this] {
    auditStop.request_stop();
    cancelCheck->setEnabled(false);
    status->setText(tr("正在取消检查…"));
  });
  connect(remove, &QPushButton::clicked, this,
          [this] { run(Action::Uninstall, selection()); });
  connect(details, &QPushButton::clicked, this, [this] {
    const auto rows = selection();
    if (rows.size() == 1)
      showDetails(rows.first());
  });
  connect(add, &QPushButton::clicked, this, [this] {
    const auto current = generation;
    const auto files = QFileDialog::getOpenFileNames(
        this, tr("添加本地模组"), {}, tr("模组文件 (*.jar *.JAR)"));
    if (current == generation)
      importFiles(files);
  });
  connect(open, &QPushButton::clicked, this, [this] {
    const auto mods = instanceModDirectory(instance, true);
    if (manager && !QDesktopServices::openUrl(QUrl::fromLocalFile(
                       (mods.exists() ? mods : instance).absolutePath())))
      status->setText(tr("无法打开模组或实例文件夹。"));
  });
  connect(updates, &QPushButton::clicked, this, [this] {
    QStringList files;
    for (const auto &item : selection())
      files.append(item.record.fileName);
    emit updatesRequested(instance.absolutePath(), files);
  });
  connect(download, &QPushButton::clicked, this,
          [this] { emit downloadRequested(instance.absolutePath()); });
  connect(refresh, &QPushButton::clicked, this, [this] { run(Action::Scan); });
  new QShortcut(QKeySequence::Find, this, [this] {
    search->setFocus();
    search->selectAll();
  });
  new QShortcut(
      QKeySequence(Qt::Key_F5), this, [this] { refresh->click(); },
      Qt::WidgetWithChildrenShortcut);
  new QShortcut(
      QKeySequence(Qt::Key_Delete), table, [this] { remove->click(); },
      Qt::WidgetShortcut);
  new QShortcut(
      QKeySequence(Qt::Key_Space), table,
      [this] { run(Action::Toggle, selection()); }, Qt::WidgetShortcut);
  clearInstance();
}

InstalledModsWidget::~InstalledModsWidget() {
  auditStop.request_stop();
  if (pendingWrite) pendingWrite->store(true);
}

void InstalledModsWidget::clearInstance() {
  if (pendingWrite) pendingWrite->store(true);
  pendingWrite.reset();
  ++generation;
  auditStop.request_stop();
  if (dependencyPreview)
    dependencyPreview->reject();
  cancelCheck->hide();
  trustedReleases.clear();
  manager.reset();
  busy = refreshPending = false;
  model->replace({});
  status->clear();
  status->setToolTip({});
  search->clear();
  filter->setCurrentIndex(0);
  updateCounts();
  updateActions();
}

void InstalledModsWidget::setTrustedModReleases(const QDir &directory,
                                               QList<ModInfo> releases) {
  if (!manager || directory.absolutePath() != instance.absolutePath())
    return;
  trustedReleases = std::move(releases);
  if (busy)
    refreshIfCurrent(directory.absolutePath());
}

void InstalledModsWidget::setInstance(const QDir &directory, ModLibrary library,
                                      InstanceModIndex index,
                                      const QString &loader) {
  clearInstance();
  instance = directory;
  manager.emplace(instance, std::move(library), std::move(index), loader);
  if (isVisible())
    run(Action::Scan);
}

void InstalledModsWidget::showEvent(QShowEvent *event) {
  QWidget::showEvent(event);
  if (!busy)
    run(Action::Scan);
}

void InstalledModsWidget::refreshIfCurrent(const QString &gameDirectory) {
  if (!manager || instance.absolutePath() != gameDirectory || !isVisible())
    return;
  if (busy) {
    refreshPending = true;
    if (dependencyPreview)
      dependencyPreview->reject();
  } else
    run(Action::Scan);
}

QList<InstalledModInfo> InstalledModsWidget::selection() const {
  QList<InstalledModInfo> rows;
  for (const auto &index : table->selectionModel()->selectedRows())
    rows.append(model->at(proxy->mapToSource(index).row()));
  return rows;
}

void InstalledModsWidget::updateCounts() {
  const auto total = model->rowCount();
  int active = 0;
  for (int i = 0; i < total; ++i)
    active += model->at(i).record.enabled;
  counts->setText(tr("共 %1 个 · 启用 %2 · 禁用 %3")
                      .arg(total)
                      .arg(active)
                      .arg(total - active) +
                  (total == proxy->rowCount()
                       ? QString{}
                       : tr(" · 筛选出 %1 个").arg(proxy->rowCount())));
  empty->setVisible(proxy->rowCount() == 0);
  empty->setText(
      !manager ? tr("请先在实例库中双击选择一个实例。")
      : busy  ? tr("正在读取模组…")
      : total ? tr("没有匹配的模组")
              : tr("暂无模组，可拖入 JAR 文件"));
}

void InstalledModsWidget::updateActions() {
  const auto rows = selection();
  const bool ready = manager && !busy;
  const bool editable = ready && !rows.isEmpty() &&
                        std::ranges::none_of(rows, [](const auto &item) {
                          return item.storage == ModStorage::Unknown;
                        });
  counts->setVisible(rows.isEmpty() && model->rowCount() > 0);
  selectedCount->setVisible(!rows.isEmpty());
  selectedCount->setText(tr("已选 %1 项").arg(rows.size()));
  for (auto *button : {preview, enable, disable, details, remove})
    button->setVisible(!rows.isEmpty());
  table->setEnabled(ready);
  preview->setEnabled(editable);
  enable->setEnabled(editable &&
                     std::ranges::any_of(rows, [](const auto &item) {
                       return !item.record.enabled;
                     }));
  disable->setEnabled(editable &&
                      std::ranges::any_of(rows, [](const auto &item) {
                        return item.record.enabled;
                      }));
  remove->setEnabled(editable);
  details->setEnabled(ready && rows.size() == 1);
  add->setEnabled(ready);
  download->setEnabled(ready);
  updates->setEnabled(ready);
  refresh->setEnabled(ready);
}

void InstalledModsWidget::run(Action action, QList<InstalledModInfo> rows,
                              QStringList paths, bool previewOnly) {
  if (!manager || busy)
    return;
  const auto current = generation;
  if (action != Action::Scan && action != Action::Import) {
    rows.removeIf([&](const auto &row) {
      return (action == Action::Enable && row.record.enabled) ||
             (action == Action::Disable && !row.record.enabled);
    });
    if (rows.isEmpty())
      return;
    QStringList files, warnings;
    QSet<QString> enabling;
    for (const auto &row : std::as_const(rows)) {
      if (row.storage == ModStorage::Unknown) {
        status->setText(tr("无法确认所选文件是否与共享资源库共用。请刷新后重试。"));
        return;
      }
      files.append(QDir::toNativeSeparators(row.absolutePath));
      if (!row.record.enabled && action != Action::Uninstall) {
        for (const auto &warning : row.warnings)
          warnings.append(row.record.fileName + " · " + warning);
        for (const auto &id : row.record.modIds) {
          if (enabling.contains(id))
            warnings.append(tr("所选文件含有相同的模组 ID（%1）").arg(id));
          enabling.insert(id);
        }
      }
    }
    if (!previewOnly && action == Action::Uninstall &&
        !confirm(this, tr("卸载模组"),
                 tr("从当前实例卸载所选的 %1 个模组文件？本地文件会被删除，"
                    "共享文件只会移除本实例的链接。若影响其他模组，确认前仍可取消。")
                     .arg(rows.size()),
                 files))
      return;
    if (!previewOnly && !warnings.isEmpty() &&
        !confirm(this, tr("检查模组兼容性"),
                 tr("以下模组可能不兼容，仍要启用吗？"), warnings,
                 action == Action::Toggle ? tr("仍然切换") : tr("仍然启用")))
      return;
  }
  if (current != generation || busy)
    return;
  busy = true;
  updateActions();
  updateCounts();
  status->setToolTip({});
  const bool removesActive = action == Action::Uninstall &&
                             std::ranges::any_of(rows, [](const auto &row) {
                               return row.record.enabled;
                             });
  if (previewOnly || removesActive || action == Action::Toggle ||
      action == Action::Disable || action == Action::Enable) {
    checkDependencies(action, std::move(rows), previewOnly);
    return;
  }
  apply(action, std::move(rows), std::move(paths));
}

void InstalledModsWidget::checkDependencies(Action action,
                                            QList<InstalledModInfo> rows,
                                            bool previewOnly) {
  using Report = ModDependencyAudit::Report;
  const auto current = generation;
  auditStop = std::stop_source{};
  const auto stop = auditStop.get_token();
  cancelCheck->setEnabled(true);
  cancelCheck->show();
  status->setText(tr("正在检查本地模组依赖…"));
  (void)QtConcurrent::run([service = *manager, action, rows, stop,
                           trusted = trustedReleases] {
    return ModDependencyAudit::inspect(service, action, rows, trusted, stop);
  })
      .then(this, [this, current, action, rows, stop,
                   previewOnly](std::expected<Report, QString> result) {
        if (current != generation)
          return;
        cancelCheck->hide();
        if (stop.stop_requested() || !isVisible() || refreshPending)
          return finishCheck(tr("已取消依赖检查，未修改文件。"));
        if (!result)
          return finishCheck(result.error());
        auto audit = std::make_shared<Report>(std::move(*result));
        if (!previewOnly && audit->changes.isEmpty())
          return apply(action, rows, {}, audit);

        status->setText(tr("请检查这些更改会影响哪些模组。"));
        dependencyPreview = ModDependencyPreview::create(this, *audit, action,
                                                         rows, previewOnly);
        connect(dependencyPreview, &QDialog::finished, this,
                [this, current, action, rows, previewOnly, audit](int choice) {
                  if (current != generation)
                    return;
                  dependencyPreview.clear();
                  if (previewOnly || choice != QDialog::Accepted ||
                      !isVisible() || refreshPending)
                    return finishCheck(tr("未修改任何模组文件。"));
                  apply(action, rows, {}, audit);
                });
        dependencyPreview->open();
      });
}

void InstalledModsWidget::finishCheck(const QString &message) {
  busy = false;
  updateActions();
  updateCounts();
  status->setText(message);
  if (refreshPending) {
    refreshPending = false;
    run(Action::Scan);
  }
}

void InstalledModsWidget::apply(
    Action action, QList<InstalledModInfo> rows, QStringList paths,
    std::shared_ptr<const ModDependencyAudit::Report> audit) {
  const auto current = generation;
  status->setText(action == Action::Scan ? tr("正在扫描模组目录…")
                                         : tr("正在处理所选模组…"));

  const bool disables = action == Action::Disable || action == Action::Uninstall ||
      (action == Action::Toggle && std::ranges::any_of(rows, [](const auto &row) {
        return row.record.enabled;
      }));
  const auto protect = action == Action::Import ? protection.install :
                       disables ? protection.disable : ModWriteGuard{};
  pendingWrite = std::make_shared<std::atomic_bool>(false);
  (void)QtConcurrent::run([original = *manager, action, rows = std::move(rows),
                           game = instance, protect, stop = pendingWrite,
                           audit, paths = std::move(paths)] {
    auto service = original;
    if (action == Action::Scan) return service.apply(action);
    auto reservation = InstanceModLock::acquire(game);
    if (!reservation)
      return InstanceModManager::Update{service.list(), {reservation.error()}};
    if (auto held = service.reserve(*reservation); !held)
      return InstanceModManager::Update{service.list(), {held.error()}};
    if (audit) {
      if (auto refreshed = service.refresh(); !refreshed)
        return InstanceModManager::Update{service.list(), {refreshed.error()}};
      auto now = service.list();
      if (!audit->stillCurrent(now))
        return InstanceModManager::Update{
            std::move(now), {tr("预览后模组列表已变化，请重新选择并检查。")}};
    }
    if (protect) {
      if (auto saved = protect(game, *reservation, stop); !saved)
        return InstanceModManager::Update{service.list(), {saved.error()}};
    }
    if (stop->load())
      return InstanceModManager::Update{service.list(), {tr("操作已取消，未修改模组。")}};
    return service.apply(action, rows, paths);
  }).then(this, [this, current, action](InstanceModManager::Update result) {
    if (current != generation)
      return;
    pendingWrite.reset();
    busy = false;
    model->replace(std::move(result.items));
    updateCounts();
    updateActions();
    if (!result.errors.isEmpty()) {
      status->setText(tr("已完成 %1 项，遇到 %2 个错误。首个错误：%3")
                          .arg(result.completed)
                          .arg(result.errors.size())
                          .arg(result.errors.first()));
      status->setToolTip(Qt::convertFromPlainText(result.errors.join('\n')));
    } else {
      status->setToolTip({});
      QString message;
      switch (action) {
      case Action::Scan:
        if (model->rowCount())
          message = tr("双击查看详情 · 空格切换启用状态 · Delete 卸载");
        break;
      case Action::Import:
        message = tr("已导入 %1 个模组。").arg(result.completed);
        break;
      case Action::Enable:
        message = tr("已启用 %1 个模组。").arg(result.completed);
        break;
      case Action::Disable:
        message = tr("已禁用 %1 个模组。").arg(result.completed);
        break;
      case Action::Toggle:
        message = tr("已切换 %1 个模组的启用状态。").arg(result.completed);
        break;
      case Action::Uninstall:
        message = tr("已卸载 %1 个模组。").arg(result.completed);
        break;
      }
      status->setText(message);
    }
    if (refreshPending) {
      refreshPending = false;
      run(Action::Scan);
    }
  });
}

void InstalledModsWidget::importFiles(const QStringList &paths) {
  if (paths.isEmpty() || !manager || busy)
    return;
  const auto current = generation;
  busy = true;
  updateActions();
  status->setText(tr("正在检查本地模组…"));
  (void)QtConcurrent::run([service = *manager, paths] {
    return service.importWarnings(paths);
  }).then(this, [this, current, paths](QStringList warnings) {
    if (current != generation)
      return;
    busy = false;
    updateActions();
    const auto text =
        tr("将向当前实例复制并启用 %1 个模组文件。模组可以在游戏中执行代码，请只添加可信文件。")
            .arg(paths.size());
    QStringList displayFiles = warnings;
    for (const auto &path : paths)
      displayFiles.append(QDir::toNativeSeparators(path));
    const bool accepted =
        isVisible() &&
        confirm(this, tr("添加本地模组"),
                warnings.isEmpty()
                    ? text
                    : text +
                          tr("\n发现 %1 条兼容性警告。").arg(warnings.size()),
                displayFiles);
    if (current != generation)
      return;
    if (accepted)
      run(Action::Import, {}, paths);
    else
      status->setText(tr("已取消添加模组。"));
  });
}

void InstalledModsWidget::dragEnterEvent(QDragEnterEvent *event) {
  if (!busy && manager && !localJars(event->mimeData()).isEmpty() &&
      event->possibleActions().testFlag(Qt::CopyAction)) {
    event->setDropAction(Qt::CopyAction);
    event->accept();
  }
}

void InstalledModsWidget::dropEvent(QDropEvent *event) {
  const auto paths = localJars(event->mimeData());
  if (busy || !manager || paths.isEmpty() ||
      !event->possibleActions().testFlag(Qt::CopyAction))
    return;
  event->setDropAction(Qt::CopyAction);
  event->accept();
  importFiles(paths);
}

void InstalledModsWidget::contextMenu(const QPoint &position) {
  const auto index = table->indexAt(position);
  if (!index.isValid() || busy)
    return;
  if (!table->selectionModel()->isRowSelected(index.row()))
    table->selectRow(index.row());
  const auto rows = selection();
  if (rows.isEmpty())
    return;
  const auto current = generation;
  QMenu menu(this);
  auto forward = [&](QPushButton *button) {
    auto *action = menu.addAction(button->text());
    action->setEnabled(button->isEnabled());
    connect(action, &QAction::triggered, this, [this, button, current] {
      if (current == generation)
        button->click();
    });
  };
  auto *previews = menu.addMenu(tr("预览依赖变化"));
  previews->setObjectName("modDependencyPreviewMenu");
  previews->setEnabled(preview->isEnabled());
  auto offerPreview = [&](Action action, const QString &text, bool available) {
    auto *item = previews->addAction(text, this, [this, current, action, rows] {
      if (current == generation)
        run(action, rows, {}, true);
    });
    item->setEnabled(available);
  };
  offerPreview(Action::Disable, tr("禁用所选"), disable->isEnabled());
  offerPreview(Action::Uninstall, tr("卸载所选"), remove->isEnabled());
  offerPreview(Action::Enable, tr("启用所选"), enable->isEnabled());
  offerPreview(Action::Toggle, tr("切换启用状态"), true);
  forward(enable);
  forward(disable);
  forward(updates);
  menu.addSeparator();
  if (rows.size() == 1) {
    const auto &item = rows.first();
    forward(details);
    menu.addAction(tr("打开文件所在目录"), this, [path = item.absolutePath] {
      QDesktopServices::openUrl(
          QUrl::fromLocalFile(QFileInfo(path).absolutePath()));
    });
    auto *copyIds =
        menu.addAction(tr("复制模组 ID"), this, [ids = item.record.modIds] {
          zml::copyTextToClipboard(ids.join('\n'));
        });
    copyIds->setEnabled(!item.record.modIds.isEmpty());
    menu.addAction(tr("复制文件路径"), this, [path = item.absolutePath] {
      zml::copyTextToClipboard(QDir::toNativeSeparators(path));
    });
    static const QRegularExpression projectId(
        QStringLiteral("\\A[a-zA-Z0-9_-]+\\z"));
    if (item.record.sourceId == "modrinth" &&
        projectId.match(item.record.projectId).hasMatch())
      menu.addAction(
          tr("打开 Modrinth 项目"), this, [id = item.record.projectId] {
            QDesktopServices::openUrl(QUrl("https://modrinth.com/mod/" + id));
          });
    menu.addSeparator();
  }
  forward(remove);
  menu.exec(table->viewport()->mapToGlobal(position));
}

void InstalledModsWidget::showDetails(const InstalledModInfo &item) {
  QDialog dialog(this);
  dialog.setWindowTitle(tr("模组详情"));
  dialog.resize(550, 410);
  auto *layout = new QVBoxLayout(&dialog);
  const auto &rec = item.record;
  QStringList lines;
  auto field = [&](const QString &name, const QString &value) {
    if (!value.isEmpty())
      lines.append(name + "  " + value);
  };
  field(tr("名称"), rec.displayName);
  field(tr("文件"), rec.fileName);
  field(tr("状态"), rec.enabled ? tr("已启用") : tr("已禁用"));
  field(tr("版本"), rec.version);
  field(tr("加载器"), zml::loaderDisplayName(rec.loader));
  field(tr("模组 ID"), rec.modIds.join(", "));
  field(tr("来源"), InstalledModsModel::sourceLabel(rec));
  field(tr("项目 ID"), rec.projectId);
  field(tr("版本 ID"), rec.releaseId);
  field(tr("存储方式"), InstalledModsModel::storageLabel(item.storage));
  if (item.references)
    field(tr("共享资源库以外的硬链接数"), QString::number(*item.references));
  field(tr("文件大小"), QLocale().formattedDataSize(rec.fileSize));
  field(tr("路径"), QDir::toNativeSeparators(item.absolutePath));
  if (!item.warnings.isEmpty())
    lines << "" << item.warnings;
  auto *text = new QPlainTextEdit(lines.join('\n'), &dialog);
  text->setReadOnly(true);
  layout->addWidget(text);
  auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
  buttons->button(QDialogButtonBox::Close)->setText(tr("关闭"));
  connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
  layout->addWidget(buttons);
  dialog.exec();
}
