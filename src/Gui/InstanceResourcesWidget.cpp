#include "LauncherSpacing_p.hpp"
#include "Gui/InstanceResourcesWidget.hpp"
#include "CardStrip_p.hpp"
#include "GameInstance/InstanceLifecycle.hpp"
#include "InstalledCards_p.hpp"
#include "InstalledIconLoader_p.hpp"
#include <QComboBox>
#include <QDesktopServices>
#include <QFileDialog>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QShortcut>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QTableWidget>
#include <QTextDocument>
#include <QVBoxLayout>
#include <QtConcurrentRun>

InstanceResourcesWidget::InstanceResourcesWidget(ResourceKind kind, QWidget *parent)
    : QWidget(parent), kind(kind),
      worldPicker(new QComboBox(this)), search(new QLineEdit(this)),
      table(new QTableWidget(this)),
      icons(new InstalledIconLoader(table->model())),
      empty(new QLabel(table->viewport())), hint(new QLabel(this)),
      status(new QLabel(this)), add(new QPushButton(tr("导入本地 ZIP…"), this)),
      download(new QPushButton(tr("下载资源"), this)),
      toggle(new QPushButton(tr("禁用"), this)),
      remove(new QPushButton(tr("卸载"), this)),
      open(new QPushButton(tr("打开所在文件夹"), this)),
      reload(new QPushButton(tr("刷新资源列表"), this)) {
  setObjectName("instanceResources");
  auto *layout = new QVBoxLayout(this);
  layout->setSpacing(LauncherSpacing::gap);
  auto *toolbar = new QHBoxLayout;
  add->setObjectName("instanceResourceImport");
  download->setObjectName("instanceResourceDownload");
  download->setProperty("primary", true);
  open->setObjectName("instanceResourceOpen");
  reload->setObjectName("instanceResourceRefresh");
  InstalledCards::iconButton(open, LauncherIcon::Folder);
  InstalledCards::iconButton(reload, LauncherIcon::Refresh);
  toolbar->addWidget(download);
  toolbar->addWidget(add);
  if (kind == ResourceKind::World) {
    backup = new QPushButton(tr("备份存档"), this);
    backup->setObjectName("instanceResourceBackup");
    backup->setToolTip(tr("复制所选存档并在副本名中加上时间。原存档不变，副本默认禁用。"));
    toolbar->addWidget(backup);
    connect(backup, &QPushButton::clicked, this, [this] {
      const auto *row = selected();
      if (!row || !row->directory || !row->identity || busy)
        return;
      run([record = *row](const InstanceResources &manager) {
        return zml::lifecycle::backupDisabledWorld(manager.instance(), record.name,
                                                   record.enabled, *record.identity)
            .transform([](const QString &name) { return tr("已创建备份「%1」。启用后即可在游戏中打开副本。").arg(name); });
      });
    });
  }
  toolbar->addStretch();
  toolbar->addWidget(open);
  toolbar->addWidget(reload);
  auto *tools = new QVBoxLayout;
  tools->addLayout(toolbar);

  auto *filters = new QHBoxLayout;
  worldPicker->setObjectName("instanceResourceWorld");
  worldPicker->setAccessibleName(tr("目标存档"));
  worldPicker->setPlaceholderText(tr("选择存档"));
  worldPicker->setSizeAdjustPolicy(
      QComboBox::AdjustToMinimumContentsLengthWithIcon);
  worldPicker->setMinimumContentsLength(8);
  worldPicker->hide();
  search->setObjectName("instanceResourceSearch");
  search->setAccessibleName(tr("搜索已安装资源"));
  search->setPlaceholderText(tr("按文件名筛选"));
  search->setClearButtonEnabled(true);
  new QShortcut(QKeySequence::Find, this, [this] {
    search->setFocus();
    search->selectAll();
  });
  filters->addWidget(search, 1);
  tools->addLayout(filters);
  layout->addWidget(cardStrip(tools));
  layout->addWidget(worldPicker);

  table->setObjectName("instanceResourcesTable");
  table->setAccessibleName(tr("已安装资源"));
  table->setColumnCount(3);
  table->setHorizontalHeaderLabels({tr("名称"), tr("状态"), tr("存储方式")});
  table->setEditTriggers(QAbstractItemView::NoEditTriggers);
  table->setSelectionBehavior(QAbstractItemView::SelectRows);
  table->setSelectionMode(QAbstractItemView::SingleSelection);
  new InstalledCards::Delegate(
      table, 0, 1,
      [this](const QModelIndex &index) {
        const auto &item = rows.at(index.data(Qt::UserRole).toInt());
        const auto image = icons->get(
            index, {item.path, item.identity, item.size, item.modified},
            [manager = *resources, item] {
              for (const auto &bytes : manager.icons(item)) {
                auto image = InstalledIconLoader::decode(bytes);
                if (!image.isNull())
                  return image;
              }
              return QImage{};
            });
        const auto kind = InstanceResources::label(item.target.kind);
        const auto storage = index.siblingAtColumn(2).data().toString();
        QStringList summary{kind};
        if (!item.target.world.isEmpty())
          summary << item.target.world;
        if (item.cacheOnly())
          summary << item.archive;
        else
          summary << storage;
        if (!item.directory)
          summary << QLocale().formattedDataSize(item.size);
        return InstalledCards::Content{
            image, item.cacheOnly() ? tr("仅剩安装包") : QString{},
            summary.join(QStringLiteral("  ·  ")), item.target.kind};
      },
      [this](const QModelIndex &state) {
        const int i = state.siblingAtColumn(0).data(Qt::UserRole).toInt();
        toggleResource(rows.at(i));
      });
  InstalledCards::addSorting(table, filters, "instanceResource", 0);
  auto *overlay = new QVBoxLayout(table->viewport());
  empty->setObjectName("instanceResourceEmpty");
  empty->setAlignment(Qt::AlignCenter);
  empty->setWordWrap(true);
  empty->setAttribute(Qt::WA_TransparentForMouseEvents);
  overlay->addWidget(empty, 0, Qt::AlignCenter);
  layout->addWidget(table, 1);

  auto *buttons = new QHBoxLayout;
  toggle->setObjectName("instanceResourceToggle");
  remove->setObjectName("instanceResourceRemove");
  buttons->addWidget(status, 1);
  buttons->addWidget(toggle);
  buttons->addWidget(remove);
  layout->addWidget(cardStrip(buttons));
  status->setTextFormat(Qt::PlainText);
  status->setWordWrap(true);
  status->setObjectName("instanceResourceStatus");
  status->setMinimumHeight(toggle->sizeHint().height());
  hint->setObjectName("instanceResourceHint");
  hint->setWordWrap(true);
  layout->addWidget(hint);
  new QShortcut(
      QKeySequence(Qt::Key_F5), this, [this] { reload->click(); },
      Qt::WidgetWithChildrenShortcut);
  new QShortcut(
      QKeySequence(Qt::Key_Space), table, [this] { toggle->click(); },
      Qt::WidgetShortcut);
  new QShortcut(
      QKeySequence(Qt::Key_Delete), table, [this] { remove->click(); },
      Qt::WidgetShortcut);

  connect(reload, &QPushButton::clicked, this, [this] { refresh(); });
  connect(worldPicker, &QComboBox::currentIndexChanged, this,
          [this] { refresh(false); });
  connect(search, &QLineEdit::textChanged, this, [this] { showRows(false); });
  connect(table, &QTableWidget::itemSelectionChanged, this,
          &InstanceResourcesWidget::updateActions);
  connect(download, &QPushButton::clicked, this, [this] {
    if (!resources || busy)
      return;
    const auto target = selectedTarget();
    emit downloadRequested(resources->instance().absolutePath(), target.kind,
                           target.world);
  });
  connect(add, &QPushButton::clicked, this, [this] {
    const auto path = QFileDialog::getOpenFileName(
        this, tr("选择可信的资源安装包"), {}, tr("ZIP 安装包 (*.zip)"));
    if (path.isEmpty())
      return;
    QString name;
    if (this->kind == ResourceKind::World) {
      bool ok = false;
      name = QInputDialog::getText(
                 this, tr("导入地图"), tr("新存档名称（不会覆盖已有存档）"),
                 QLineEdit::Normal, QFileInfo(path).completeBaseName(), &ok)
                 .trimmed();
      if (!ok || name.isEmpty())
        return;
    }
    importZip(path, name);
  });
  connect(open, &QPushButton::clicked, this, [this] {
    const auto *row = selected();
    if (!resources || !row)
      return;
    auto directory = InstanceResources::directory(resources->instance(),
                                                  row->target, row->enabled);
    if (!directory || !directory->exists() ||
        !QDesktopServices::openUrl(
            QUrl::fromLocalFile(directory->absolutePath())))
      status->setText(tr("无法打开目录，请刷新后重试。"));
  });
  connect(toggle, &QPushButton::clicked, this, [this] {
    if (const auto *row = selected())
      toggleResource(*row);
  });
  connect(remove, &QPushButton::clicked, this, [this] {
    const auto *row = selected();
    if (!row || busy)
      return;
    const auto record = *row;
    const bool map = record.target.kind == ResourceKind::World;
    const auto text =
        map ? tr("移除「%1」的安装包缓存？保留已解压的存档与游戏进度。")
                  .arg(record.name)
            : tr("从当前实例移除「%1」？这会删除此实例的 ZIP 文件。")
                  .arg(record.name);
    QMessageBox box(QMessageBox::Warning, tr("确认移除"), text,
                    QMessageBox::Yes | QMessageBox::Cancel, this);
    box.setTextFormat(Qt::PlainText);
    box.button(QMessageBox::Yes)->setText(map ? tr("移除缓存") : tr("移除资源"));
    box.button(QMessageBox::Cancel)->setText(tr("取消"));
    box.setDefaultButton(QMessageBox::Cancel);
    if (box.exec() != QMessageBox::Yes)
      return;
    run([record, map](const InstanceResources &manager) {
      return manager.change(record, InstanceResources::Action::Remove).transform([map] {
        return map ? tr("已移除地图的安装包缓存。") : tr("已卸载资源。");
      });
    });
  });
  updateActions();
}

