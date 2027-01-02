#include "LauncherSpacing_p.hpp"
#include "Gui/StorageSettingsSection.hpp"
#include "AppContext/AppContext.hpp"

#include <QAbstractTableModel>
#include "LauncherIcon_p.hpp"
#include <QCheckBox>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QGridLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTableView>
#include <QVBoxLayout>
#include <QtConcurrentRun>
#include <utility>

namespace st = zml::storage;
namespace {
using Section = StorageSettingsSection;
using Kind = st::Kind;

QString sizeText(qint64 bytes) {
  const QLocale locale;
  return bytes == 1 ? locale.toString(bytes) + QStringLiteral(" B") : locale.formattedDataSize(bytes, 1);
}

QString withCompletion(const QString &completion, const QString &message) {
  return completion.isEmpty() ? message : completion + '\n' + message;
}

QString category(Kind kind) {
  switch (kind) {
  case Kind::ManagedVersion:
    return StorageSettingsSection::tr("托管版本");
  case Kind::ModLibrary:
    return StorageSettingsSection::tr("共享资源库");
  case Kind::SnapshotObject:
    return StorageSettingsSection::tr("快照文件");
  case Kind::Download:
    return StorageSettingsSection::tr("下载临时文件");
  case Kind::CloudHistory:
    return StorageSettingsSection::tr("本地同步副本");
  }
  return {};
}

QString disposition(st::State state, bool allowed, bool selected) {
  switch (state) {
  case st::State::Eligible:
    if (allowed)
      return selected ? StorageSettingsSection::tr("已选待删除") : StorageSettingsSection::tr("可清理");
    return StorageSettingsSection::tr("仅供查看");
  case st::State::Referenced:
    return StorageSettingsSection::tr("仍需使用");
  case st::State::Uncertain:
    return StorageSettingsSection::tr("待核实，保留");
  case st::State::ReportOnly:
    return StorageSettingsSection::tr("仅供查看");
  }
  return {};
}

// 大目录只保存行号。窄屏下精简列，完整路径、分配量和判定依据在下方仍可选择复制。
class Items final : public QAbstractTableModel {
public:
  using QAbstractTableModel::QAbstractTableModel;
  enum Column { Status, Category, Allocation, Logical, Path, Reason, Columns };

  void display(const QList<st::Item> &items, bool canReclaim, const QSet<Kind> &selection, bool filter) {
    beginResetModel();
    rows = items;
    allowed = canReclaim;
    visible.clear();
    QList<int> available, retained;
    for (int i = 0; i < rows.size(); ++i) {
      const auto &item = rows.at(i);
      if (allowed && item.state == st::State::Eligible) {
        if (selection.contains(item.kind))
          visible.append(i);
        else if (!filter)
          available.append(i);
      } else if (!filter) {
        retained.append(i);
      }
    }
    selected = visible.size();
    visible << available << retained;
    endResetModel();
  }

  int rowCount(const QModelIndex &parent = {}) const override {
    return parent.isValid() ? 0 : int(visible.size());
  }
  int columnCount(const QModelIndex &parent = {}) const override { return parent.isValid() ? 0 : Columns; }

  QVariant headerData(int section, Qt::Orientation orientation, int role) const override {
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole)
      return {};
    static const QStringList headers{StorageSettingsSection::tr("状态"),     StorageSettingsSection::tr("类别"), StorageSettingsSection::tr("占用空间"),
                                     StorageSettingsSection::tr("文件大小"), StorageSettingsSection::tr("路径"), StorageSettingsSection::tr("原因")};
    return headers.value(section);
  }

  QVariant data(const QModelIndex &index, int role) const override {
    if (!index.isValid() || index.row() >= visible.size() || role != Qt::DisplayRole)
      return {};
    const auto &item = rows.at(visible.at(index.row()));
    switch (index.column()) {
    case Status:
      return disposition(item.state, allowed, index.row() < selected);
    case Category:
      return category(item.kind);
    case Allocation:
      return sizeText(item.allocatedBytes);
    case Logical:
      return sizeText(item.logicalBytes);
    case Path:
      return QDir::toNativeSeparators(item.path);
    case Reason:
      return item.reason;
    }
    return {};
  }

