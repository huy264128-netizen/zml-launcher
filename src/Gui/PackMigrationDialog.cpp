#include "Gui/PackMigrationDialog.hpp"
#include "InstallVersion/Modpack.hpp"
#include "Gui/CurseForgeSettings.hpp"
#include "InstallVersion/GameInstaller.hpp"
#include "InstallVersion/PackImport.hpp"
#include "ModSource/CurseForgeSource.hpp"
#include "ModUpdate/CurseForgeUpdates.hpp"
#include <QCoreApplication>
#include <QComboBox>
#include <QSignalBlocker>
#include <QTimer>

#include <QAbstractTableModel>
#include <QCheckBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QSortFilterProxyModel>
#include <QTabWidget>
#include <QTableView>
#include <QVBoxLayout>
#include <QtConcurrentRun>

namespace pm = PackMigration;
namespace {
QString action(pm::Kind kind) {
  switch (kind) {
  case pm::Kind::Added:
    return QObject::tr("新增");
  case pm::Kind::Removed:
    return QObject::tr("移除");
  case pm::Kind::Replaced:
    return QObject::tr("更替");
  case pm::Kind::Kept:
    return QObject::tr("保留");
  case pm::Kind::Omitted:
    return QObject::tr("跳过");
  }
  return {};
}

// 一个大包可能有数万条配置，按需读取可见行，避免为每个单元格创建控件。
class FileModel final : public QAbstractTableModel {
  Q_DECLARE_TR_FUNCTIONS(FileModel)
public:
  using QAbstractTableModel::QAbstractTableModel;
  void setFiles(QList<pm::Change> items) {
    beginResetModel();
    files = std::move(items);
    endResetModel();
  }
  int rowCount(const QModelIndex &parent = {}) const override {
    return parent.isValid() ? 0 : int(files.size());
  }
  int columnCount(const QModelIndex &parent = {}) const override {
    return parent.isValid() ? 0 : 5;
  }
  QVariant data(const QModelIndex &index, int role) const override {
    if (!index.isValid() ||
        (role != Qt::DisplayRole && role != Qt::ToolTipRole))
      return {};
    const auto &item = files.at(index.row());
    switch (index.column()) {
    case 0:
      return action(item.kind);
    case 1:
      return item.item;
    case 2:
      return item.before;
    case 3:
      return item.after;
    case 4:
      return item.reason;
    default:
      return {};
    }
  }
  QVariant headerData(int section, Qt::Orientation orientation,
                      int role) const override {
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole)
      return {};
    return QStringList{tr("变更"), tr("相对路径"), tr("原包摘要"),
                       tr("目标摘要"), tr("说明")}
        .value(section);
  }

private:
  QList<pm::Change> files;
};

QString overview(const pm::Preview &view) {
  QStringList lines;
  for (const auto &error : view.blockers)
    lines << QObject::tr("无法迁移 · ") + error;
  const auto from = view.previousRelease.isEmpty() ? QObject::tr("无版本记录")
                                                   : view.previousRelease;
  lines << QStringLiteral("%1 · %2    %3 → %4")
               .arg(view.source, view.packName, from, view.targetRelease)
        << QObject::tr("新实例 · %1").arg(view.request.newName) << QString{};
  for (const auto &change : view.dependencies) {
    const auto before =
        change.before.isEmpty() ? QStringLiteral("—") : change.before;
    const auto after =
        change.after.isEmpty() ? QStringLiteral("—") : change.after;
    lines << QStringLiteral("%1 %2    %3 → %4")
                 .arg(action(change.kind), change.item, before, after);
  }
  int added = 0, removed = 0, replaced = 0, kept = 0, omitted = 0;
  for (const auto &file : view.files) {
    switch (file.kind) {
    case pm::Kind::Added:
      ++added;
      break;
    case pm::Kind::Removed:
      ++removed;
      break;
    case pm::Kind::Replaced:
      ++replaced;
      break;
    case pm::Kind::Kept:
      ++kept;
      break;
    case pm::Kind::Omitted:
      ++omitted;
      break;
    }
  }
  lines << QString{}
        << QObject::tr("文件  新增 %1  移除 %2  更替 %3  保留 %4  跳过 %5")
               .arg(added)
               .arg(removed)
               .arg(replaced)
               .arg(kept)
               .arg(omitted)
        << QObject::tr("移除和跳过仅影响新副本。原实例和启动选择保持不变。")
        << QObject::tr("复制本地数据 %1，包含 %2 个存档文件。")
               .arg(QLocale().formattedDataSize(view.copyBytes))
               .arg(view.saveFiles)
        << QObject::tr("整合包最多下载 %1。目标环境按锁定版本复用或另行安装。")
               .arg(QLocale().formattedDataSize(view.downloadBytes))
        << QObject::tr("发布前为原实例保存配置版本。存档不在配置版本内。")
        << QString{} << QObject::tr("兼容性与注意事项");
  for (const auto &warning : view.warnings)
    lines << QStringLiteral("• ") + warning;
  return lines.join('\n');
}

