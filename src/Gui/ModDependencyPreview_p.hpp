#pragma once

#include "ModLibrary/ModDependencyAudit.hpp"
#include <QDialog>
#include <QDialogButtonBox>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QShortcut>
#include <QVBoxLayout>

namespace ModDependencyPreview {
using namespace ModDependencyAudit;

// 查找框的回车只定位下一项，不能同时触发对话框的默认取消按钮。
class FindField final : public QLineEdit {
public:
  using QLineEdit::QLineEdit;

protected:
  void keyPressEvent(QKeyEvent *event) override {
    QLineEdit::keyPressEvent(event);
    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)
      event->accept();
  }
};

inline QString oneLine(QString text) {
  static const QRegularExpression controls(
      QStringLiteral(R"([\p{Cc}\p{Cf}\p{Zl}\p{Zp}])"));
  return text.replace(controls, QStringLiteral("�"));
}

inline QString describe(const Finding &entry, const QString &displayName,
                        bool resolved = false) {
  QString kind;
  switch (entry.kind) {
  case Kind::Required:
    kind = QObject::tr("硬依赖");
    break;
  case Kind::Optional:
    kind = QObject::tr("可选");
    break;
  case Kind::Incompatible:
    kind = QObject::tr("不兼容声明");
    break;
  default:
    kind = QObject::tr("未知");
  }
  QString reason;
  switch (entry.issue) {
  case Issue::Missing:
    reason = QObject::tr("前置缺失");
    break;
  case Issue::Disabled:
    reason = QObject::tr("仅找到已禁用项");
    break;
  case Issue::VersionMismatch:
    reason = QObject::tr("版本不兼容");
    break;
  case Issue::Conflict:
    reason = resolved ? QObject::tr("冲突可能解除") : QObject::tr("可能冲突");
    break;
  case Issue::Indirect:
    reason = QObject::tr("间接受影响");
    break;
  case Issue::Unknown:
    reason = QObject::tr("无法确认");
    break;
  }
  const auto path =
      entry.chain.isEmpty() ? entry.fileName : entry.chain.join(" → ");
  auto line = kind + " · " + reason + "   ";
  if (!displayName.isEmpty() && displayName != entry.fileName)
    line += displayName + "   ";
  line += path;
  if (entry.chain.value(1) != entry.target)
    line += "   [" + entry.target + "]";
  if (!entry.constraint.isEmpty() && entry.constraint != "*")
    line += " " + entry.constraint;
  if (!entry.alternatives.isEmpty())
    line += QObject::tr("   当前候选   ") + entry.alternatives.join(", ");
  return oneLine(line);
}

