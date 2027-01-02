#include "Gui/InstanceLifecycleDialog.hpp"
#include "GameInstance/LoaderDisplayName.hpp"
#include <QCoreApplication>
#include <QAbstractTableModel>
#include <QDialogButtonBox>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSortFilterProxyModel>
#include <QTableView>
#include <QTextDocument>
#include <QVBoxLayout>

namespace lc = zml::lifecycle;
namespace {
QString describe(const QJsonValue &value, bool detail = false) {
  if (value.isUndefined())
    return QStringLiteral("—");
  if (value.isBool())
    return value.toBool() ? QObject::tr("开启") : QObject::tr("关闭", "off");
  if (value.isString())
    return value.toString().isEmpty() ? QObject::tr("自动") : value.toString();
  if (value.isArray()) {
    QStringList args;
    for (const auto &row : value.toArray())
      for (const auto &arg : row.toObject()["arguments"].toArray())
        args << arg.toString();
    return args.isEmpty() ? QObject::tr("默认参数") : args.join(" ");
  }
  const auto ref = value.toObject();
  const auto mod = ref["mod"].toObject();
  QStringList parts;
  if (!mod.isEmpty()) {
    parts << (mod["enabled"].toBool() ? QObject::tr("启用") : QObject::tr("禁用"));
    if (const auto name = mod["displayName"].toString(); !name.isEmpty())
      parts << name;
    if (const auto version = mod["version"].toString(); !version.isEmpty())
      parts << version;
    if (const auto loader = mod["loader"].toString(); !loader.isEmpty())
      parts << zml::loaderDisplayName(loader);
    if (const auto source = mod["sourceId"].toString(); !source.isEmpty())
      parts << QObject::tr("来源：%1").arg(source);
    if (const auto project = mod["projectId"].toString(); !project.isEmpty())
      parts << QObject::tr("项目编号：%1").arg(project);
    if (const auto release = mod["releaseId"].toString(); !release.isEmpty())
      parts << QObject::tr("版本编号：%1").arg(release);
    if (detail && ref.contains("modified"))
      parts << QObject::tr("修改时间：%1").arg(
                   QDateTime::fromMSecsSinceEpoch(ref["modified"].toInteger()).toString(Qt::ISODateWithMs));
  }
  const auto sha = ref["sha256"].toString();
  const auto bytes = ref["bytes"].toInteger();
  const QLocale locale;
  parts << (bytes < 1024 ? locale.toString(bytes) + QStringLiteral(" B") : locale.formattedDataSize(bytes));
  parts << (detail ? "SHA-256 " + sha : sha.left(12));
  return parts.join(" · ");
}

QString fieldName(const lc::SnapshotChange &change) {
  const auto &name = change.key;
  if (change.area == lc::ChangeArea::File || change.area == lc::ChangeArea::Mod)
    return name;
  if (name == "mmcPatchHash") return QStringLiteral("MMC");
  if (name == "minecraftVersion")
    return QObject::tr("Minecraft 版本");
  if (change.area == lc::ChangeArea::Version && name.endsWith("Version")) {
    const auto loader = name.chopped(7);
    return QObject::tr("%1 版本").arg(zml::loaderDisplayName(loader));
  }
  if (name == "selectedJvm")
    return QObject::tr("Java 路径");
  if (name == "useSandbox")
    return QObject::tr("使用操作系统沙盒");
  if (name == "usePrimeRun")
    return QStringLiteral("prime-run");
  if (name == "useGraalVM")
    return QObject::tr("使用 GraalVM 启动");
  if (name == "jvmArguments")
    return QObject::tr("JVM 参数");
  return name;
}

// 对大存档按可见行生成文本，避免在界面线程创建数十万个项目控件。
class DifferenceModel final : public QAbstractTableModel {
  Q_DECLARE_TR_FUNCTIONS(DifferenceModel)
public:
  DifferenceModel(QList<lc::SnapshotChange> changes, QObject *parent)
      : QAbstractTableModel(parent), changes(std::move(changes)) {}
  int rowCount(const QModelIndex &parent) const override {
    return parent.isValid() ? 0 : int(changes.size());
  }
  int columnCount(const QModelIndex &parent) const override { return parent.isValid() ? 0 : 5; }
  QVariant headerData(int column, Qt::Orientation orientation, int role) const override {
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole)
      return {};
    return QStringList{tr("变更"), tr("范围"), tr("字段或路径"), tr("原内容"), tr("新内容")}.value(column);
  }
  QVariant data(const QModelIndex &index, int role) const override {
    if (!index.isValid() || (role != Qt::DisplayRole && role != Qt::UserRole))
      return {};
    auto change = changes.at(index.row());
    if (change.key == "mmcPatchHash") {
      if (change.before.isString()) change.before = change.before.toString().left(12);
      if (change.after.isString()) change.after = change.after.toString().left(12);
    }
    if (role == Qt::UserRole) {
      auto description =
          tr("%1\n原内容    %2\n新内容    %3")
              .arg(fieldName(change), describe(change.before, true), describe(change.after, true));
      if (!change.lines.isEmpty()) {
        description += tr("\n\n配置行变化（− 原行号，+ 新行号）");
        for (const auto &line : change.lines)
          description += QStringLiteral("\n%1 %2    %3")
                             .arg(line.kind == lc::ChangeKind::Removed ? "−" : "+",
                                  QString::number(line.line), line.text);
      }
      return description;
    }
    switch (index.column()) {
    case 0:
      return QStringList{tr("新增"), tr("修改"), tr("删除")}.value(int(change.kind));
    case 1:
      return QStringList{tr("版本"), tr("运行"), tr("模组"), tr("文件")}.value(int(change.area));
    case 2:
      return fieldName(change);
    case 3:
      return describe(change.before);
    case 4:
      return describe(change.after);
    default:
      return {};
    }
  }

private:
  QList<lc::SnapshotChange> changes;
};
} // namespace