bool confirm(QWidget *parent, const QString &title, const QString &text,
             const QString &label) {
  QMessageBox box(QMessageBox::Warning, title, {}, QMessageBox::Cancel, parent);
  box.setTextFormat(Qt::PlainText);
  box.setText(text);
  auto *accept = box.addButton(label, QMessageBox::AcceptRole);
  accept->setObjectName("confirmPackMigration");
  box.button(QMessageBox::Cancel)->setText(QObject::tr("取消"));
  box.setDefaultButton(QMessageBox::Cancel);
  box.setEscapeButton(QMessageBox::Cancel);
  box.exec();
  return box.clickedButton() == accept;
}

QLabel *plain(const QString &text) {
  auto *label = new QLabel(text);
  label->setTextFormat(Qt::PlainText);
  label->setWordWrap(true);
  label->setTextInteractionFlags(Qt::TextSelectableByMouse);
  return label;
}
} // namespace

PackMigrationDialog::PackMigrationDialog(DownloadManager &downloads,
                                         const DotMinecraft &root,
                                         const Instance &instance,
                                         QWidget *parent)
    : QDialog(parent), downloads(downloads), root(root),
      request{root.dotMinecraftDirectory,
              instance.directory,
              instance.versionAsInstance && instance.usingVersion
                  ? instance.usingVersion->spec
                  : instance.requiredVersion,
              {},
              true} {
  setObjectName("packMigrationDialog");
  setWindowTitle(tr("整合包跨版本迁移"));
  resize(860, 590);
  auto *layout = new QVBoxLayout(this);
  layout->setSpacing(10);
  auto *heading =
      plain(tr("从 %1 迁移到新实例").arg(request.instance.dirName()));
  auto font = heading->font();
  font.setBold(true);
  font.setPointSize(font.pointSize() + 2);
  heading->setFont(font);
  layout->addWidget(heading);
  layout->addWidget(
      plain(tr("保留原实例和已修改的配置。只启用目标包的模组，跨版本兼容性需自"
               "行验证。请先关闭游戏并备份重要存档。")));
  auto button = [this](const QString &text, const char *name) {
    auto *b = new QPushButton(text, this);
    b->setObjectName(name);
    b->setAutoDefault(false);
    return b;
  };
  auto *form = new QFormLayout;
  auto *fileRow = new QHBoxLayout;
  archive = new QLineEdit;
  archive->setObjectName("migrationArchive");
  archive->setPlaceholderText(tr("选择本地 Modrinth 整合包（.mrpack）"));
  choose = button(tr("选择文件…"), "migrationChoose");
  source = new QComboBox;
  source->setObjectName("migrationSource");
  source->setAccessibleName(tr("整合包来源"));
  source->addItems({"Modrinth", "CurseForge"});
  fileRow->addWidget(source);
  fileRow->addWidget(archive, 1);
  fileRow->addWidget(choose);
  form->addRow(tr("目标整合包"), fileRow);
  optionalFiles = new QCheckBox(tr("获取全部可选文件"));
  optionalFiles->setObjectName("migrationIncludeOptional");
  optionalFiles->hide();
  form->addRow(QString{}, optionalFiles);
  auto *nameRow = new QHBoxLayout;
  name = new QLineEdit(request.instance.dirName() + tr(" 迁移副本"));
  name->setObjectName("migrationName");
  saves = new QCheckBox(tr("复制存档（含禁用的世界）"));
  saves->setObjectName("migrationSaves");
  saves->setChecked(true);
  previewButton = button(tr("预览迁移"), "migrationPreview");
  nameRow->addWidget(name, 1);
  nameRow->addWidget(saves);
  nameRow->addWidget(previewButton);
  form->addRow(tr("新实例名称"), nameRow);
  layout->addLayout(form);

  tabs = new QTabWidget;
  summary = new QPlainTextEdit;
  summary->setObjectName("migrationSummary");
  summary->setReadOnly(true);
  summary->setPlaceholderText(tr(
      "选择可信整合包后预览。预览只读取本地文件，不会安装、联网或创建快照。"));
  tabs->addTab(summary, tr("迁移概览"));
  auto *files = new QWidget;
  auto *list = new QVBoxLayout(files);
  auto *filter = new QLineEdit;
  filter->setObjectName("migrationFilter");
  filter->setPlaceholderText(tr("按路径、操作或说明筛选"));
  filter->setClearButtonEnabled(true);
  auto *table = new QTableView;
  table->setObjectName("migrationChanges");
  table->setAlternatingRowColors(true);
  table->setSelectionBehavior(QAbstractItemView::SelectRows);
  table->setSelectionMode(QAbstractItemView::SingleSelection);
  table->verticalHeader()->hide();
  table->setWordWrap(false);
  auto *proxy = new QSortFilterProxyModel(table);
  auto *model = new FileModel(proxy);
  proxy->setSourceModel(model);
  proxy->setFilterKeyColumn(-1);
  proxy->setFilterCaseSensitivity(Qt::CaseInsensitive);
  table->setModel(proxy);
  table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
  table->setColumnWidth(0, 68);
  table->setColumnWidth(2, 115);
  table->setColumnWidth(3, 115);
  table->setColumnWidth(4, 190);
  connect(filter, &QLineEdit::textChanged, proxy,
          &QSortFilterProxyModel::setFilterFixedString);
  setFiles = [model, filter](const QList<pm::Change> &items) {
    filter->clear();
    model->setFiles(items);
  };
  list->addWidget(filter);
  list->addWidget(table);
  tabs->addTab(files, tr("文件变更"));
  layout->addWidget(tabs, 1);

  progress = new QProgressBar;
  progress->setRange(0, 0);
  layout->addWidget(progress);
  status = plain({});
  status->setObjectName("migrationStatus");
  layout->addWidget(status);
  auto *actions = new QHBoxLayout;
  closeButton = button(tr("关闭"), "migrationClose");
  applyButton = button(tr("创建新实例…"), "migrationApply");
  undoButton = button(tr("撤销本次迁移…"), "migrationUndo");
  actions->addWidget(closeButton);
  actions->addStretch();
  actions->addWidget(undoButton);
  actions->addWidget(applyButton);
  layout->addLayout(actions);

  connect(source, &QComboBox::currentIndexChanged, this, [this](int index) {
    if (busy || changed) return;
    resolved = {};
    archive->setReadOnly(false);
    archive->clear();
    archive->setPlaceholderText(index ? tr("选择可信的 CurseForge ZIP 或 manifest.json")
                                      : tr("选择本地 Modrinth 整合包（.mrpack）"));
    optionalFiles->setChecked(false);
    optionalFiles->setVisible(index != 0);
    invalidate();
  });
  connect(optionalFiles, &QCheckBox::toggled, this, &PackMigrationDialog::invalidate);
  connect(choose, &QPushButton::clicked, this, [this] {
    const auto path = QFileDialog::getOpenFileName(
        this, tr("选择新版整合包"), {}, source->currentIndex()
            ? tr("CurseForge 整合包 (*.zip *.json)") : tr("Modrinth 整合包 (*.mrpack *.zip)"));
    if (!path.isEmpty()) {
      resolved = {};
      archive->setReadOnly(false);
      archive->setText(path);
      invalidate();
    }
  });
  connect(archive, &QLineEdit::textChanged, this,
          &PackMigrationDialog::invalidate);
  connect(name, &QLineEdit::textChanged, this,
          &PackMigrationDialog::invalidate);
  connect(saves, &QCheckBox::toggled, this, &PackMigrationDialog::invalidate);
  connect(previewButton, &QPushButton::clicked, this,
          &PackMigrationDialog::buildPreview);
  connect(applyButton, &QPushButton::clicked, this,
          &PackMigrationDialog::apply);
  connect(undoButton, &QPushButton::clicked, this,
          &PackMigrationDialog::revert);
  connect(closeButton, &QPushButton::clicked, this,
          &PackMigrationDialog::reject);
  invalidate();
}