  QString description(int row) const {
    if (row < 0 || row >= visible.size())
      return {};
    const auto &item = rows.at(visible.at(row));
    const QLocale locale;
    return StorageSettingsSection::tr("%1\n%2\n%3 个文件 · 占用空间 %4 字节 · 文件大小 %5 字节")
        .arg(QDir::toNativeSeparators(item.path), item.reason, locale.toString(item.files),
             locale.toString(item.allocatedBytes), locale.toString(item.logicalBytes));
  }

private:
  QList<st::Item> rows;
  QList<int> visible;
  qsizetype selected = 0;
  bool allowed = false;
};

class AuditTable final : public QTableView {
public:
  using QTableView::QTableView;

protected:
  void resizeEvent(QResizeEvent *event) override {
    QTableView::resizeEvent(event);
    const int unit = qMax(16, fontMetrics().height());
    setColumnHidden(Items::Reason, width() < 42 * unit);
    setColumnHidden(Items::Logical, width() < 32 * unit);
    setColumnHidden(Items::Allocation, width() < 23 * unit);
  }
};

QLabel *label(const char *name, const QString &text = {}, bool bold = false) {
  auto *result = new QLabel;
  result->setObjectName(name);
  result->setTextFormat(Qt::PlainText);
  result->setTextInteractionFlags(Qt::TextSelectableByMouse);
  result->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  result->setWordWrap(true);
  if (bold) {
    auto font = result->font();
    font.setWeight(QFont::DemiBold);
    result->setFont(font);
  }
  result->setText(text);
  return result;
}

QPlainTextEdit *readout(const char *name, const QString &title, int lines) {
  auto *result = new QPlainTextEdit;
  result->setObjectName(name);
  result->setAccessibleName(title);
  result->setReadOnly(true);
  result->setFixedHeight(lines * result->fontMetrics().lineSpacing() + 18);
  result->hide();
  return result;
}

QPushButton *button(const char *name, const QString &text) {
  auto *result = new QPushButton(text);
  result->setObjectName(name);
  result->setAutoDefault(false);
  return result;
}

// 外部回调可能返回内部诊断（例如带凭据的请求）。只把本页可公开的原因传给审计报告。
st::Request forAudit(std::shared_ptr<const st::Request> source) {
  st::Request request = *source;
  if (request.readReferences) {
    request.readReferences = [source](const QString &root) -> st::Result<st::References> {
      auto refs = source->readReferences(root);
      if (!refs)
        return std::unexpected(StorageSettingsSection::tr("无法确认哪些文件需要保留。请等待其他任务结束后重试。"));
      return refs;
    };
  }
  if (request.reserve) {
    request.reserve = [source](const QStringList &roots) -> st::Result<st::Request::Lease> {
      auto lease = source->reserve(roots);
      if (!lease || !*lease)
        return std::unexpected(StorageSettingsSection::tr("无法锁定所有游戏目录，请检查权限并停止占用目录的任务。"));
      return lease;
    };
  }
  return request;
}

struct Scan {
  st::Result<st::Preview> plan;
  std::optional<Section::Target> target;
};

// 只对已从当前实例列表中核实的目录读取身份，工作线程不接触可变的实例或 AppContext。
std::optional<Section::Target> identify(const QString &root, const QString &game) {
  if (root.isEmpty() || game.isEmpty())
    return {};
  const QFileInfo info(game);
  if (info.canonicalFilePath() != game)
    return {};
  const auto id = directoryIdentity(info.filesystemFilePath());
  const auto marker =
      info.dir().dirName() == "versions" ? game + '/' + info.fileName() + ".json" : game + "/zml/config.json";
  if (!id || QFileInfo(marker).canonicalFilePath() != marker ||
      !regularFileIdentity(QFileInfo(marker).filesystemFilePath()))
    return {};
  return Section::Target{root, game, *id};
}
} // namespace

struct StorageSettingsSection::Private {
  struct Input {
    Snapshot snapshot;
    QStringList configured;
    QString instanceRoot;

