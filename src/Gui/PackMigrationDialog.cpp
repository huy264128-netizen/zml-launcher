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
#include <QScrollArea>
#include <QSortFilterProxyModel>
#include <QTabWidget>
#include <QTableView>
#include <QTextDocument>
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
    return QObject::tr("替换");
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
    if (orientation == Qt::Horizontal && role == Qt::ToolTipRole && (section == 2 || section == 3))
      return tr("为方便比较，这里只显示整合包中记录的文件校验值的前 12 位。");
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole)
      return {};
    return QStringList{tr("变更"), tr("相对路径"), tr("原包校验值"),
                       tr("新包校验值"), tr("说明")}
        .value(section);
  }

private:
  QList<pm::Change> files;
};

QString sizeText(qint64 bytes) {
  const QLocale locale;
  return bytes < 1024 ? locale.toString(bytes) + QStringLiteral(" B")
                      : locale.formattedDataSize(bytes);
}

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
        << QObject::tr("文件  新增 %1  移除 %2  替换 %3  保留 %4  跳过 %5")
               .arg(added)
               .arg(removed)
               .arg(replaced)
               .arg(kept)
               .arg(omitted)
        << QObject::tr("标为「移除」或「跳过」的文件不会放入新实例。原实例的文件和当前启动选择不变。")
        << QObject::tr("复制本地数据 %1，包含 %2 个存档文件。")
               .arg(sizeText(view.copyBytes))
               .arg(view.saveFiles)
        << QObject::tr("整合包最多需要下载 %1。缺少的游戏版本和加载器将另行安装。")
               .arg(sizeText(view.downloadBytes))
        << QObject::tr("迁移前会自动保存原实例的配置修订版。它不包含存档，请另行备份。")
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
  // Qt 的纯文本确认框可能裁掉没有空格的长文件名。按实际正文宽度补足折行高度。
  QTimer::singleShot(0, &box, [&box] {
    for (auto *label : box.findChildren<QLabel *>()) {
      if (label->text() != box.text() || label->minimumSizeHint().width() <= label->width())
        continue;
      const int width = label->contentsRect().width();
      const auto wrapped = label->fontMetrics().boundingRect(
          QRect(0, 0, width, 0), Qt::TextWrapAnywhere, label->text());
      label->setMinimumHeight(qMax(label->heightForWidth(width), wrapped.height()));
    }
  });
  box.exec();
  return box.clickedButton() == accept;
}

QLabel *plain(const QString &text) {
  auto *label = new QLabel(text);
  label->setTextFormat(Qt::PlainText);
  label->setWordWrap(true);
  label->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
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
  auto *heading = plain({});
  auto font = heading->font();
  font.setBold(true);
  font.setPointSize(font.pointSize() + 2);
  heading->setFont(font);
  const auto metrics = heading->fontMetrics();
  const auto original = request.instance.dirName();
  const auto shortened = metrics.elidedText(original, Qt::ElideMiddle, 48 * metrics.averageCharWidth());
  heading->setText(tr("从「%1」创建新实例").arg(shortened));
  heading->setToolTip(Qt::convertFromPlainText(original));
  heading->setAccessibleName(tr("从「%1」创建新实例").arg(original));
  layout->addWidget(heading);
  layout->addWidget(
      plain(tr("新实例只会启用新版整合包中的模组。请先退出游戏并备份存档。")));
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
  optionalFiles = new QCheckBox(tr("同时下载全部可选文件"));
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
      "请选择可信的整合包。"));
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
  connect(archive, &QLineEdit::textChanged, archive, [this](const QString &path) {
    archive->setToolTip(Qt::convertFromPlainText(path));
  });
  connect(name, &QLineEdit::textChanged, this,
          &PackMigrationDialog::invalidate);
  connect(saves, &QCheckBox::toggled, this, &PackMigrationDialog::invalidate);
  connect(previewButton, &QPushButton::clicked, this,
          &PackMigrationDialog::buildPreview);
  connect(applyButton, &QPushButton::clicked, this,
          &PackMigrationDialog::apply);
  connect(undoButton, &QPushButton::clicked, this,
          &PackMigrationDialog::revert);
  connect(closeButton, &QPushButton::clicked, this, [this] {
    if (!busy && changed) accept();
    else reject();
  });
  invalidate();
}

