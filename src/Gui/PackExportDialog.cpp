#include "Gui/PackExportDialog.hpp"
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QGridLayout>
#include <QGroupBox>
#include <QHeaderView>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMap>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStackedWidget>
#include <QTabWidget>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QtConcurrentRun>

namespace {
QLabel *label(const QString &text = {}) {
  auto *item = new QLabel(text);
  item->setTextFormat(Qt::PlainText);
  item->setWordWrap(true);
  return item;
}

QTreeWidget *table(const char *name, const QStringList &columns, int stretch) {
  auto *list = new QTreeWidget;
  list->setObjectName(name);
  list->setRootIsDecorated(false);
  list->setUniformRowHeights(true);
  list->setAlternatingRowColors(true);
  list->setHeaderLabels(columns);
  list->header()->setStretchLastSection(false);
  list->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
  list->header()->setSectionResizeMode(stretch, QHeaderView::Stretch);
  list->header()->setMaximumSectionSize(380);
  list->setTextElideMode(Qt::ElideMiddle);
  return list;
}

QPlainTextEdit *viewer(const char *name) {
  auto *text = new QPlainTextEdit;
  text->setObjectName(name);
  text->setReadOnly(true);
  text->setLineWrapMode(QPlainTextEdit::NoWrap);
  return text;
}

QString side(const QString &value) {
  if (value == "required")
    return QObject::tr("必需");
  if (value == "optional")
    return QObject::tr("可选");
  return QObject::tr("不支持");
}
} // namespace