    bool matches(const Input &other) const {
      const auto &a = snapshot;
      const auto &b = other.snapshot;
      return configured == other.configured && instanceRoot == other.instanceRoot &&
             a.revision == b.revision && a.request.roots == b.request.roots &&
             a.request.installerWorkspaces == b.request.installerWorkspaces &&
             bool(a.request.readReferences) == bool(b.request.readReferences) &&
             bool(a.request.reserve) == bool(b.request.reserve) && a.allowReclaim == b.allowReclaim &&
             a.selectedGame == b.selectedGame && a.allowLifecycle == b.allowLifecycle &&
             a.allowAutomation == b.allowAutomation;
    }
  };

  StorageSettingsSection *q;
  const AppContext &context;
  Services services;
  std::optional<Input> baseline;
  std::shared_ptr<st::Request> sources;
  std::optional<st::Preview> plan;
  std::optional<Target> target;
  st::Cancel stop;
  bool invalidated = false;
  QPointer<QMessageBox> confirmation;

  QLabel *summary = label("storageSummary", {}, true);
  QLabel *reuse = label("storageReuse");
  QLabel *status = label("storageStatus");
  QLabel *estimate = label("storageEstimate");
  QLabel *instance = label("storageInstance");
  QLineEdit *instancePath = new QLineEdit;
  QProgressBar *progress = new QProgressBar;
  QPlainTextEdit *roots = readout("storageRoots", tr("各游戏目录的用量"), 3);
  QPlainTextEdit *warnings = readout("storageWarnings", tr("存储检查结果与错误"), 3);
  QPlainTextEdit *details = readout("storageItemDetails", tr("完整路径、清理原因和文件大小"), 5);
  AuditTable *table = new AuditTable;
  Items *items = new Items(table);
  QMap<Kind, QCheckBox *> choices;
  QMap<Kind, qsizetype> counts;
  QCheckBox *filter = new QCheckBox(tr("只看已选项目"));
  QCheckBox *byRoot = new QCheckBox(tr("按游戏目录查看用量"));
  QPushButton *refresh = button("storageRefresh", tr("重新扫描"));
  QPushButton *cancel = button("storageCancel", tr("取消操作"));
  QPushButton *review = button("storageReview", tr("查看并确认删除…"));
  QPushButton *clear = button("storageDiscard", tr("清空选择"));
  QPushButton *lifecycle = button("storageLifecycle", tr("备份与恢复…"));
  QPushButton *automation = button("storageAutomation", tr("自动备份与同步…"));