PackMigrationDialog::~PackMigrationDialog() {
  if (cancel)
    cancel->store(true);
  if (operation)
    operation->cancel();
}

int PackMigrationDialog::heightForWidth(int width) const {
  // 小窗口优先收缩可滚动的预览区，保留底部的取消、确认和撤销按钮。
  return isWindow() ? QDialog::heightForWidth(width) : layout()->totalMinimumHeightForWidth(width);
}

void PackMigrationDialog::embedIn(QScrollArea *page) {
  setWindowFlags(Qt::Widget);
  layout()->setContentsMargins(6, 6, 6, 6);
  layout()->setSpacing(6);
  page->setWidget(this);
  setAutoFillBackground(false);
  updateActions();
}

void PackMigrationDialog::setBusy(bool value) {
  busy = value;
  emit busyChanged(value);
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
      resolved.pack ? tr("CurseForge · %1（文件已核对）").arg(resolved.pack->name)
                    : QString{});
  invalidate();
}

void PackMigrationDialog::updateActions() {
  const bool editable = !busy && !changed;
  source->setEnabled(editable);
  optionalFiles->setEnabled(editable && !resolved.pack);
  previewButton->setText(source->currentIndex() && !resolved.pack ? tr("检查并下载…") : tr("预览迁移"));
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
  closeButton->setVisible(isWindow() || busy || changed);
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
      ? tr("预览前需联网检查 CurseForge 下载权限并下载缺少的文件。")
      : tr("预览不会修改原实例。"));
  status->clear();
  updateActions();
}

void PackMigrationDialog::buildPreview() {
  if (busy || changed)
    return;
  invalidate();
  request.newName = name->text().trimmed();
  request.copySaves = saves->isChecked();
  cancel = std::make_shared<std::atomic_bool>(false);
  setBusy(true);
  updateActions();
  if (source->currentIndex() && !resolved.pack) return prepareCurseForge();
  status->setText(tr("正在核对本地清单、配置和存档…"));
  (void)QtConcurrent::run([input = request, path = archive->text().trimmed(),
                           resolved = resolved, flag = cancel] {
    return resolved.pack ? pm::planResolved(input, resolved, flag)
                         : pm::planModrinth(input, path, flag);
  }).then(this, [this](pm::Result<pm::Plan> result) {
    setBusy(false);
    if (cancel->load())
      status->setText(tr("预览已取消。"));
    else if (!result) {
      summary->setPlainText(result.error());
      status->setText(tr("无法预览，请查看「迁移概览」中的原因。"));
    } else {
      plan = std::move(*result);
      const auto view = pm::preview(plan);
      summary->setPlainText(overview(view));
      setFiles(view.files);
      status->setText(pm::executable(plan)
                          ? tr("请核对新版要求的游戏版本、加载器，以及要复制或跳过的文件。")
                          : tr("存在冲突，暂时无法迁移。请查看「迁移概览」中的原因。"));
    }
    updateActions();
  });
}

