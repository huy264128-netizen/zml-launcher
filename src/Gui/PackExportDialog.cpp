#include "Gui/PackExportDialog.hpp"
#include "LauncherSpacing_p.hpp"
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
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStackedWidget>
#include <QTabWidget>
#include <QTextDocument>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QtConcurrentRun>

namespace {
QString sizeText(qint64 bytes) {
  const QLocale locale;
  return bytes < 1024 ? locale.toString(bytes) + QStringLiteral(" B")
                      : locale.formattedDataSize(bytes);
}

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
  auto *scroll = new QScrollArea;
  scroll->setFrameShape(QFrame::NoFrame);
  scroll->setWidgetResizable(true);
  scroll->setWidget(form);
  layout->addWidget(scroll, 1);
  auto *body = new QVBoxLayout(form);
  body->setContentsMargins(0, 0, 0, 0);
  auto *heading = label();
  auto font = heading->font();
  font.setBold(true);
  font.setPointSize(font.pointSize() + 2);
  heading->setFont(font);
  const auto metrics = heading->fontMetrics();
  const auto original = game.dirName();
  const auto shortened = metrics.elidedText(original, Qt::ElideMiddle, 48 * metrics.averageCharWidth());
  heading->setText(tr("当前实例 · %1").arg(shortened));
  heading->setToolTip(Qt::convertFromPlainText(original));
  heading->setAccessibleName(tr("当前实例 · %1").arg(original));
  heading->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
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
  fields->addWidget(label(tr("整合包名称")), 0, 0);
  fields->addWidget(name, 0, 1);
  fields->addWidget(label(tr("整合包版本")), 0, 2);
  fields->addWidget(versionId, 0, 3);
  lookup = new QComboBox;
  lookup->setObjectName("packExportLookup");
  lookup->addItem(tr("离线预览（不核对下载链接）"), int(PackExport::Lookup::Offline));
  lookup->addItem(tr("联网核对有 Modrinth 来源记录的文件"), int(PackExport::Lookup::Modrinth));
  lookup->addItem(tr("联网核对 Modrinth 文件，并查找本地 JAR 和 ZIP 的来源"),
                  int(PackExport::Lookup::IncludeUnknown));
  fields->addWidget(label(tr("核对范围")), 1, 0);
  fields->addWidget(lookup, 1, 1, 1, 3);
  previewButton = button(tr("预览内容"), "packExportPreview", &PackExportDialog::scan);
  fields->addWidget(previewButton, 1, 4);
  fields->setColumnStretch(1, 2);
  fields->setColumnStretch(3, 1);
  body->addLayout(fields);
  body->addWidget(label(tr("联网预览会发送文件校验值和项目 ID 来查询 Modrinth。模组、资源包和光影包只写入下载链接，安装时再下载。")));
  summary = label();
  summary->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
  summary->setObjectName("packExportSummary");
  body->addWidget(summary);
  pages = new QStackedWidget;
  body->addWidget(pages, 1);
  auto *guide = new QGroupBox(tr("导出前检查"));
  auto *steps = new QVBoxLayout(guide);
  steps->setContentsMargins(LauncherSpacing::dialog);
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
  step(tr("1   核对下载来源"), tr("离线预览不会核对下载链接。CurseForge 文件需单独安装。"));
  step(tr("2   选择要分享的配置"), tr("默认不导出配置。请在「配置文件」中勾选要分享的文件。"));
  step(tr("3   检查清单并导出"), tr("请检查「待处理」列表，并选择游戏目录以外的保存位置。"));
  steps->addStretch();
  pages->addWidget(guide);
  tabs = new QTabWidget;
  tabs->setObjectName("packExportTabs");
  pages->addWidget(tabs);
  downloads = table(
      "packExportDownloads",
      {tr("安装路径"), tr("项目 ID"), tr("版本"), tr("版本 ID"), tr("大小"), tr("客户端"), tr("服务端")}, 0);
  tabs->addTab(downloads, tr("安装时下载"));