  Private(StorageSettingsSection *section, const AppContext &app, Services input)
      : q(section), context(app), services(std::move(input)) {
    auto *layout = new QVBoxLayout(q);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(LauncherSpacing::gap);
    auto *heading = new QHBoxLayout;
    heading->addWidget(summary, 1);
    heading->addWidget(refresh);
    heading->addWidget(cancel);
    layout->addLayout(heading);
    layout->addWidget(label("storageHardLinkHint",
                            tr("Windows 文件资源管理器可能重复计算通过硬链接共享的文件，导致显示的占用偏大。"
                               "ZML 统计占用空间时，同一文件只算一次。")));
    byRoot->setObjectName("storageByRoot");
    layout->addWidget(byRoot);
    reuse->hide();
    layout->addWidget(reuse);
    connect(byRoot, &QCheckBox::toggled, reuse, &QWidget::setVisible);
    layout->addWidget(roots);
    connect(byRoot, &QCheckBox::toggled, roots, &QWidget::setVisible);
    progress->setObjectName("storageProgress");
    progress->setRange(0, 0);
    progress->setTextVisible(false);
    layout->addWidget(progress);
    layout->addWidget(status);
    layout->addWidget(warnings);

    auto *categories = new QHBoxLayout;
    categories->addWidget(label("storageCategories", tr("按类别选择要清理的文件（所有游戏目录）"), true), 1);
    filter->setObjectName("storageOnlySelected");
    categories->addWidget(filter);
    layout->addLayout(categories);
    connect(filter, &QCheckBox::toggled, q, [this] { selectionChanged(); });
    auto *grid = new QGridLayout;
    auto choice = [&](Kind kind, const char *id, int row, int column) {
      auto *box = new QCheckBox(category(kind));
      box->setObjectName(id);
      choices.insert(kind, box);
      grid->addWidget(box, row, column);
      connect(box, &QCheckBox::toggled, q, [this] { selectionChanged(); });
    };
    choice(Kind::ManagedVersion, "storageSelectVersions", 0, 0);
    choice(Kind::ModLibrary, "storageSelectLibrary", 0, 1);
    choice(Kind::SnapshotObject, "storageSelectSnapshots", 1, 0);
    choice(Kind::Download, "storageSelectDownloads", 1, 1);
    layout->addLayout(grid);
    auto *total = new QHBoxLayout;
    total->addWidget(estimate, 1);
    total->addWidget(clear);
    total->addWidget(review);
    layout->addLayout(total);

    table->setObjectName("storageItems");
    table->setAccessibleName(tr("空间使用详情"));
    table->setModel(items);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setWordWrap(false);
    table->setTextElideMode(Qt::ElideMiddle);
    table->setAlternatingRowColors(true);
    table->verticalHeader()->hide();
    auto *header = table->horizontalHeader();
    header->setSectionResizeMode(QHeaderView::ResizeToContents);
    header->setResizeContentsPrecision(64);
    header->setSectionResizeMode(Items::Path, QHeaderView::Stretch);
    header->setSectionResizeMode(Items::Reason, QHeaderView::Interactive);
    table->setColumnWidth(Items::Reason, 235);
    table->setMinimumHeight(table->fontMetrics().height() * 8);
    layout->addWidget(table, 1);
    layout->addWidget(details);
    connect(table->selectionModel(), &QItemSelectionModel::currentRowChanged, q,
            [this](const QModelIndex &index) { details->setPlainText(items->description(index.row())); });

    layout->addWidget(label("storageScope",
                            tr("勾选类别会选中其中所有可清理的文件。确认后，标为「已选待删除」的文件将永久删除。"
                               "存档、回收站中的实例、快照清单和云端历史记录会保留。实际释放的空间可能与估算值不同。")));
    layout->addWidget(label("storageInstanceHeading", tr("实例备份"), true));
    layout->addWidget(instance);
    instancePath->setObjectName("storageInstancePath");
    instancePath->setAccessibleName(tr("选中实例的完整路径"));
    instancePath->setReadOnly(true);
    layout->addWidget(instancePath);
    auto *links = new QHBoxLayout;
    links->addWidget(lifecycle);
    links->addWidget(automation);
    links->addStretch();
    layout->addLayout(links);
    connect(q, &SettingsSection::refreshRequested, q, [this] { scan(); });
    connect(refresh, &QPushButton::clicked, q, [this] { scan(); });
    connect(clear, &QPushButton::clicked, q, [this] { discard(); });
    connect(cancel, &QPushButton::clicked, q, [this] { cancelWork(); });
    connect(review, &QPushButton::clicked, q, [this] { confirm(); });
    connect(lifecycle, &QPushButton::clicked, q, [this] { openInstance(false); });
    connect(automation, &QPushButton::clicked, q, [this] { openInstance(true); });
    resetReport();
    controls();
  }

  st::Result<Input> input() const {
    if (!services.snapshot)
      return std::unexpected(tr("存储服务不可用，无法读取已配置的游戏目录。"));
    auto value = services.snapshot();
    if (!value)
      return std::unexpected(tr("暂时无法取得存储信息，请稍后重新扫描。"));
    Input result{std::move(*value), {}, {}};
    auto &list = result.snapshot.request.roots;
    list.removeDuplicates();
    list.sort();
    // readConfig 会从活动目录列表移除暂时离线的根，默认目录偏好仍可能保留它。
    const auto &preferred = context.settings.defaultDirectory;
    if (!preferred.isEmpty() && !list.contains(QDir::cleanPath(preferred)))
      return std::unexpected(tr("扫描范围缺少默认游戏目录。请检查目录是否离线并重新扫描。"));
    if (list.isEmpty() && context.minecraftDirs.isEmpty())
      return std::unexpected(tr("请先到「设置 → 常规」添加游戏目录。"));
    const auto &game = result.snapshot.selectedGame;
    for (const auto &mc : context.minecraftDirs) {
      const auto root = mc.dotMinecraftDirectory.path();
      if (!list.contains(root))
        return std::unexpected(tr("部分游戏目录未纳入扫描。请检查目录列表并重新扫描。"));
      result.configured << root;
      if (game.isEmpty())
        continue;
      for (const auto &entry : mc.instances) {
        const auto expected = root + (entry.versionAsInstance ? "/versions/" : "/instances/") + entry.name();
        if (entry.directory.path() == game && expected == game && QDir::isAbsolutePath(game) &&
            QDir::cleanPath(game) == game && entry.minecraftDirectory.path() == root)
          result.instanceRoot = root;
      }
    }
    result.configured.sort();
    return result;
  }

