#include "Gui/InstalledModsWidget.hpp"
#include "Gui/InstalledModsModel.hpp"
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QDragEnterEvent>
#include <QFileDialog>
#include <QHeaderView>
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
             const QStringList &files) {
  QMessageBox box(QMessageBox::Warning, title, {},
                  QMessageBox::Ok | QMessageBox::Cancel, parent);
  box.setTextFormat(Qt::PlainText);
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
  layout->setSpacing(10);
  auto *toolbar = new QHBoxLayout;
  auto button = [this](const QString &text, const char *name) {
    auto *b = new QPushButton(text, this);
    b->setObjectName(name);
    return b;
  };
  add = button(tr("添加本地…"), "importLocalMods");
  download = button(tr("下载模组"), "downloadMods");
  auto *open = button(tr("打开目录"), "openModsDirectory");
  refresh = button(tr("刷新"), "refreshInstalledMods");
  toolbar->addWidget(add);
  toolbar->addWidget(download);
  toolbar->addWidget(open);
  toolbar->addStretch();
  toolbar->addWidget(refresh);
  layout->addLayout(toolbar);

  auto *filters = new QHBoxLayout;
  search = new QLineEdit(this);
  search->setObjectName("installedModsSearch");
  search->setClearButtonEnabled(true);
  search->setPlaceholderText(tr("搜索名称、Mod ID 或文件名"));
  filter = new QComboBox(this);
  filter->setObjectName("installedModsFilter");
  filter->addItems({tr("全部模组"), tr("已启用"), tr("已禁用"), tr("有警告")});
  filters->addWidget(search, 1);
  filters->addWidget(filter);
  layout->addLayout(filters);

  model = new InstalledModsModel(this);
  auto *filtered = new ModFilterModel(this);
  proxy = filtered;
  proxy->setSourceModel(model);
  proxy->setSortCaseSensitivity(Qt::CaseInsensitive);
  proxy->setFilterCaseSensitivity(Qt::CaseInsensitive);
  proxy->setFilterRole(InstalledModsModel::SearchRole);
  table = new QTableView(this);
  table->setObjectName("installedModsTable");
  table->setModel(proxy);
  table->setSelectionBehavior(QAbstractItemView::SelectRows);
  table->setSelectionMode(QAbstractItemView::ExtendedSelection);
  table->setEditTriggers(QAbstractItemView::NoEditTriggers);
  table->setAlternatingRowColors(true);
  table->setShowGrid(false);
  table->setWordWrap(false);
  table->verticalHeader()->hide();
  table->verticalHeader()->setDefaultSectionSize(34);
  table->setSortingEnabled(true);
  table->sortByColumn(InstalledModsModel::Name, Qt::AscendingOrder);
  table->horizontalHeader()->setHighlightSections(false);
  table->horizontalHeader()->setMinimumSectionSize(65);
  table->setColumnWidth(InstalledModsModel::State, 78);
  table->setColumnWidth(InstalledModsModel::Version, 105);
  table->setColumnWidth(InstalledModsModel::Loader, 90);
  table->setColumnWidth(InstalledModsModel::Source, 86);
  table->horizontalHeader()->setSectionResizeMode(InstalledModsModel::Name,
                                                  QHeaderView::Stretch);
  table->horizontalHeader()->setSectionResizeMode(InstalledModsModel::File,
                                                  QHeaderView::Stretch);
  table->setContextMenuPolicy(Qt::CustomContextMenu);
  auto *overlay = new QVBoxLayout(table->viewport());
  empty = new QLabel(table->viewport());
  empty->setAlignment(Qt::AlignCenter);
  empty->setAttribute(Qt::WA_TransparentForMouseEvents);
  overlay->addWidget(empty);
  layout->addWidget(table, 1);

  auto *actions = new QHBoxLayout;
  counts = new QLabel(this);
  actions->addWidget(counts, 1);
  enable = button(tr("启用"), "enableMods");
  disable = button(tr("禁用"), "disableMods");
  details = button(tr("详情"), "showModDetails");
  remove = button(tr("卸载"), "uninstallMods");
  for (auto *b : {enable, disable, details, remove})
    actions->addWidget(b);
  layout->addLayout(actions);
  status = new QLabel(this);
  status->setObjectName("installedModsStatus");
  status->setTextFormat(Qt::PlainText);
  status->setWordWrap(true);
  layout->addWidget(status);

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
            if (index.column() != InstalledModsModel::State)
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
        this, tr("添加本地模组"), {}, tr("Java 归档 (*.jar *.JAR)"));
    if (current == generation)
      importFiles(files);
  });
  connect(open, &QPushButton::clicked, this, [this] {
    const auto mods = instanceModDirectory(instance, true);
    if (manager && !QDesktopServices::openUrl(QUrl::fromLocalFile(
                       (mods.exists() ? mods : instance).absolutePath())))
      status->setText(tr("无法打开实例目录。"));
  });
  connect(download, &QPushButton::clicked, this,
          [this] { emit downloadRequested(instance.absolutePath()); });
  connect(refresh, &QPushButton::clicked, this, [this] { run(Action::Scan); });
  new QShortcut(
      QKeySequence::Find, this,
      [this] {
        search->setFocus();
        search->selectAll();
      },
      Qt::WidgetWithChildrenShortcut);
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