PackMigrationDialog::~PackMigrationDialog() {
  if (cancel)
    cancel->store(true);
  if (operation)
    operation->cancel();
}

void PackMigrationDialog::setResolvedPack(pm::ResolvedPack pack) {
  if (busy || changed)
    return;
  const QSignalBlocker block(source);
  source->setCurrentIndex(pack.pack ? 1 : 0);
  optionalFiles->setVisible(bool(pack.pack));
  resolved = std::move(pack);
  archive->setReadOnly(bool(resolved.pack));
  archive->setText(
      resolved.pack ? tr("CurseForge · %1（已解析）").arg(resolved.pack->name)
                    : QString{});
  invalidate();
}

void PackMigrationDialog::updateActions() {
  const bool editable = !busy && !changed;
  source->setEnabled(editable);
  optionalFiles->setEnabled(editable && !resolved.pack);
  previewButton->setText(source->currentIndex() && !resolved.pack ? tr("核验并获取…") : tr("预览迁移"));
  for (auto *widget :
       {static_cast<QWidget *>(archive), static_cast<QWidget *>(choose),
        static_cast<QWidget *>(name), static_cast<QWidget *>(saves)})
    widget->setEnabled(editable);
  previewButton->setEnabled(editable && !archive->text().trimmed().isEmpty() &&
                            !name->text().trimmed().isEmpty());
  applyButton->setVisible(!changed);
  applyButton->setEnabled(editable && pm::executable(plan));
  undoButton->setVisible(bool(outcome.undo));
  undoButton->setEnabled(!busy && bool(outcome.undo));
  closeButton->setEnabled(true);
  closeButton->setText(busy ? tr("取消") : changed ? tr("完成") : tr("关闭"));
  progress->setVisible(busy);
}