void InstanceResourcesWidget::toggleResource(const InstalledResource &item) {
  if (busy || item.cacheOnly())
    return;
  run([item](const InstanceResources &manager) {
    return manager.change(item, InstanceResources::Action::Toggle).transform([&] {
      return item.enabled ? tr("已禁用。文件已保留，游戏不会加载它。") : tr("已启用。文件已放回游戏目录。");
    });
  });
}

void InstanceResourcesWidget::setInstance(const QDir &game,
                                          ModLibrary library) {
  if (!resources || resources->instance() != game) {
    QSignalBlocker blocker(worldPicker);
    worldPicker->clear();
  }
  resources.emplace(game, std::move(library));
  rows.clear();
  status->clear();
  showRows();
  if (isVisible())
    refresh();
}

void InstanceResourcesWidget::clearInstance() {
  resources.reset();
  worldPicker->clear();
  rows.clear();
  showRows();
  status->clear();
}

void InstanceResourcesWidget::refreshIfCurrent(const QString &gameDirectory) {
  if (resources && resources->instance().absolutePath() == gameDirectory &&
      isVisible())
    refresh();
}

void InstanceResourcesWidget::showEvent(QShowEvent *event) {
  QWidget::showEvent(event);
  refresh();
}

ResourceTarget InstanceResourcesWidget::selectedTarget() const {
  return {kind, kind == ResourceKind::DataPack ? worldPicker->currentText()
                                               : QString{}};
}