void PackMigrationDialog::preparationFailed(const QString &message) {
  setBusy(false);
  invalidate();
  status->setText(cancel->load() ? tr("已取消下载，未创建新实例。") : message);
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
    if (!confirm(this, tr("下载 CurseForge 整合包文件"),
                 tr("「%1」 · Minecraft %2\n%3\n将向 CurseForge 核对整合包中的文件，下载缺少的文件并显示预览。不会启动游戏或更改原实例。")
                     .arg(job->pack->name, job->pack->spec.minecraftVersion,
                          optional ? tr("包含 %1 项可选文件").arg(job->optionalCount())
                                   : tr("只下载必需文件")), tr("下载并预览"))) {
      cancel->store(true);
      return preparationFailed({});
    }
    if (job->needsApi(optional) && !CurseForgeSource::available()) {
      configureCurseForge(this);
      if (!CurseForgeSource::available())
        return preparationFailed(tr("尚未设置 CurseForge API 密钥，本次未连接 CurseForge。"));
    }
    if (cancel->load()) return preparationFailed({});
    status->setText(tr("正在检查下载权限和本地文件…"));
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
  status->setText(tr("正在下载新版整合包的文件…"));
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
  status->setText(tr("正在核对已下载的文件、分发权限和依赖…"));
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
    setBusy(false);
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
          tr("将备份原实例的配置，创建「%1」并下载缺少的文件。\n\n模组和脚本可能在启动时执行。复制的存档可能与新版不兼容，请仅使用可信整合包并保留备份。")
              .arg(request.newName),
          tr("创建新实例")) ||
      confirmed != plan)
    return;
  setBusy(true);
  updateActions();
  auto *job = new pm::Operation(downloads, root, this);
  operation = job;
  connect(job, &pm::Operation::taskAdded, this,
          &PackMigrationDialog::taskAdded);
  connect(job, &pm::Operation::progress, status, &QLabel::setText);
  connect(job, &pm::Operation::failed, this, [this, job](const QString &error) {
    operation = nullptr;
    job->deleteLater();
    setBusy(false);
    invalidate();
    summary->setPlainText(
        error + '\n' +
        tr("原实例已保留，请重新预览。"));
    status->setText(error.section('\n', 0, 0).left(160));
  });
  connect(job, &pm::Operation::succeeded, this,
          [this, job](const pm::Outcome &result) {
            operation = nullptr;
            job->deleteLater();
            setBusy(false);
            changed = true;
            plan.reset();
            outcome = result;
            published = result.instance.dirName();
            const auto created = tr("已创建「%1」。原实例已保留。要启动新实例，请在首页双击选择它。");
            completion = created.arg(published);
            tabs->setCurrentIndex(0);
            QStringList lines{
                completion,
                result.reused
                    ? tr("使用已安装的版本 · %1").arg(result.managedVersion)
                    : tr("已安装游戏版本 · %1").arg(result.managedVersion)};
            if (result.javaMajor > 0)
              lines << tr("需要 Java %1。").arg(result.javaRequirementLabel);
            lines << tr("原实例配置修订版 · %1").arg(QDir::toNativeSeparators(result.configurationVersion))
                  << (isWindow() ? tr("只能在关闭此窗口前撤销迁移。")
                                 : tr("点击「完成」或切换实例、游戏目录前，可以撤销本次迁移。"));
            lines << result.warnings;
            summary->setPlainText(lines.join('\n'));
            const auto shortName = status->fontMetrics().elidedText(
                published, Qt::ElideMiddle, status->width() / 2);
            status->setText(created.arg(shortName));
            updateActions();
            emit instancesChanged();
          });
  job->start(plan);
}

void PackMigrationDialog::revert() {
  if (busy || !outcome.undo)
    return;
  if (!confirm(this, tr("撤销本次迁移"),
               tr("将「%1」移出实例列表，文件会保存在游戏目录的 zml/pack-migrations 下。原实例、快照和共享文件不受影响。")
                   .arg(published),
               tr("撤销迁移")))
    return;
  cancel = std::make_shared<std::atomic_bool>(false);
  setBusy(true);
  updateActions();
  status->setText(tr("正在核对新实例并撤销迁移…"));
  (void)QtConcurrent::run(pm::undo, outcome.undo, cancel)
      .then(this, [this](pm::Result<QString> result) {
        setBusy(false);
        if (result) {
          published.clear();
          outcome = {};
          completion = tr("已撤销迁移，原实例保留。");
          tabs->setCurrentIndex(0);
          summary->setPlainText(completion + '\n' +
                                tr("新实例的文件已移至 %1").arg(QDir::toNativeSeparators(*result)));
          status->setText(completion);
          emit instancesChanged();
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
    status->setText(tr("正在取消，请等待文件检查或保存完成…"));
    return;
  }
  if (!isWindow()) return;
  if (changed)
    QDialog::accept();
  else
    QDialog::reject();
}