void PackMigrationDialog::invalidate() {
  if (busy || changed)
    return;
  plan.reset();
  tabs->setCurrentIndex(0);
  summary->clear();
  setFiles({});
  const bool fetch = source->currentIndex() && !resolved.pack;
  summary->setPlaceholderText(fetch
      ? tr("先选择 CurseForge 包。确认获取文件后将联网核验分发许可，缺失文件会下载到本地共享库。")
      : tr("预览仅读取本地文件，不安装、联网或创建快照。"));
  status->setText(fetch ? tr("核验并获取后预览，创建新实例需要单独确认。")
                        : tr("请先预览，再核对运行依赖和文件变更。"));
  updateActions();
}

void PackMigrationDialog::buildPreview() {
  if (busy || changed)
    return;
  invalidate();
  request.newName = name->text().trimmed();
  request.copySaves = saves->isChecked();
  cancel = std::make_shared<std::atomic_bool>(false);
  busy = true;
  updateActions();
  if (source->currentIndex() && !resolved.pack) return prepareCurseForge();
  status->setText(tr("正在核对本地清单、配置和存档…"));
  (void)QtConcurrent::run([input = request, path = archive->text().trimmed(),
                           resolved = resolved, flag = cancel] {
    return resolved.pack ? pm::planResolved(input, resolved, flag)
                         : pm::planModrinth(input, path, flag);
  }).then(this, [this](pm::Result<pm::Plan> result) {
    busy = false;
    if (cancel->load())
      status->setText(tr("预览已取消。"));
    else if (!result) {
      summary->setPlainText(result.error());
      status->setText(tr("无法预览，请查看概览中的原因。"));
    } else {
      plan = std::move(*result);
      const auto view = pm::preview(plan);
      summary->setPlainText(overview(view));
      setFiles(view.files);
      status->setText(pm::executable(plan)
                          ? tr("请确认目标环境和本地数据的保留方式。")
                          : tr("存在冲突，未允许迁移。请查看概览。"));
    }
    updateActions();
  });
}

