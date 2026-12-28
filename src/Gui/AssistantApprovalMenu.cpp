#include "Gui/AssistantApprovalMenu.hpp"
#include <QMenu>
#include <QProxyStyle>
#include <QTextDocument>

namespace {
// 长菜单保持单列滚动，不给系统原生模式留下局部样式表。
class ScrollableMenuStyle final : public QProxyStyle {
public:
  int styleHint(StyleHint hint, const QStyleOption *option, const QWidget *widget,
                QStyleHintReturn *data) const override {
    if (hint == SH_Menu_Scrollable)
      return 1;
    return QProxyStyle::styleHint(hint, option, widget, data);
  }
};
} // namespace

AssistantApprovalMenu::AssistantApprovalMenu(QWidget *parent)
    : QToolButton(parent) {
  setObjectName("approvalCategories");
  setText(tr("自动批准的操作"));
  setAccessibleName(tr("查看操作类别或取消某一类操作的自动批准"));
  setToolTip(tr(
      "取消自动批准只影响之后的请求。已经执行的操作和已发送的数据无法撤回。"));
  setPopupMode(QToolButton::InstantPopup);
  setMenu(new QMenu(this));
  hide();
}

void AssistantApprovalMenu::setCategories(const QList<Category> &categories) {
  if (current == categories)
    return;
  current = categories;
  setVisible(!current.isEmpty());
  // 关掉旧实例或旧模式的菜单，也避免在 QAction::triggered 中删除发送者。
  auto *previous = menu();
  previous->close();
  previous->setEnabled(false);
  previous->deleteLater();
  auto *list = new QMenu(this);
  auto *style = new ScrollableMenuStyle;
  style->setParent(list);
  list->setStyle(style);
  list->setToolTipsVisible(true);
  setMenu(list);
  // 有些样式把带标题的分隔符画成一条线。
  list->addAction(tr("本次对话 · 点击某一类操作可改为逐次询问"))
      ->setEnabled(false);
  for (const auto &entry : current) {
    const auto action = entry.automatic ? tr("改为逐次询问") : tr("逐次询问");
    auto *item = list->addAction(
        tr("%1  ·  %2").arg(action, QString(entry.label).replace('&', "&&")));
    item->setToolTip(Qt::convertFromPlainText(entry.label));
    item->setData(entry.id);
    item->setEnabled(entry.automatic);
    if (entry.automatic)
      connect(item, &QAction::triggered, this, [this, list, id = entry.id] {
        if (menu() == list)
          emit revokeRequested(id);
      });
  }
}