  std::optional<Snapshot> current() const {
    auto now = input();
    if (!baseline || !now || !baseline->matches(*now))
      return {};
    return std::move(now->snapshot);
  }

  QString restriction() const {
    if (!baseline || !plan)
      return tr("请先扫描游戏目录。");
    const auto &snapshot = baseline->snapshot;
    if (!snapshot.request.readReferences)
      return tr("无法确认需要保留哪些文件。");
    if (!snapshot.request.reserve)
      return tr("无法锁定游戏目录以防止其他任务写入。");
    if (!snapshot.allowReclaim)
      return tr("暂时无法清理。请检查删除权限并等待相关任务结束。");
    if (!services.afterReclaim)
      return tr("启动器无法在清理后更新实例和文件清单，已暂停清理。");
    if (!plan->report().warnings.isEmpty())
      return tr("无法确认是否有实例或任务仍在使用这些文件。");
    return {};
  }

  bool permitted(bool automatic) const {
    if (!baseline || !target)
      return false;
    return automatic ? baseline->snapshot.allowAutomation && services.openAutomation
                     : baseline->snapshot.allowLifecycle && services.openLifecycle;
  }

  QSet<Kind> selection() const {
    QSet<Kind> result;
    for (auto it = choices.cbegin(); it != choices.cend(); ++it)
      if (it.value()->isChecked())
        result.insert(it.key());
    return result;
  }

  void controls(Error error = Error::None) {
    const bool pending = !selection().isEmpty();
    const bool busy = bool(stop);
    const bool idle = !busy && !confirmation;
    const bool reclaim = restriction().isEmpty();
    const bool writable = reclaim || permitted(false) || permitted(true);
    progress->setVisible(busy);
    cancel->setVisible(busy);
    cancel->setEnabled(busy && !stop->load());
    refresh->setVisible(!busy);
    refresh->setEnabled(idle && !pending);
    refresh->setToolTip(pending ? tr("请先完成清理或点击「清空选择」。") : QString{});
    clear->setEnabled(idle && pending);
    review->setEnabled(idle && pending && reclaim);
    filter->setEnabled(idle && pending && reclaim);
    for (auto it = choices.cbegin(); it != choices.cend(); ++it)
      it.value()->setEnabled(idle && reclaim && counts.value(it.key()) > 0);
    lifecycle->setEnabled(idle && !pending && permitted(false));
    automation->setEnabled(idle && !pending && permitted(true));
    q->setState({.writable = writable, .dirty = pending, .busy = busy, .error = error});
  }

  void clearChoices() {
    for (auto *box : std::as_const(choices)) {
      const QSignalBlocker blocker(box);
      box->setChecked(false);
    }
    const QSignalBlocker blocker(filter);
    filter->setChecked(false);
  }

  void resetReport() {
    baseline.reset();
    sources.reset();
    plan.reset();
    target.reset();
    counts.clear();
    for (auto it = choices.cbegin(); it != choices.cend(); ++it)
      it.value()->setText(category(it.key()));
    const QSignalBlocker blocker(byRoot);
    byRoot->setChecked(false);
    byRoot->hide();
    roots->hide();
    roots->clear();
    items->display({}, false, {}, false);
    details->clear();
    details->hide();
    warnings->clear();
    warnings->hide();
    reuse->hide();
    reuse->clear();
    estimate->clear();
    const QSignalBlocker pathBlocker(instancePath);
    instancePath->clear();
    instancePath->hide();
    instance->setText(tr("请在首页双击要备份的实例，然后回到这里点击「重新扫描」。"));
  }

  void discard() {
    if (stop || confirmation)
      return;
    clearChoices();
    if (plan)
      selectionChanged();
    else {
      estimate->clear();
      controls(q->state().error);
    }
  }