void PackMigrationDialog::preparationFailed(const QString &message) {
  busy = false;
  invalidate();
  status->setText(cancel->load() ? tr("已取消获取，未发布新实例。") : message);
}

void PackMigrationDialog::prepareCurseForge() {
  status->setText(tr("正在读取本地 CurseForge 清单…"));
  (void)QtConcurrent::run(PackImport::open, archive->text().trimmed(), request.root)
      .then(this, [this](pm::Result<PackImport> result) {
    if (cancel->load()) return preparationFailed({});
    if (!result) return preparationFailed(result.error());
    if (!result->isCurseForge()) return preparationFailed(tr("请选择 CurseForge 导出包。"));
    auto job = std::make_shared<PackImport>(std::move(*result));
    const bool optional = optionalFiles->isChecked();
    if (!confirm(this, tr("获取 CurseForge 整合包"),
                 tr("「%1」 · Minecraft %2\n%3\n将向 CurseForge 核验清单列出的发布，"
                    "下载缺失文件到共享库并预览。不会启动游戏或更改原实例。")
                     .arg(job->pack->name, job->pack->spec.minecraftVersion,
                          optional ? tr("包含 %1 项可选文件").arg(job->optionalCount())
                                   : tr("仅获取必需文件")), tr("确认获取"))) {
      cancel->store(true);
      return preparationFailed({});
    }
    if (job->needsApi(optional) && !CurseForgeSource::available()) {
      configureCurseForge(this);
      if (!CurseForgeSource::available())
        return preparationFailed(tr("未配置 CurseForge，未发送请求。"));
    }
    if (cancel->load()) return preparationFailed({});
    status->setText(tr("正在核验分发权限与共享库…"));
    (void)QtConcurrent::run([job, library = root.modLibrary(), optional, flag = cancel] {
      return job->prepare(library, optional, flag);
    }).then(this, [this, job](pm::Result<void> ready) {
      if (!ready) return preparationFailed(ready.error());
      if (cancel->load()) return preparationFailed({});
      if (job->pack->files.isEmpty()) return verifyCurseForge(job);
      fetchCurseForge(job);
    });
  });
}

void PackMigrationDialog::fetchCurseForge(std::shared_ptr<PackImport> job) {
  status->setText(tr("正在下载目标包文件…"));
  // 专属安装器，只销毁本次准备任务。下载后端仍与首页及中心共享。
  auto *installer = new GameInstaller(downloads, this, false);
  fetching = installer;
  connect(installer, &GameInstaller::installationTaskAdded, this,
          [this](const QString &, DownloadTaskPtr task) { emit taskAdded(task); });
  connect(installer, &GameInstaller::installationFailed, this,
          [this, installer](const QString &, const QString &why) {
    if (fetching != installer) return;
    fetching = nullptr;
    installer->deleteLater();
    preparationFailed(why);
  });
  connect(installer, &GameInstaller::installationFinished, this,
          [this, installer, job](const QString &) {
    if (fetching != installer) return;
    fetching = nullptr;
    installer->deleteLater();
    if (cancel->load()) return preparationFailed({});
    verifyCurseForge(job);
  });
  installer->downloadModpack(root, job->pack);
}

void PackMigrationDialog::verifyCurseForge(std::shared_ptr<PackImport> job) {
  status->setText(tr("正在复核暂存内容、授权与依赖…"));
  (void)QtConcurrent::run([job, library = root.modLibrary(), flag = cancel]()
                           -> pm::Result<pm::ResolvedPack> {
    if (auto linked = job->linkFiles(library, flag); !linked)
      return std::unexpected(linked.error());
    auto pins = ModUpdate::verifiedCurseForgeReleases(*job->pack, flag);
    if (!pins) return std::unexpected(pins.error());
    return pm::ResolvedPack{job->pack, std::move(*pins)};
  }).then(this, [this](pm::Result<pm::ResolvedPack> ready) {
    if (!ready) return preparationFailed(ready.error());
    if (cancel->load()) return preparationFailed({});
    busy = false;
    setResolvedPack(std::move(*ready));
    buildPreview();
  });
}