PackExportDialog::PackExportDialog(QDir directory, QWidget *parent)
    : QDialog(parent), game(std::move(directory)) {
  setObjectName("packExportDialog");
  setWindowTitle(tr("导出 Modrinth 整合包"));
  resize(850, 650);
  auto *layout = new QVBoxLayout(this);
  form = new QWidget;
  layout->addWidget(form, 1);
  auto *body = new QVBoxLayout(form);
  body->setContentsMargins(0, 0, 0, 0);
  auto *heading = label(tr("当前实例 · %1").arg(game.dirName()));
  auto font = heading->font();
  font.setBold(true);
  font.setPointSize(font.pointSize() + 2);
  heading->setFont(font);
  body->addWidget(heading);

  auto button = [this](const QString &text, const char *objectName, auto action) {
    auto *widget = new QPushButton(text);
    widget->setObjectName(objectName);
    widget->setAutoDefault(false);
    connect(widget, &QPushButton::clicked, this, action);
    return widget;
  };
  auto *fields = new QGridLayout;
  name = new QLineEdit(game.dirName());
  name->setObjectName("packExportName");
  name->setMaxLength(200);
  versionId = new QLineEdit;
  versionId->setObjectName("packExportVersion");
  versionId->setPlaceholderText(tr("如 1.0.0"));
  versionId->setMaxLength(128);
  fields->addWidget(label(tr("包名称")), 0, 0);
  fields->addWidget(name, 0, 1);
  fields->addWidget(label(tr("包版本号")), 0, 2);
  fields->addWidget(versionId, 0, 3);
  lookup = new QComboBox;
  lookup->setObjectName("packExportLookup");
  lookup->addItem(tr("仅离线预览"), int(PackExport::Lookup::Offline));
  lookup->addItem(tr("联网核对已记录的 Modrinth 文件"), int(PackExport::Lookup::Modrinth));
  lookup->addItem(tr("联网核对 Modrinth 文件及来源未知的本地 JAR / ZIP"),
                  int(PackExport::Lookup::IncludeUnknown));
  fields->addWidget(label(tr("核对范围")), 1, 0);
  fields->addWidget(lookup, 1, 1, 1, 3);
  previewButton = button(tr("预览内容"), "packExportPreview", &PackExportDialog::scan);
  fields->addWidget(previewButton, 1, 4);
  fields->setColumnStretch(1, 2);
  fields->setColumnStretch(3, 1);
  body->addLayout(fields);
  body->addWidget(label(tr("联网预览向已启用的 Modrinth 源发送所选范围的 SHA-512 摘要和项目 ID。"
                           "归档只引用核实过的下载地址，不附带 JAR、资源包或光影包原件。")));
  summary = label();
  summary->setObjectName("packExportSummary");
  body->addWidget(summary);
  pages = new QStackedWidget;
  body->addWidget(pages, 1);
  auto *guide = new QGroupBox(tr("导出前检查"));
  auto *steps = new QVBoxLayout(guide);
  steps->setContentsMargins(20, 18, 20, 18);
  auto step = [&](const QString &title, const QString &text) {
    auto *caption = label(title);
    auto font = caption->font();
    font.setBold(true);
    caption->setFont(font);
    steps->addWidget(caption);
    steps->addWidget(label(text));
    steps->addSpacing(12);
  };
  steps->addStretch();
  step(tr("1   核对下载来源"), tr("离线预览会把下载项列入待处理清单。联网预览可核对项目、版本和文件摘要。"
                                  "已知的 CurseForge 文件需从原项目单独安装。"));
  step(tr("2   选择要分享的配置"), tr("默认不附带配置。预览后，在“覆盖文件”中查看原文并逐项勾选。"
                                      "存档、账号、日志、截图和启动器设置始终排除。"));
  step(tr("3   检查清单并导出"), tr("填写包版本号，选择游戏目录以外的新文件。存在未核实的项目时，"
                                    "请先解决问题，或保留手动处理清单并确认导出不完整包。"));
  steps->addStretch();
  pages->addWidget(guide);
  tabs = new QTabWidget;
  tabs->setObjectName("packExportTabs");
  pages->addWidget(tabs);
  downloads = table(
      "packExportDownloads",
      {tr("下载路径"), tr("项目"), tr("版本"), tr("发布 ID"), tr("大小"), tr("客户端"), tr("服务端")}, 0);
  tabs->addTab(downloads, tr("下载引用"));

  auto *manual = new QWidget;
  auto *row = new QVBoxLayout(manual);
  row->addWidget(label(tr("这些文件或前置未随包提供。请取得原项目许可后单独安装，或处理原因后重新预览。")));
  issues = table("packExportIssues", {tr("相关路径"), tr("原因与处理办法")}, 1);
  issues->setUniformRowHeights(false);
  issues->setWordWrap(true);
  row->addWidget(issues, 1);
  row->addWidget(button(tr("复制手动处理清单"), "packExportCopy",
                        [this] {
                          if (plan && !plan->unresolved().isEmpty()) {
                            QApplication::clipboard()->setText(plan->manualChecklist());
                            status->setText(tr("已复制相对路径和处理说明。请检查后再分享。"));
                          }
                        }),
                 0, Qt::AlignLeft);
  tabs->addTab(manual, tr("待处理"));

  auto *overrides = new QWidget;
  auto *review = new QVBoxLayout(overrides);
  review->addWidget(label(tr("点击文件查看原文。仅勾选已确认可分发、无隐私信息的配置。"
                             "自动筛选可能遗漏第三方模组的私人数据。")));
  auto *split = new QSplitter(Qt::Horizontal);
  configs = table("packExportOverrides", {tr("写入路径"), tr("大小")}, 0);
  contents = viewer("packExportContents");
  contents->setPlaceholderText(tr("选择配置以检查内容"));
  split->addWidget(configs);
  split->addWidget(contents);
  split->setStretchFactor(0, 1);
  split->setStretchFactor(1, 1);
  review->addWidget(split, 1);
  tabs->addTab(overrides, tr("覆盖文件"));
  index = viewer("packExportIndex");
  tabs->addTab(index, "modrinth.index.json");

  auto *dropped = new QWidget;
  auto *excludedLayout = new QVBoxLayout(dropped);
  excludedLayout->addWidget(
      label(tr("仅扫描已启用的 mods、resourcepacks、shaderpacks 及 config、defaultconfigs。"
               "存档、日志、截图、账号、本机游戏选项和启动器配置不写入归档。")));
  excluded = table("packExportExcluded", {tr("已略过的路径"), tr("原因")}, 1);
  excludedLayout->addWidget(excluded, 1);
  tabs->addTab(dropped, tr("排除项"));

  allowPartial = new QCheckBox(tr("我会手动处理待办项，允许导出标为“不完整”的包"));
  allowPartial->setObjectName("packExportAllowIncomplete");
  body->addWidget(allowPartial);
  auto *output = new QHBoxLayout;
  output->addWidget(label(tr("输出文件")));
  destination = new QLineEdit;
  destination->setObjectName("packExportDestination");
  destination->setPlaceholderText(tr("请选择游戏根目录以外的 .mrpack 新文件"));
  output->addWidget(destination, 1);
  output->addWidget(button(tr("选择位置…"), "packExportBrowse", [this] {
    auto path = QFileDialog::getSaveFileName(this, tr("保存为新的 .mrpack"), destination->text(),
                                             tr("Modrinth 整合包 (*.mrpack)"), nullptr,
                                             QFileDialog::DontConfirmOverwrite);
    if (path.isEmpty())
      return;
    if (!path.endsWith(".mrpack", Qt::CaseInsensitive))
      path += ".mrpack";
    if (QFileInfo::exists(path)) {
      status->setText(tr("目标已存在，请选择新文件。"));
      return;
    }
    destination->setText(QDir::toNativeSeparators(path));
  }));
  body->addLayout(output);
  status = label();
  status->setTextInteractionFlags(Qt::TextSelectableByMouse);
  status->setObjectName("packExportStatus");
  layout->addWidget(status);
  auto *actions = new QHBoxLayout;
  progress = new QProgressBar;
  progress->setRange(0, 0);
  progress->hide();
  actions->addWidget(progress, 1);
  actions->addStretch();
  saveButton = button(tr("导出…"), "packExportSave", &PackExportDialog::save);
  closeButton = button(tr("关闭"), "packExportClose", &PackExportDialog::reject);
  actions->addWidget(saveButton);
  actions->addWidget(closeButton);
  layout->addLayout(actions);

  connect(lookup, &QComboBox::currentIndexChanged, this, &PackExportDialog::clearPreview);
  connect(name, &QLineEdit::textChanged, this, &PackExportDialog::refreshIndex);
  connect(versionId, &QLineEdit::textChanged, this, &PackExportDialog::refreshIndex);
  connect(destination, &QLineEdit::textChanged, this, &PackExportDialog::updateSelection);
  connect(allowPartial, &QCheckBox::toggled, this, &PackExportDialog::updateSelection);
  connect(configs, &QTreeWidget::itemChanged, this, &PackExportDialog::updateSelection);
  connect(configs, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem *item) {
    const auto row = configs->indexOfTopLevelItem(item);
    contents->setPlainText(plan && row >= 0 ? QString::fromUtf8(plan->candidates().at(row).utf8) : QString{});
  });
  clearPreview();
}