const InstalledResource *InstanceResourcesWidget::selected() const {
  const auto *item = table->item(table->currentRow(), 0);
  if (!item || !item->isSelected())
    return nullptr;
  const auto index = item->data(Qt::UserRole).toInt();
  return index >= 0 && index < rows.size() ? &rows.at(index) : nullptr;
}

void InstanceResourcesWidget::refresh(bool reloadWorlds) {
  if (busy) {
    refreshPending = true;
    return;
  }
  if (!resources)
    return;
  const bool data = kind == ResourceKind::DataPack;
  worldPicker->setVisible(data);
  if (data && reloadWorlds) {
    const QSignalBlocker block(worldPicker);
    const auto prior = worldPicker->currentText();
    worldPicker->clear();
    worldPicker->addItems(InstanceResources::worlds(resources->instance()));
    worldPicker->setCurrentIndex(worldPicker->findText(prior));
  }
  if (kind == ResourceKind::World)
    hint->setText(tr("禁用的存档不会显示在游戏中。备份会创建一个默认禁用的副本，启用副本后即可在游戏中打开。"));
  else if (data)
    hint->setText(tr(
        "数据包只对所选存档生效。请仅导入可信内容。"));
  else
    hint->setText(tr(
        "启用后还需在游戏内选择。共享 ZIP 可能被多个实例使用，请勿直接编辑。"));
  if (data && worldPicker->currentIndex() < 0) {
    rows.clear();
    showRows();
    status->setText(worldPicker->count()
                        ? tr("请选择一个存档。")
                        : tr("未找到存档。请先在游戏中创建世界，或在「地图」中导入存档。"));
    return;
  }
  run();
}

void InstanceResourcesWidget::importZip(const QString &path,
                                        const QString &mapName) {
  auto target = selectedTarget();
  if (target.kind == ResourceKind::World)
    target.world = mapName;
  run([path, target](const InstanceResources &manager) {
    return manager.importLocal(target, path).transform([&](const ResourceInstall &) {
      return tr("已导入 %1。").arg(QFileInfo(path).fileName());
    });
  });
}