  void selectionChanged() {
    if (!plan || stop || confirmation)
      return;
    const auto selected = selection();
    if (selected.isEmpty()) {
      const QSignalBlocker blocker(filter);
      filter->setChecked(false);
    }
    const bool allowed = restriction().isEmpty();
    const auto &report = plan->report();
    if (!allowed) {
      estimate->clear();
    } else if (selected.isEmpty()) {
      qsizetype total = 0;
      for (const auto count : std::as_const(counts))
        total += count;
      estimate->setText(total == 0 ? tr("本次扫描未发现可清理的文件。")
                                   : tr("可清理 %1 项，尚未选择").arg(QLocale().toString(total)));
    } else {
      const auto amount = report.estimate(selected);
      const QLocale locale;
      estimate->setText(tr("已选 %1 项，共 %2 个文件 · 预计释放 %3")
                            .arg(locale.toString(amount.items), locale.toString(amount.files),
                                 sizeText(amount.allocatedBytes)));
    }
    items->display(report.items, allowed, selected, filter->isChecked());
    details->setVisible(items->rowCount() > 0);
    if (items->rowCount() > 0)
      table->selectRow(0);
    controls();
  }

  void showReport(const QString &completion) {
    const auto &report = plan->report();
    const auto &usage = report.total;
    const QLocale locale;
    summary->setText(tr("%1 个游戏目录 · 占用空间 %2 · 文件总大小 %3")
                         .arg(locale.toString(report.byRoot.size()), sizeText(usage.allocatedBytes),
                              sizeText(usage.logicalBytes)));
    reuse->setText(tr("按路径统计共 %1 · %2 个路径对应 %3 个文件 · 硬链接预计节省 %4\n可共享的文件共 %5 个（%6） · 快照间共享的数据共 %7")
                       .arg(sizeText(usage.pathBytes), locale.toString(usage.paths), locale.toString(usage.uniqueFiles),
                            sizeText(usage.hardLinkSavings), locale.toString(usage.reusableObjects),
                            sizeText(usage.reusableBytes), sizeText(usage.snapshotReuseBytes)));
    QStringList lines;
    for (auto it = report.byRoot.cbegin(); it != report.byRoot.cend(); ++it)
      lines << tr("%1 · 占用空间 %2 · 文件大小 %3")
                   .arg(QDir::toNativeSeparators(it.key()), sizeText(it->allocatedBytes),
                        sizeText(it->logicalBytes));
    roots->setPlainText(lines.join('\n'));
    byRoot->show();
    warnings->setPlainText(report.warnings.join('\n'));
    warnings->setVisible(!report.warnings.isEmpty());
    const auto reason = restriction();
    if (!reason.isEmpty())
      status->setText(withCompletion(completion, tr("当前只能查看扫描结果，不能删除文件。") + '\n' + reason));
    else
      status->setText(completion);
    if (reason.isEmpty()) {
      for (const auto &item : report.items)
        if (item.state == st::State::Eligible && choices.contains(item.kind))
          ++counts[item.kind];
      for (auto it = choices.cbegin(); it != choices.cend(); ++it) {
        const auto count = counts.value(it.key());
        it.value()->setText(tr("%1（%2）").arg(category(it.key()), locale.toString(count)));
      }
    }
    if (target) {
      const QSignalBlocker blocker(instancePath);
      instancePath->setText(QDir::toNativeSeparators(target->game));
      instancePath->show();
      QStringList notes{tr("当前实例：%1").arg(QFileInfo(target->game).fileName())};
      if (!permitted(false))
        notes << tr("暂时无法管理备份。");
      if (!permitted(true))
        notes << tr("暂时无法管理自动任务。");
      instance->setText(notes.join('\n'));
    } else if (!baseline->snapshot.selectedGame.isEmpty()) {
      instance->setText(tr("当前选择已失效。请在首页重新选择实例。"));
    }
    selectionChanged();
  }

  void cancelWork() {
    if (!stop)
      return;
    stop->store(true);
    cancel->setEnabled(false);
    status->setText(tr("正在取消，已开始的删除操作会继续完成。"));
  }