void PackMigrationDialog::apply() {
  if (busy || changed || !pm::executable(plan))
    return;
  const auto confirmed = plan;
  if (!confirm(
          this, tr("确认创建新实例"),
          tr("新建「%"
             "1」，必要时下载运行环境和目标文件。发布前保存原实例配置版本。\n\n"
             "模组和脚本可能在启动时执行。世界副本可能不兼容，请仅使用可信包并"
             "保留备份。")
              .arg(request.newName),
          tr("确认创建")) ||
      confirmed != plan)
    return;
  busy = true;
  updateActions();
  auto *job = new pm::Operation(downloads, root, this);
  operation = job;
  connect(job, &pm::Operation::taskAdded, this,
          &PackMigrationDialog::taskAdded);
  connect(job, &pm::Operation::progress, status, &QLabel::setText);
  connect(job, &pm::Operation::failed, this, [this, job](const QString &error) {
    operation = nullptr;
    job->deleteLater();
    busy = false;
    invalidate();
    summary->setPlainText(
        error + '\n' +
        tr("原实例仍在。已验证的缓存或配置版本可保留，请重新预览。"));
    status->setText(error.section('\n', 0, 0).left(160));
  });
  connect(job, &pm::Operation::succeeded, this,
          [this, job](const pm::Outcome &result) {
            operation = nullptr;
            job->deleteLater();
            busy = false;
            changed = true;
            plan.reset();
            outcome = result;
            published = result.instance.dirName();
            completion =
                tr("已创建「%1」。原实例保留，启动选择未更改。").arg(published);
            tabs->setCurrentIndex(0);
            QStringList lines{
                completion,
                result.reused
                    ? tr("复用托管版本 · %1").arg(result.managedVersion)
                    : tr("安装托管版本 · %1").arg(result.managedVersion)};
            if (result.javaMajor > 0)
              lines << tr("启动所需 Java 主版本至少为 %1，请在启动前检查。")
                           .arg(result.javaMajor);
            lines << tr("原实例配置版本 · %1").arg(result.configurationVersion)
                  << tr("关闭前可撤销本次迁移。以后仍可选择原实例继续游戏。");
            lines << result.warnings;
            summary->setPlainText(lines.join('\n'));
            status->setText(completion);
            updateActions();
          });
  job->start(plan);
}

void PackMigrationDialog::revert() {
  if (busy || !outcome.undo)
    return;
  if (!confirm(this, tr("撤销本次迁移"),
               tr("将未改动的「%1」移出实例列表并完整保管在游戏根的 "
                  "zml/pack-migrations 下。"
                  "原实例、快照和共享依赖保持不变。")
                   .arg(published),
               tr("确认撤销")))
    return;
  cancel = std::make_shared<std::atomic_bool>(false);
  busy = true;
  updateActions();
  status->setText(tr("正在核对新实例并撤销迁移…"));
  (void)QtConcurrent::run(pm::undo, outcome.undo, cancel)
      .then(this, [this](pm::Result<QString> result) {
        busy = false;
        if (result) {
          published.clear();
          outcome = {};
          completion = tr("已撤销迁移，原实例保留。");
          tabs->setCurrentIndex(0);
          summary->setPlainText(completion + '\n' +
                                tr("新实例文件保管于 %1").arg(*result));
          status->setText(completion);
        } else {
          const auto error = cancel->load() ? tr("已取消撤销，两个实例均保留。")
                                            : result.error();
          tabs->setCurrentIndex(0);
          summary->appendPlainText(error);
          status->setText(error.section('\n', 0, 0).left(160));
        }
        updateActions();
      });
}

void PackMigrationDialog::reject() {
  if (busy) {
    if (operation)
      operation->cancel();
    else if (cancel)
      cancel->store(true);
    if (fetching) {
      QTimer::singleShot(0, this, [this, job = fetching] {
        if (!job || fetching != job) return;
        fetching = nullptr;
        delete job.data();
        preparationFailed({});
      });
    }
    closeButton->setEnabled(false);
    status->setText(tr("已请求取消，正在等待当前校验或发布结束…"));
    return;
  }
  if (changed)
    QDialog::accept();
  else
    QDialog::reject();
}