void InstalledModsWidget::clearInstance() {
  ++generation;
  manager.reset();
  busy = refreshPending = false;
  model->replace({});
  status->clear();
  search->clear();
  filter->setCurrentIndex(0);
  updateCounts();
  updateActions();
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
  if (busy)
    refreshPending = true;
  else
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
      busy    ? tr("正在读取模组…")
      : total ? tr("没有匹配的模组")
              : tr("这个实例还没有模组\n可拖入本地 JAR，或点击“下载模组”"));
}

void InstalledModsWidget::updateActions() {
  const auto rows = selection();
  const bool ready = manager && !busy;
  const bool editable = ready && !rows.isEmpty() &&
                        std::ranges::none_of(rows, [](const auto &item) {
                          return item.storage == ModStorage::Unknown;
                        });
  table->setEnabled(ready);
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
  refresh->setEnabled(ready);
}

void InstalledModsWidget::run(Action action, QList<InstalledModInfo> rows,
                              QStringList paths) {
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
        status->setText(tr("文件身份无法确认，请刷新后重试。"));
        return;
      }
      files.append(row.absolutePath);
      if (!row.record.enabled && action != Action::Uninstall) {
        for (const auto &warning : row.warnings)
          warnings.append(row.record.fileName + " · " + warning);
        for (const auto &id : row.record.modIds) {
          if (enabling.contains(id))
            warnings.append(tr("所选文件包含重复 Mod ID %1").arg(id));
          enabling.insert(id);
        }
      }
    }
    if (action == Action::Uninstall &&
        !confirm(this, tr("卸载模组"),
                 tr("确定从当前实例卸载 %1 "
                    "个文件？本地文件将被删除，共享文件只移除本实例的链接。")
                     .arg(rows.size()),
                 files))
      return;
    if (!warnings.isEmpty() &&
        !confirm(this, tr("检查模组兼容性"),
                 tr("以下文件可能不兼容。仍要继续启用吗？"), warnings))
      return;
  }
  if (current != generation || busy)
    return;
  busy = true;
  updateActions();
  updateCounts();
  status->setText(action == Action::Scan ? tr("正在扫描模组目录…")
                                         : tr("正在更新模组…"));

  (void)QtConcurrent::run([service = *manager, action, rows = std::move(rows),
                           paths = std::move(paths)] {
    return service.apply(action, rows, paths);
  }).then(this, [this, current, action](InstanceModManager::Update result) {
    if (current != generation)
      return;
    busy = false;
    model->replace(std::move(result.items));
    updateCounts();
    updateActions();
    if (!result.errors.isEmpty()) {
      status->setText(tr("已完成 %1 项 · %2 条错误 · %3")
                          .arg(result.completed)
                          .arg(result.errors.size())
                          .arg(result.errors.first()));
      status->setToolTip(
          result.errors.join('\n').toHtmlEscaped().replace('\n', "<br>"));
    } else {
      status->setToolTip({});
      status->setText(action == Action::Scan
                          ? tr("双击查看详情 · 空格切换状态 · Delete 卸载")
                          : tr("已更新 %1 个模组文件。").arg(result.completed));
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
        tr("将 %1 个 JAR "
           "复制到当前实例并启用。模组会在游戏中执行代码，请只添加可信文件。")
            .arg(paths.size());
    const bool accepted =
        isVisible() &&
        confirm(this, tr("添加本地模组"),
                warnings.isEmpty()
                    ? text
                    : text +
                          tr("\n发现 %1 条兼容性警告。").arg(warnings.size()),
                warnings + paths);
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
  forward(enable);
  forward(disable);
  menu.addSeparator();
  if (rows.size() == 1) {
    const auto &item = rows.first();
    forward(details);
    menu.addAction(tr("打开文件所在目录"), this, [path = item.absolutePath] {
      QDesktopServices::openUrl(
          QUrl::fromLocalFile(QFileInfo(path).absolutePath()));
    });
    auto *copyIds =
        menu.addAction(tr("复制 Mod ID"), this, [ids = item.record.modIds] {
          QApplication::clipboard()->setText(ids.join('\n'));
        });
    copyIds->setEnabled(!item.record.modIds.isEmpty());
    menu.addAction(tr("复制文件路径"), this, [path = item.absolutePath] {
      QApplication::clipboard()->setText(QDir::toNativeSeparators(path));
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
  field(tr("加载器"), rec.loader);
  field(tr("Mod ID"), rec.modIds.join(", "));
  field(tr("来源"), InstalledModsModel::sourceLabel(rec));
  field(tr("项目 ID"), rec.projectId);
  field(tr("发布 ID"), rec.releaseId);
  field(tr("存储方式"), InstalledModsModel::storageLabel(item.storage));
  if (item.references)
    field(tr("库外硬链接数"), QString::number(*item.references));
  field(tr("文件大小"), QLocale().formattedDataSize(rec.fileSize));
  field(tr("路径"), QDir::toNativeSeparators(item.absolutePath));
  if (!item.warnings.isEmpty())
    lines << "" << item.warnings;
  auto *text = new QPlainTextEdit(lines.join('\n'), &dialog);
  text->setReadOnly(true);
  layout->addWidget(text);
  auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
  connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
  layout->addWidget(buttons);
  dialog.exec();
}