  void stale(const QString &message = {}, const QString &detail = {}) {
    resetReport();
    summary->setText(tr("上次扫描结果已失效"));
    status->setText(message.isEmpty() ? tr("目录、实例、服务或权限已有变化，请重新扫描。") : message);
    if (!detail.isEmpty()) {
      warnings->setPlainText(detail);
      warnings->show();
    }
    if (!selection().isEmpty())
      estimate->setText(tr("已保留原选择。请点击「清空选择」，再重新扫描并核对文件。"));
    controls(Error::Operation);
  }

  template <class Work, class Done> void run(Work work, Done done) {
    invalidated = false;
    stop = std::make_shared<std::atomic_bool>(false);
    using Result = decltype(work(stop));
    auto *watcher = new QFutureWatcher<Result>(q);
    connect(watcher, &QFutureWatcher<Result>::finished, q, [this, watcher, done = std::move(done)]() mutable {
      auto result = watcher->result();
      watcher->deleteLater();
      const bool cancelled = stop->load();
      stop.reset();
      done(std::move(result), cancelled);
    });
    QPointer<Section> alive(q);
    controls();
    if (alive)
      watcher->setFuture(QtConcurrent::run(std::move(work), stop));
  }

  void scan(const QString &completion = {}) {
    if (stop || confirmation || !selection().isEmpty())
      return;
    resetReport();
    clearChoices();
    auto next = input();
    if (!next) {
      summary->setText(tr("未能完成扫描"));
      status->setText(withCompletion(completion, next.error()));
      controls(Error::Load);
      return;
    }
    baseline = std::move(*next);
    sources = std::make_shared<st::Request>(baseline->snapshot.request);
    summary->setText(tr("正在计算占用空间并检查哪些文件仍在使用…"));
    status->setText(completion);
    run(
        [request = forAudit(sources), root = baseline->instanceRoot,
         game = baseline->snapshot.selectedGame](st::Cancel token) {
          Scan result{st::preview(request, token), {}};
          if (result.plan && !token->load())
            result.target = identify(root, game);
          return result;
        },
        [this, completion](Scan result, bool cancelled) {
          if (invalidated || !current())
            return stale(withCompletion(completion, tr("扫描期间目录、实例或权限已变化，请重新扫描。")));
          if (cancelled || !result.plan) {
            baseline.reset();
            sources.reset();
            summary->setText(tr("未能完成扫描"));
            status->setText(withCompletion(completion, cancelled ? tr("已取消扫描。")
                                                               : tr("扫描失败。请查看下方原因，处理后重新扫描。")));
            if (!cancelled) {
              warnings->setPlainText(result.plan.error());
              warnings->show();
            }
            controls(cancelled ? Error::None : Error::Load);
            return;
          }
          plan = std::move(*result.plan);
          target = std::move(result.target);
          showReport(completion);
        });
  }

  void confirm() {
    if (stop || confirmation || !q->canWrite() || !restriction().isEmpty())
      return;
    const auto selected = selection();
    const auto &report = plan->report();
    const auto amount = report.estimate(selected);
    if (!amount.items)
      return;
    if (!current())
      return stale();

    QStringList paths;
    for (const auto &row : report.items)
      if (row.state == st::State::Eligible && selected.contains(row.kind))
        paths << tr("%1 · %2 · %3")
                     .arg(category(row.kind), sizeText(row.allocatedBytes),
                          QDir::toNativeSeparators(row.path));
    const QLocale locale;
    auto *box = new QMessageBox(QMessageBox::Warning, tr("确认永久删除文件"),
                                tr("永久删除所选 %1 项（%2 个文件），预计释放 %3？")
                                    .arg(locale.toString(amount.items), locale.toString(amount.files),
                                         sizeText(amount.allocatedBytes)),
                                QMessageBox::Cancel, q);
    confirmation = box;
    box->setObjectName("storageConfirmation");
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->setTextFormat(Qt::PlainText);
    box->setInformativeText(tr("请先退出游戏并停止下载。展开详情，核对所有游戏目录中要删除的文件。"
                               "文件不会进入回收站，删除后无法恢复。"));
    box->setDetailedText(paths.join('\n'));
    auto *proceed = box->addButton(tr("永久删除"), QMessageBox::DestructiveRole);
    proceed->setObjectName("storageConfirmDelete");
    box->setDefaultButton(QMessageBox::Cancel);
    box->setEscapeButton(QMessageBox::Cancel);
    connect(box, &QMessageBox::finished, q, [this, box, proceed, selected] {
      if (confirmation != box)
        return;
      confirmation.clear();
      if (box->clickedButton() != proceed) {
        controls();
        return;
      }
      auto latest = current();
      if (!latest || !q->canWrite() || !restriction().isEmpty() || selected != selection())
        return stale();
      // 预览线程已经结束，回收线程尚未启动。只切换到刚核验过的回调，避免沿用旧授权。
      // 原预览中的路径、引用基线、文件身份与候选集合保持不变。
      sources->readReferences = std::move(latest->request.readReferences);
      sources->reserve = std::move(latest->request.reserve);
      reclaim(selected);
    });
    controls();
    box->open();
  }