void InstanceResourcesWidget::run(Change change) {
  if (!resources || busy)
    return;
  busy = true;
  updateActions();
  status->setText(change ? tr("正在校验并更新资源…") : tr("正在读取资源…"));
  const auto path = resources->instance().absolutePath();
  struct Result {
    QList<InstalledResource> items;
    QString error;
    QString success;
  };
  (void)QtConcurrent::run([manager = *resources, target = selectedTarget(),
                           change = std::move(change)] {
    Result result;
    if (change) {
      auto changed = change(manager);
      if (changed)
        result.success = *changed;
      else
        result.error = changed.error();
    }
    auto list = manager.list(target);
    if (list)
      result.items = std::move(*list);
    else if (result.error.isEmpty())
      result.error = list.error();
    return result;
  }).then(this, [this, path](Result result) {
    busy = false;
    if (refreshPending || !resources ||
        resources->instance().absolutePath() != path) {
      refreshPending = false;
      updateActions();
      if (resources)
        refresh();
      return;
    }
    rows = std::move(result.items);
    showRows();
    if (!result.error.isEmpty())
      status->setText(result.error);
    else if (!result.success.isEmpty())
      status->setText(result.success);
    else
      status->setText(rows.isEmpty() ? QString{} : tr("共 %1 项。").arg(rows.size()));
  });
}

void InstanceResourcesWidget::showRows(bool refreshIcons) {
  const QSignalBlocker block(table);
  icons->reset(refreshIcons);
  table->setSortingEnabled(false);
  table->setRowCount(0);
  for (int i = 0; i < rows.size(); ++i) {
    const auto &item = rows.at(i);
    if (!item.name.contains(search->text().trimmed(), Qt::CaseInsensitive))
      continue;
    const int row = table->rowCount();
    table->insertRow(row);
    auto *name = new QTableWidgetItem(item.name);
    name->setData(Qt::UserRole, i);
    name->setToolTip(Qt::convertFromPlainText(QDir::toNativeSeparators(item.path)));
    table->setItem(row, 0, name);
    auto *state = new QTableWidgetItem(item.cacheOnly() ? tr("仅剩安装包")
                                       : item.enabled   ? tr("已启用")
                                                        : tr("已禁用"));
    if (item.cacheOnly())
      state->setFlags(state->flags() & ~Qt::ItemIsUserCheckable);
    else
      state->setCheckState(item.enabled ? Qt::Checked : Qt::Unchecked);
    table->setItem(row, 1, state);
    const QString storage = item.cacheOnly() ? tr("地图 ZIP")
                            : !item.archive.isEmpty()
                                ? tr("独立世界 · 已缓存安装包")
                            : item.directory              ? tr("文件夹")
                            : item.libraryEntry.isEmpty() ? tr("本地 ZIP")
                                                          : tr("共享资源库中的 ZIP");
    name->setData(Qt::AccessibleTextRole,
                  QStringList{item.name, state->text(), storage}.join(", "));
    table->setItem(row, 2, new QTableWidgetItem(storage));
  }
  table->setSortingEnabled(true);
  updateActions();
}

void InstanceResourcesWidget::updateActions() {
  const auto *row = selected();
  const bool ready = resources && !busy;
  const bool available = ready && (kind != ResourceKind::DataPack ||
                                   worldPicker->currentIndex() >= 0);
  empty->setVisible(!resources || (table->rowCount() == 0 && available));
  hint->setVisible(available && (kind == ResourceKind::DataPack || table->rowCount() > 0));
  empty->setText(!resources ? tr("请先在实例库中双击选择一个实例。")
                 : rows.isEmpty() ? tr("暂无资源，可下载或导入本地 ZIP")
                                  : tr("没有匹配的资源"));
  toggle->setVisible(row && !row->cacheOnly());
  remove->setVisible(row && (!row->directory || !row->archive.isEmpty()));
  worldPicker->setEnabled(ready && worldPicker->count());
  reload->setEnabled(ready);
  table->setEnabled(ready);
  download->setEnabled(available);
  add->setEnabled(available);
  if (backup)
    backup->setEnabled(ready && row && row->directory && row->identity.has_value());
  toggle->setText(row && !row->enabled ? tr("启用") : tr("禁用"));
  toggle->setEnabled(ready && row && !row->cacheOnly());
  remove->setText(kind == ResourceKind::World ? tr("移除安装包缓存")
                                              : tr("卸载"));
  remove->setEnabled(ready && row &&
                     (!row->directory || !row->archive.isEmpty()));
  open->setEnabled(ready && row && !row->cacheOnly());
}