PackExportDialog::~PackExportDialog() { stop.request_stop(); }

void PackExportDialog::reject() {
  if (!busy) {
    QDialog::reject();
    return;
  }
  stop.request_stop();
  closeButton->setEnabled(false);
  status->setText(tr("正在取消，请稍候…"));
}

void PackExportDialog::setBusy(bool value, const QString &message) {
  busy = value;
  form->setEnabled(!value);
  saveButton->setEnabled(false);
  closeButton->setEnabled(true);
  closeButton->setText(value ? tr("取消操作") : tr("关闭"));
  progress->setVisible(value);
  status->setText(message);
  if (value)
    stop = std::stop_source{};
}

void PackExportDialog::clearPreview() {
  plan.reset();
  downloads->clear();
  issues->clear();
  configs->clear();
  contents->clear();
  excluded->clear();
  index->clear();
  summary->clear();
  pages->setCurrentIndex(0);
  tabs->setCurrentIndex(0);
  tabs->setEnabled(false);
  allowPartial->setChecked(false);
  allowPartial->hide();
  saveButton->setEnabled(false);
  status->setText(tr("请先关闭游戏，选择核对范围后点击“预览内容”。"));
}

void PackExportDialog::scan() {
  if (busy)
    return;
  clearPreview();
  setBusy(true, tr("正在检查实例、文件摘要和来源…"));
  using Result = std::expected<PackExport, QString>;
  auto *watcher = new QFutureWatcher<Result>(this);
  connect(watcher, &QFutureWatcher<Result>::finished, this, [this, watcher] {
    auto result = watcher->result();
    watcher->deleteLater();
    setBusy(false, {});
    if (!result) {
      status->setText(result.error());
      return;
    }
    plan.emplace(std::move(*result));
    showPlan();
  });
  const auto mode = static_cast<PackExport::Lookup>(lookup->currentData().toInt());
  watcher->setFuture(QtConcurrent::run(
      [dir = game, mode, token = stop.get_token()] { return PackExport::preview(dir, mode, token); }));
}

void PackExportDialog::showPlan() {
  pages->setCurrentWidget(tabs);
  tabs->setEnabled(true);
  for (const auto &file : plan->files()) {
    const auto env = file.entry.value("env").toObject();
    new QTreeWidgetItem(downloads,
                        {file.path, file.projectId, file.version, file.releaseId,
                         QLocale().formattedDataSize(file.entry.value("fileSize").toInteger()),
                         side(env.value("client").toString()), side(env.value("server").toString())});
  }
  auto addIssue = [](QTreeWidget *list, const PackExport::Issue &issue) {
    auto *item = new QTreeWidgetItem(list, {issue.path, issue.reason});
    item->setToolTip(0, issue.path);
    item->setToolTip(1, issue.reason);
  };
  for (const auto &issue : plan->unresolved())
    addIssue(issues, issue);
  for (const auto &issue : plan->excluded())
    addIssue(excluded, issue);
  const QSignalBlocker block(configs);
  for (const auto &item : plan->candidates()) {
    auto *line = new QTreeWidgetItem(
        configs, {"overrides/" + item.path, QLocale().formattedDataSize(item.utf8.size())});
    line->setToolTip(0, line->text(0));
    line->setCheckState(0, Qt::Unchecked);
  }
  const bool incomplete = !plan->unresolved().isEmpty();
  tabs->setTabEnabled(1, incomplete);
  tabs->setCurrentIndex(incomplete ? 1 : downloads->topLevelItemCount() ? 0 : 2);
  allowPartial->setVisible(incomplete);
  refreshIndex();
}