  void reclaim(const QSet<Kind> &selected) {
    status->setText(tr("正在检查文件是否仍在使用，删除前可取消。"));
    run(
        [approved = *plan, selected](st::Cancel token) {
          return st::reclaim(approved, selected, st::Confirmation::DeletePermanently, token);
        },
        [this, roots = baseline->snapshot.request.roots](st::Result<st::Estimate> result, bool) {
          // 即使提交中断，也可能已有部分文件被永久删除。旧预览在任何情况下均不可重用。
          resetReport();
          QPointer<Section> alive(q);
          const auto notify = services.afterReclaim;
          notify(roots);
          if (!alive)
            return;
          if (!result)
            return stale(tr("清理未完成。请查看详情并重新扫描。"), result.error());
          clearChoices();
          scan(
              tr("已永久删除 %1 个文件，原占用空间 %2。")
                  .arg(QLocale().toString(result->files), sizeText(result->allocatedBytes)));
        });
  }

  void openInstance(bool automatic) {
    if (stop || confirmation || !q->canWrite() || !selection().isEmpty() || !permitted(automatic))
      return;
    if (!current())
      return stale();
    status->setText(tr("正在核对选中实例…"));
    run([selected = *target](st::Cancel) { return identify(selected.root, selected.game); },
        [this, automatic](std::optional<Target> checked, bool cancelled) {
          if (invalidated || !current() || !permitted(automatic) || checked != target)
            return stale(tr("选中实例已变更或目录被替换，请重新选择后扫描。"));
          if (cancelled) {
            status->setText(tr("已取消打开实例设置。"));
            controls();
            return;
          }
          const auto open = automatic ? services.openAutomation : services.openLifecycle;
          QPointer<Section> alive(q);
          const bool accepted = open(*checked, q);
          if (!alive || !plan)
            return;
          if (!accepted) {
            status->setText(tr("无法打开此实例的设置。请检查实例是否正在使用，以及你是否有操作权限。"));
            controls(Error::Operation);
            return;
          }
          status->setText(tr("更改备份或自动任务设置后，请重新扫描。"));
          controls();
        });
  }
};

StorageSettingsSection::StorageSettingsSection(const AppContext &context, Services services, QWidget *parent)
    : SettingsSection(SaveMode::Managed, parent),
      d(std::make_unique<Private>(this, context, std::move(services))) {
  setObjectName("storageSettingsSection");
  if (d->services.observe)
    d->services.observe(*this);
}

StorageSettingsSection::~StorageSettingsSection() {
  if (d->stop)
    d->stop->store(true);
}

void StorageSettingsSection::invalidate() {
  if (d->stop) {
    d->invalidated = true;
    d->cancelWork();
  } else if (d->baseline) {
    auto box = d->confirmation;
    d->confirmation.clear();
    if (box)
      box->reject();
    d->stale();
  }
}

SettingsPage::Page makeStorageSettingsPage(const AppContext &context,
                                           StorageSettingsSection::Services services) {
  return {"storage", StorageSettingsSection::tr("存储与备份"),
          LauncherIcon::make(LauncherIcon::Storage), 70,
          [&context, services = std::move(services)](QWidget *parent) {
            return new StorageSettingsSection(context, services, parent);
          }};
}