  auto *manual = new QWidget;
  auto *row = new QVBoxLayout(manual);
  row->addWidget(label(tr("以下项目未打包。请按说明核对文件，需要时遵照原项目许可手动安装。")));
  issues = table("packExportIssues", {tr("相关路径"), tr("原因与处理办法")}, 1);
  issues->setWordWrap(false);
  row->addWidget(issues, 1);
  row->addWidget(button(tr("复制待处理清单"), "packExportCopy",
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
  review->addWidget(label(tr("选择文件查看内容。请只勾选有权分享且不含隐私信息的配置。"
                             "自动检查可能漏掉第三方模组中的私人数据。")));
  auto *split = new QSplitter(Qt::Horizontal);
  configs = table("packExportOverrides", {tr("包内路径"), tr("大小")}, 0);
  contents = viewer("packExportContents");
  contents->setPlaceholderText(tr("选择配置文件查看内容"));
  split->addWidget(configs);
  split->addWidget(contents);
  split->setStretchFactor(0, 1);
  split->setStretchFactor(1, 1);
  review->addWidget(split, 1);
  tabs->addTab(overrides, tr("配置文件"));
  index = viewer("packExportIndex");
  tabs->addTab(index, "modrinth.index.json");

  auto *dropped = new QWidget;
  auto *excludedLayout = new QVBoxLayout(dropped);
  excludedLayout->addWidget(
      label(tr("不导出存档、日志、截图、账号、本机游戏选项和启动器设置。")));
  excluded = table("packExportExcluded", {tr("已略过的路径"), tr("原因")}, 1);
  excludedLayout->addWidget(excluded, 1);
  tabs->addTab(dropped, tr("已排除"));

  allowPartial = new QCheckBox(tr("我会手动核对或补装待处理项，仍要导出标为「不完整」的整合包"));
  allowPartial->setObjectName("packExportAllowIncomplete");
  body->addWidget(allowPartial);
  auto *output = new QHBoxLayout;
  output->addWidget(label(tr("保存到")));
  destination = new QLineEdit;
  destination->setObjectName("packExportDestination");
  destination->setPlaceholderText(tr("在游戏目录外选择新的 .mrpack 文件"));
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
  status->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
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
  connect(destination, &QLineEdit::textChanged, destination, [this](const QString &path) {
    destination->setToolTip(Qt::convertFromPlainText(path));
  });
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
  status->setText(tr("导出前请退出游戏。"));
}

void PackExportDialog::scan() {
  if (busy)
    return;
  clearPreview();
  setBusy(true, tr("正在核对实例、文件校验值和下载来源…"));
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
    auto *row = new QTreeWidgetItem(
        downloads, {file.path, file.projectId, file.version, file.releaseId,
                    sizeText(file.entry.value("fileSize").toInteger()),
                    side(env.value("client").toString()), side(env.value("server").toString())});
    for (int column = 0; column < 4; ++column)
      row->setToolTip(column, Qt::convertFromPlainText(row->text(column)));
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
        configs, {"overrides/" + item.path, sizeText(item.utf8.size())});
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
  summary->setText(tr("%1   ·   安装时下载 %2 个文件   ·   已选 %3 个配置文件   ·   %4 项待处理")
                       .arg(versions.join(" / "))
                       .arg(plan->files().size())
                       .arg(selected.overrides.size())
                       .arg(plan->unresolved().size()));
  saveButton->setEnabled(false);
  if (!indexError.isEmpty())
    status->setText(indexError);
  else if (!plan->unresolved().isEmpty() && !selected.allowIncomplete)
    status->setText(tr("部分文件无法自动打包。请查看「待处理」，解决问题后重新预览，或勾选手动处理并导出不完整的整合包。"));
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
  const auto displayPath = QDir::toNativeSeparators(path);
  const bool incomplete = !plan->unresolved().isEmpty();
  auto text = tr("将写入 %1 个文件的下载链接和 %2 个配置文件。保存位置：\n%3")
                  .arg(plan->files().size())
                  .arg(selected.overrides.size())
                  .arg(displayPath);
  if (incomplete)
    text += tr("\n\n此包不完整。%1 项需要手动检查或补装。").arg(plan->unresolved().size());
  if (!selected.overrides.isEmpty())
    text += tr("\n请确认已逐项检查配置，不含隐私信息且有权分享。");
  QMessageBox confirm(QMessageBox::Question, tr("确认导出"), text, QMessageBox::Yes | QMessageBox::Cancel,
                      this);
  confirm.setObjectName("packExportConfirm");
  confirm.setTextFormat(Qt::PlainText);
  confirm.setDefaultButton(QMessageBox::Cancel);
  confirm.button(QMessageBox::Yes)->setText(incomplete ? tr("导出不完整的整合包") : tr("导出"));
  confirm.button(QMessageBox::Cancel)->setText(tr("返回检查"));
  // Qt 的纯文本确认框可能裁掉没有空格的长文件名。按实际正文宽度补足折行高度。
  QTimer::singleShot(0, &confirm, [&confirm] {
    for (auto *label : confirm.findChildren<QLabel *>()) {
      if (label->text() != confirm.text() || label->minimumSizeHint().width() <= label->width())
        continue;
      const int width = label->contentsRect().width();
      const auto wrapped = label->fontMetrics().boundingRect(
          QRect(0, 0, width, 0), Qt::TextWrapAnywhere, label->text());
      label->setMinimumHeight(qMax(label->heightForWidth(width), wrapped.height()));
    }
  });
  if (confirm.exec() != QMessageBox::Yes)
    return;
  setBusy(true, tr("正在复核并写入整合包…"));
  using Result = std::expected<void, QString>;
  auto *watcher = new QFutureWatcher<Result>(this);
  connect(watcher, &QFutureWatcher<Result>::finished, this, [this, watcher, displayPath, incomplete] {
    const auto result = watcher->result();
    watcher->deleteLater();
    setBusy(false, {});
    updateSelection();
    if (!result)
      status->setText(result.error());
    else {
      saveButton->setEnabled(false);
      // 完整路径可在保存位置中选取和复制，状态栏给后续提示保留空间。
      const auto location = status->fontMetrics().elidedText(
          displayPath, Qt::ElideMiddle, status->width() * 2 / 3);
      status->setText(incomplete ? tr("已导出不完整的整合包，保存位置为 %1。请复制并保留「待处理」清单。").arg(location)
                                 : tr("已按预览导出：%1").arg(location));
    }
  });
  watcher->setFuture(QtConcurrent::run([snapshot = *plan, selected, path, token = stop.get_token()] {
    return snapshot.write(selected, path, token);
  }));
}