PackExport::Selection PackExportDialog::selection() const {
  PackExport::Selection selected{
      name->text().trimmed(), versionId->text().trimmed(), {}, allowPartial->isChecked()};
  if (plan)
    for (int i = 0; i < configs->topLevelItemCount(); ++i)
      if (configs->topLevelItem(i)->checkState(0) == Qt::Checked)
        selected.overrides.insert(plan->candidates().at(i).path);
  return selected;
}

// 路径与覆盖文件选择不影响清单，避免每次输入都重建大型 JSON 文档。
void PackExportDialog::refreshIndex() {
  if (busy || !plan)
    return;
  const auto result = plan->manifest(name->text().trimmed(), versionId->text().trimmed());
  indexError = result ? QString{} : result.error();
  index->setPlainText(result ? QString::fromUtf8(QJsonDocument(*result).toJson()) : indexError);
  updateSelection();
}

void PackExportDialog::updateSelection() {
  if (busy || !plan)
    return;
  const auto selected = selection();
  const auto &deps = plan->dependencies();
  QStringList versions{"Minecraft " + deps.value("minecraft").toString()};
  static const QMap<QString, QString> loaders{
      {"fabric-loader", "Fabric"}, {"quilt-loader", "Quilt"}, {"forge", "Forge"}, {"neoforge", "NeoForge"}};
  for (auto it = loaders.cbegin(); it != loaders.cend(); ++it)
    if (deps.contains(it.key()))
      versions << it.value() + ' ' + deps.value(it.key()).toString();
  summary->setText(tr("%1   ·   %2 个下载引用   ·   %3 个覆盖文件   ·   %4 项待处理")
                       .arg(versions.join(" / "))
                       .arg(plan->files().size())
                       .arg(selected.overrides.size())
                       .arg(plan->unresolved().size()));
  saveButton->setEnabled(false);
  if (!indexError.isEmpty())
    status->setText(indexError);
  else if (!plan->unresolved().isEmpty() && !selected.allowIncomplete)
    status->setText(tr("存在未解析项目。请检查“待处理”列表，处理后重新预览或确认手动补装。"));
  else if (destination->text().trimmed().isEmpty())
    status->setText(tr("请选择输出位置。已存在的文件不会被覆盖。"));
  else {
    status->setText(tr("请确认清单和勾选配置均可分享。导出前将重新检查文件。"));
    saveButton->setEnabled(true);
  }
}

void PackExportDialog::save() {
  if (busy || !plan || !saveButton->isEnabled())
    return;
  const auto selected = selection();
  const auto path = QDir::fromNativeSeparators(destination->text());
  const bool incomplete = !plan->unresolved().isEmpty();
  auto text = tr("将 %1 个下载引用和 %2 个配置文件写入新文件：\n%3")
                  .arg(plan->files().size())
                  .arg(selected.overrides.size())
                  .arg(path);
  if (incomplete)
    text += tr("\n\n此包不完整。%1 项需要手动检查或补装。").arg(plan->unresolved().size());
  if (!selected.overrides.isEmpty())
    text += tr("\n请确认已逐项检查配置，不含隐私信息且有权分享。");
  QMessageBox confirm(QMessageBox::Question, tr("确认导出"), text, QMessageBox::Yes | QMessageBox::Cancel,
                      this);
  confirm.setObjectName("packExportConfirm");
  confirm.setTextFormat(Qt::PlainText);
  confirm.setDefaultButton(QMessageBox::Cancel);
  confirm.button(QMessageBox::Yes)->setText(incomplete ? tr("导出不完整包") : tr("导出"));
  confirm.button(QMessageBox::Cancel)->setText(tr("返回检查"));
  if (confirm.exec() != QMessageBox::Yes)
    return;
  setBusy(true, tr("正在复核并写入整合包…"));
  using Result = std::expected<void, QString>;
  auto *watcher = new QFutureWatcher<Result>(this);
  connect(watcher, &QFutureWatcher<Result>::finished, this, [this, watcher, path, incomplete] {
    const auto result = watcher->result();
    watcher->deleteLater();
    setBusy(false, {});
    updateSelection();
    if (!result)
      status->setText(result.error());
    else {
      saveButton->setEnabled(false);
      status->setText(incomplete ? tr("已导出不完整包，请保留手动处理清单：%1").arg(path)
                                 : tr("已按预览导出：%1").arg(path));
    }
  });
  watcher->setFuture(QtConcurrent::run([snapshot = *plan, selected, path, token = stop.get_token()] {
    return snapshot.write(selected, path, token);
  }));
}