void InstanceLifecycleDialog::showDifference(const lc::SnapshotDiff &diff, bool configuration) {
  auto *dialog = new QDialog(this);
  dialog->setAttribute(Qt::WA_DeleteOnClose);
  dialog->setObjectName("lifecycleDifference");
  dialog->setWindowTitle(configuration ? tr("配置修订版差异") : tr("快照与当前文件的差异"));
  dialog->resize(810, 515);
  auto *layout = new QVBoxLayout(dialog);
  auto *title = new QLabel;
  title->setTextFormat(Qt::PlainText);
  title->setWordWrap(true);
  auto font = title->font();
  font.setBold(true);
  title->setFont(font);
  const auto metrics = title->fontMetrics();
  const auto shorten = [&](const QString &name) {
    return metrics.elidedText(name, Qt::ElideMiddle, 40 * metrics.averageCharWidth());
  };
  const auto pattern = tr("从「%1」到「%2」的变化");
  const auto full = pattern.arg(diff.from, diff.to);
  title->setText(pattern.arg(shorten(diff.from), shorten(diff.to)));
  title->setAccessibleName(full);
  title->setToolTip(Qt::convertFromPlainText(full));
  layout->addWidget(title);
  const auto &counts = diff.counts;
  layout->addWidget(new QLabel(diff.entries.isEmpty() ? tr("内容一致，未发现变化。")
                                                      : tr("新增 %1 项    修改 %2 项    删除 %3 项")
                                                            .arg(counts.added)
                                                            .arg(counts.modified)
                                                            .arg(counts.removed)));
  auto *filter = new QLineEdit;
  filter->setPlaceholderText(tr("筛选字段或文件路径"));
  filter->setClearButtonEnabled(true);
  layout->addWidget(filter);

  auto *view = new QTableView;
  view->setObjectName("lifecycleDifferenceTable");
  auto *proxy = new QSortFilterProxyModel(view);
  proxy->setSourceModel(new DifferenceModel(diff.entries, proxy));
  proxy->setFilterKeyColumn(2);
  proxy->setFilterCaseSensitivity(Qt::CaseInsensitive);
  connect(filter, &QLineEdit::textChanged, proxy, &QSortFilterProxyModel::setFilterFixedString);
  view->setModel(proxy);
  view->setSelectionMode(QAbstractItemView::SingleSelection);
  view->setSelectionBehavior(QAbstractItemView::SelectRows);
  view->setEditTriggers(QAbstractItemView::NoEditTriggers);
  view->setAlternatingRowColors(true);
  view->setWordWrap(false);
  view->verticalHeader()->hide();
  view->horizontalHeader()->setResizeContentsPrecision(0);
  view->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
  view->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
  view->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
  view->setColumnWidth(3, 175);
  view->setColumnWidth(4, 175);
  layout->addWidget(view, 1);
  auto *details = new QPlainTextEdit;
  details->setObjectName("lifecycleDifferenceDetail");
  details->setReadOnly(true);
  details->setMaximumHeight(172);
  layout->addWidget(details);
  connect(
      view->selectionModel(), &QItemSelectionModel::currentChanged, details,
      [details](const QModelIndex &index) { details->setPlainText(index.data(Qt::UserRole).toString()); });
  if (!diff.entries.isEmpty())
    view->setCurrentIndex(proxy->index(0, 0));
  auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close);
  buttons->button(QDialogButtonBox::Close)->setText(tr("关闭"));
  buttons->button(QDialogButtonBox::Close)->setDefault(true);
  connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
  auto *preview = buttons->addButton(configuration ? tr("预览回滚到所选修订版…") : tr("预览恢复快照…"),
                                     QDialogButtonBox::ActionRole);
  preview->setObjectName("lifecycleDifferencePreview");
  preview->setAutoDefault(false);
  connect(preview, &QPushButton::clicked, dialog, [this, dialog, configuration] {
    dialog->accept();
    recoverSnapshot(configuration);
  });
  layout->addWidget(buttons);
  dialog->open();
}