inline QDialog *create(QWidget *parent, const Report &report, Action action,
                       const QList<InstalledModInfo> &selection,
                       bool previewOnly) {
  auto *dialog = new QDialog(parent);
  dialog->setObjectName("modDependencyPreview");
  dialog->setAttribute(Qt::WA_DeleteOnClose);
  const auto verb = action == Action::Disable     ? QObject::tr("禁用")
                    : action == Action::Enable    ? QObject::tr("启用")
                    : action == Action::Uninstall ? QObject::tr("卸载")
                                                  : QObject::tr("切换");
  dialog->setWindowTitle(previewOnly ? QObject::tr("预览%1影响").arg(verb)
                                     : QObject::tr("检查模组依赖"));
  dialog->resize(760, 510);
  auto *layout = new QVBoxLayout(dialog);
  layout->setSpacing(10);
  auto label = [layout, dialog](const QString &text) {
    auto *value = new QLabel(text, dialog);
    value->setWordWrap(true);
    value->setTextFormat(Qt::PlainText);
    layout->addWidget(value);
  };

  QStringList required, optional, conflicts, unknown;
  QSet<QString> affected;
  QHash<QString, QString> names;
  for (const auto &item : report.before)
    if (item.record.enabled || !names.contains(item.record.fileName))
      names.insert(item.record.fileName, item.record.displayName);
  for (const auto &entry : report.changes) {
    const auto line = describe(entry, names.value(entry.fileName));
    if (entry.issue == Issue::Unknown)
      unknown << line;
    else if (entry.kind == Kind::Optional)
      optional << line;
    else if (entry.kind == Kind::Incompatible)
      conflicts << line;
    else
      required << line;
    if (entry.issue != Issue::Unknown)
      affected.insert(entry.fileName);
  }
  label(QObject::tr("已识别影响 %1 个模组文件 · 硬依赖 %2 条 · 可选 %3 条 · "
                    "不兼容 %4 条 · 待核实 %5 条")
            .arg(affected.size())
            .arg(required.size())
            .arg(optional.size())
            .arg(conflicts.size())
            .arg(unknown.size()));
  if (previewOnly)
    label(QObject::tr("预计%1 %2 个文件。此次预览不会修改文件。")
              .arg(verb)
              .arg(selection.size()));
  else if (action == Action::Uninstall)
    label(QObject::tr("继续将卸载所选的 %1 "
                      "个文件。本地文件会被删除，共享文件只移除本实例链接。不会"
                      "自动卸载依赖方。")
              .arg(selection.size()));
  else
    label(
        QObject::tr("只切换所选的 %1 "
                    "个文件。硬依赖缺失可能导致启动失败，其他模组会保持原状。")
            .arg(selection.size()));

  auto *search = new FindField(dialog);
  search->setPlaceholderText(QObject::tr("查找文件或依赖 ID，回车查找下一处"));
  search->setAccessibleName(QObject::tr("查找依赖关系"));
  search->setClearButtonEnabled(true);
  layout->addWidget(search);
  auto *text = new QPlainTextEdit(dialog);
  text->setObjectName("modDependencyDetails");
  text->setAccessibleName(QObject::tr("依赖变化、所选文件和已有问题"));
  text->setReadOnly(true);
  layout->addWidget(text, 1);
  QStringList lines{QObject::tr("依赖方 → 前置   ·   方括号内为依赖 ID")};
  if (report.changes.isEmpty())
    lines << QObject::tr("在可识别的关系中，没有发现新增影响。");
  lines << required << optional << conflicts;
  if (!unknown.isEmpty())
    lines << "" << QObject::tr("待核实（不能排除其他影响）") << unknown;
  if (!report.resolved.isEmpty()) {
    lines << "" << QObject::tr("预计解除的冲突");
    for (const auto &entry : report.resolved)
      lines << describe(entry, names.value(entry.fileName), true);
  }
  lines << "" << QObject::tr("所选文件（只操作这些文件）");
  for (const auto &item : selection) {
    const auto operation = action == Action::Uninstall ? QObject::tr("卸载")
                           : item.record.enabled       ? QObject::tr("禁用")
                                                       : QObject::tr("启用");
    lines << operation + "   " +
                 oneLine(QDir::toNativeSeparators(item.absolutePath));
  }
  if (!report.existing.isEmpty()) {
    lines << "" << QObject::tr("已有问题或未核实的关系（本次未新增）");
    for (const auto &entry : report.existing)
      lines << describe(entry, names.value(entry.fileName));
  }
  text->setPlainText(lines.join('\n'));
  new QShortcut(QKeySequence::Find, dialog, [search] {
    search->setFocus();
    search->selectAll();
  });
  QObject::connect(search, &QLineEdit::returnPressed, text, [search, text] {
    const auto query = search->text().trimmed();
    if (!query.isEmpty() && !text->find(query)) {
      text->moveCursor(QTextCursor::Start);
      text->find(query);
    }
  });
  label(QObject::tr(
            "检查本地顶层清单和 %1 "
            "条已核验的平台发布记录。内嵌模组和复杂版本条件可能无法识别。")
            .arg(report.verifiedReleases));
  auto *buttons = new QDialogButtonBox(dialog);
  auto *cancel = buttons->addButton(previewOnly ? QDialogButtonBox::Close
                                                : QDialogButtonBox::Cancel);
  cancel->setObjectName("cancelModDependencyPreview");
  cancel->setText(previewOnly ? QObject::tr("关闭") : QObject::tr("取消"));
  cancel->setDefault(true);
  cancel->setFocus();
  if (!previewOnly) {
    const auto caption = QObject::tr("仍然%1").arg(verb);
    auto *proceed = buttons->addButton(caption, QDialogButtonBox::AcceptRole);
    proceed->setAutoDefault(false);
    proceed->setObjectName("confirmModDependencyPreview");
  }
  layout->addWidget(buttons);
  QObject::connect(buttons, &QDialogButtonBox::accepted, dialog,
                   &QDialog::accept);
  QObject::connect(buttons, &QDialogButtonBox::rejected, dialog,
                   &QDialog::reject);
  return dialog;
}
} // namespace ModDependencyPreview
