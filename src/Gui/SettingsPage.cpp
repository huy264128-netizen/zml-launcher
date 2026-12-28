#include "Gui/SettingsPage.hpp"
#include "LauncherIcon_p.hpp"
#include "LauncherSpacing_p.hpp"
#include <QCloseEvent>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QStyledItemDelegate>
#include <QTimer>
#include <QVBoxLayout>
#include <utility>

namespace {
// 列表按视口宽度询问行高，绘制时还会扣除间距和样式内边距。
// 先取空白行的内容区，再由标准委托计入图标并按实际宽度换行。
class CategoryDelegate final : public QStyledItemDelegate {
public:
  using QStyledItemDelegate::QStyledItemDelegate;

  QSize sizeHint(const QStyleOptionViewItem &option,
                 const QModelIndex &index) const override {
    auto measured = option;
    const auto *list = qobject_cast<const QListView *>(option.widget);
    if (list && measured.rect.isValid()) {
      measured.rect.adjust(0, 0, -2 * list->spacing(), 0);
      measured.features |= QStyleOptionViewItem::HasDisplay;
      measured.rect = list->style()->subElementRect(
          QStyle::SE_ItemViewItemText, &measured, list);
    }
    return QStyledItemDelegate::sizeHint(measured, index);
  }
};

// 分类始终对应右侧的一个页面。Ctrl+点击或空白区点击不能取消高亮。
class CategoryList final : public QListWidget {
public:
  using QListWidget::QListWidget;

protected:
  void resizeEvent(QResizeEvent *event) override {
    QListWidget::resizeEvent(event);
    if (currentItem())
      scrollToItem(currentItem());
  }

  QItemSelectionModel::SelectionFlags
  selectionCommand(const QModelIndex &index, const QEvent *) const override {
    return index.isValid() ? QItemSelectionModel::ClearAndSelect
                           : QItemSelectionModel::NoUpdate;
  }
};

QString keyOf(const QListWidgetItem *item) {
  return item ? item->data(Qt::UserRole).toString() : QString{};
}

bool canApply(const SettingsSection &section) {
  return section.saveMode() == SettingsSection::SaveMode::Explicit &&
         section.canWrite() && section.state().dirty &&
         section.state().error != SettingsSection::Error::Validation;
}

bool canDiscard(const SettingsSection &section) {
  return section.saveMode() == SettingsSection::SaveMode::Explicit &&
         !section.state().busy && section.state().dirty;
}

QString describe(const SettingsSection &section) {
  using Error = SettingsSection::Error;
  const auto state = section.state();
  QStringList parts;
  if (!state.writable || state.error == Error::Load)
    parts << SettingsPage::tr("只读");
  if (state.dirty)
    parts << SettingsPage::tr("有未保存的更改");
  if (state.busy)
    parts << SettingsPage::tr("正在处理中");
  switch (state.error) {
  case Error::Load:
    parts << SettingsPage::tr("读取失败");
    break;
  case Error::Validation:
    parts << SettingsPage::tr("请检查输入");
    break;
  case Error::Save:
    parts << SettingsPage::tr("保存失败");
    break;
  case Error::Operation:
    parts << SettingsPage::tr("操作失败");
    break;
  case Error::None:
    break;
  }
  return parts.join(QStringLiteral(" · "));
}
} // namespace

class SettingsPage::CloseDialog final : public QDialog {
public:
  explicit CloseDialog(SettingsPage &page)
      : QDialog(&page), page(page), key(page.blockedKey) {
    setObjectName("settingsClosePrompt");
    setWindowTitle(SettingsPage::tr("退出启动器"));
    setAttribute(Qt::WA_DeleteOnClose);
    setMinimumWidth(qBound(400, fontMetrics().height() * 22, 520));
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(LauncherSpacing::dialog);
    layout->setSpacing(12);
    heading = new QLabel(this);
    detail = new QLabel(this);
    auto font = heading->font();
    font.setWeight(QFont::DemiBold);
    if (font.pointSizeF() > 0)
      font.setPointSizeF(font.pointSizeF() + 2);
    heading->setFont(font);
    for (auto *label : {heading, detail}) {
      label->setTextFormat(Qt::PlainText);
      label->setWordWrap(true);
      layout->addWidget(label);
    }
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save |
                                             QDialogButtonBox::Discard |
                                             QDialogButtonBox::Cancel,
                                         this);
    layout->addWidget(buttons);
    save = buttons->button(QDialogButtonBox::Save);
    discard = buttons->button(QDialogButtonBox::Discard);
    back = buttons->button(QDialogButtonBox::Cancel);
    save->setAutoDefault(false);
    discard->setAutoDefault(false);
    back->setDefault(true);
    back->setFocus();
    connect(back, &QPushButton::clicked, this, &QDialog::reject);
    connect(save, &QPushButton::clicked, this, [this] { submit(true); });
    connect(discard, &QPushButton::clicked, this, [this] { submit(false); });
    refresh();
  }

  void refresh() {
    const auto &entry = *page.entries.constFind(key);
    if (!entry.section)
      return reject();
    const auto &section = *entry.section;
    const auto state = section.state();
    if (!state.dirty && !state.busy) {
      // 只有用户在此对话框明确提交并成功后才继续退出。
      if (submitted && state.error == SettingsSection::Error::None)
        accept();
      else
        reject();
      return;
    }
    if (!state.busy)
      submitted = false;
    QStringList others;
    for (const auto &pending : page.pendingPageKeys())
      if (pending != key)
        others << page.entries.constFind(pending)->page.title;

    const auto &title = entry.page.title;
    const bool explicitEdit = canDiscard(section);
    QString hint;
    if (state.busy) {
      heading->setText(
          submitted ? SettingsPage::tr("正在保存「%1」…").arg(title)
                    : SettingsPage::tr("「%1」有操作正在进行").arg(title));
      hint =
          submitted
              ? SettingsPage::tr("保存成功后将继续退出。取消退出不会中断保存。")
              : SettingsPage::tr("请等待操作结束后再退出。");
    } else {
      heading->setText(SettingsPage::tr("「%1」有未保存的更改").arg(title));
      if (state.error == SettingsSection::Error::Validation)
        hint = SettingsPage::tr("请返回检查输入，或放弃本页更改。");
      else if (!explicitEdit)
        hint =
            SettingsPage::tr("请返回设置，在本页完成操作或放弃更改后再退出。");
      else if (!section.canWrite())
        hint = SettingsPage::tr("当前无法保存。你可以返回设置或放弃本页更改。");
      else if (state.error == SettingsSection::Error::Save)
        hint = SettingsPage::tr(
            "保存失败，更改已保留。请重试或返回设置查看原因。");
      else
        hint = SettingsPage::tr("退出前要保存本页的更改吗？");
    }
    if (!others.isEmpty())
      hint += "\n" + SettingsPage::tr("还需处理其他设置（%1）。")
                         .arg(others.join(QStringLiteral(" · ")));
    detail->setText(hint);
    back->setText(submitted ? SettingsPage::tr("取消退出")
                            : SettingsPage::tr("返回设置"));
    save->setText(others.isEmpty() ? SettingsPage::tr("保存并退出")
                                   : SettingsPage::tr("保存本页"));
    discard->setText(others.isEmpty() ? SettingsPage::tr("放弃并退出")
                                      : SettingsPage::tr("放弃本页更改"));
    save->setVisible(explicitEdit);
    save->setEnabled(canApply(section));
    discard->setVisible(explicitEdit);
    adjustSize();
  }

private:
  void submit(bool apply) {
    auto *section = page.entries.constFind(key)->section.data();
    if (!section || !(apply ? canApply(*section) : canDiscard(*section)))
      return;
    submitted = true;
    if (apply)
      emit section->applyRequested();
    else
      emit section->discardRequested();
    if (isVisible())
      refresh();
  }

  SettingsPage &page;
  const QString key;
  QLabel *heading, *detail;
  QPushButton *save, *discard, *back;
  bool submitted = false;
};

SettingsSection::SettingsSection(SaveMode mode, QWidget *parent)
    : QWidget(parent), mode(mode) {}

void SettingsSection::setState(State state) {
  if (current == state)
    return;
  current = state;
  emit stateChanged();
}

SettingsPage::SettingsPage(QWidget *parent) : QWidget(parent) {
  setObjectName("settingsPage");
  setAccessibleName(tr("设置"));
  auto *layout = new QHBoxLayout(this);
  layout->setContentsMargins(LauncherSpacing::page);
  layout->setSpacing(14);
  navigation = new CategoryList(this);
  navigation->setObjectName("settingsNavigation");
  navigation->setAccessibleName(tr("设置分类"));
  navigation->setAccessibleDescription(tr("使用上、下方向键切换分类"));
  navigation->setFocusPolicy(Qt::StrongFocus);
  navigation->setSelectionMode(QAbstractItemView::SingleSelection);
  navigation->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  navigation->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
  navigation->setItemDelegate(new CategoryDelegate(navigation));
  navigation->setTextElideMode(Qt::ElideRight);
  navigation->setWordWrap(true);
  navigation->setResizeMode(QListView::Adjust);
  navigation->setSpacing(2);
  navigation->setCursor(Qt::PointingHandCursor);
  layout->addWidget(navigation);
  setFocusProxy(navigation);
  updateNavigationSize();

  auto *panel = new QFrame(this);
  panel->setObjectName("settingsPanel");
  layout->addWidget(panel, 1);
  auto *column = new QVBoxLayout(panel);
  column->setContentsMargins(LauncherSpacing::panel);
  column->setSpacing(10);
  auto *header = new QHBoxLayout;
  column->addLayout(header);
  title = new QLabel(tr("设置"), panel);
  title->setObjectName("settingsTitle");
  title->setTextFormat(Qt::PlainText);
  title->setWordWrap(true);
  auto heading = title->font();
  heading.setWeight(QFont::DemiBold);
  if (heading.pointSizeF() > 0)
    heading.setPointSizeF(heading.pointSizeF() + 3);
  title->setFont(heading);
  header->addWidget(title);
  status = new QLabel(panel);
  status->setObjectName("settingsStatus");
  status->setTextFormat(Qt::PlainText);
  status->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
  status->setWordWrap(true);
  status->hide();
  header->addWidget(status, 1);

  content = new QStackedWidget(panel);
  content->setObjectName("settingsContent");
  placeholder = new QLabel(tr("暂无可用的设置。"), content);
  placeholder->setAlignment(Qt::AlignCenter);
  placeholder->setWordWrap(true);
  content->addWidget(placeholder);
  column->addWidget(content, 1);
  auto *actions = new QHBoxLayout;
  actions->addStretch();
  discard = new QPushButton(tr("取消更改"), panel);
  discard->setObjectName("settingsDiscard");
  discard->setAccessibleName(tr("取消本页更改"));
  apply = new QPushButton(tr("应用"), panel);
  apply->setObjectName("settingsApply");
  apply->setAccessibleName(tr("应用本页更改"));
  retry = new QPushButton(tr("重试"), panel);
  retry->setObjectName("settingsRetry");
  retry->setAccessibleName(tr("重新打开此设置分类"));
  for (auto *button : {discard, apply, retry}) {
    button->hide();
    actions->addWidget(button);
  }
  column->addLayout(actions);

  connect(navigation, &QListWidget::currentItemChanged, this, [this] {
    keepSelection = true;
    refreshCurrentPage();
    emit currentPageChanged(currentPageKey());
  });
  connect(apply, &QPushButton::clicked, this, [this] {
    auto *section = currentSection();
    if (section && canApply(*section))
      emit section->applyRequested();
  });
  connect(discard, &QPushButton::clicked, this, [this] {
    auto *section = currentSection();
    if (section && canDiscard(*section))
      emit section->discardRequested();
  });
  connect(retry, &QPushButton::clicked, this,
          &SettingsPage::refreshCurrentPage);
}

SettingsSection *SettingsPage::currentSection() const {
  const auto it = entries.constFind(currentPageKey());
  return it == entries.cend() ? nullptr : it->section.data();
}

bool SettingsPage::registerPage(Page page) {
  const auto key = page.key;
  if (key.isEmpty() || key.trimmed() != key || entries.contains(key) ||
      page.title.trimmed().isEmpty() || !page.create)
    return false;

  int row = 0;
  while (row < navigation->count() &&
         entries.constFind(keyOf(navigation->item(row)))->page.order <=
             page.order)
    ++row;
  if (page.icon.isNull())
    page.icon = LauncherIcon::make(LauncherIcon::Section);
  auto *item = new QListWidgetItem(page.icon, page.title);
  item->setData(Qt::UserRole, key);
  item->setData(Qt::AccessibleTextRole, page.title);
  item->setToolTip(page.title);
  // 每个分类独立滚动。长表单和隐藏页的最小尺寸不会把整个窗口撑开。
  QWidget *container;
  if (page.scrollsInternally) {
    container = new QWidget(content);
    auto *layout = new QVBoxLayout(container);
    layout->setContentsMargins(0, 0, 0, 0);
  } else {
    auto *area = new QScrollArea(content);
    area->setFrameShape(QFrame::NoFrame);
    area->setWidgetResizable(true);
    area->viewport()->setAutoFillBackground(false);
    container = area;
  }
  container->setAccessibleName(page.title);
  content->addWidget(container);
  entries.insert(key, Entry{std::move(page), item, container, {}});
  {
    const QSignalBlocker blocker(navigation);
    navigation->insertItem(row, item);
    if (!keepSelection || !navigation->currentItem())
      navigation->setCurrentRow(0);
  }
  if (isVisible() && navigation->currentItem() == item) {
    keepSelection = true;
    refreshCurrentPage();
    emit currentPageChanged(key);
  }
  return true;
}

QString SettingsPage::currentPageKey() const {
  return keyOf(navigation->currentItem());
}

bool SettingsPage::selectPage(const QString &key) {
  const auto it = entries.constFind(key);
  if (it == entries.cend())
    return false;
  keepSelection = true;
  navigation->setCurrentItem(it->item);
  return true;
}

QStringList SettingsPage::pageKeys() const {
  QStringList keys;
  for (int i = 0; i < navigation->count(); ++i)
    keys << keyOf(navigation->item(i));
  return keys;
}

QStringList SettingsPage::pendingPageKeys() const {
  QStringList keys;
  for (const auto &key : pageKeys()) {
    const auto &section = entries.constFind(key)->section;
    if (section && (section->state().dirty || section->state().busy))
      keys << key;
  }
  return keys;
}

void SettingsPage::updateEntry(Entry &entry) {
  auto *section = entry.section.data();
  const auto state = section->state();
  const auto text = describe(*section);
  const auto &page = entry.page;
  const auto marker = state.error != SettingsSection::Error::None ? "! "
                      : state.dirty                               ? "* "
                      : state.busy                                ? "… "
                                                                  : "";
  entry.item->setText(QString::fromUtf8(marker) + page.title);
  entry.item->setToolTip(text.isEmpty() ? page.title : page.title + "\n" + text);
  entry.item->setData(Qt::AccessibleDescriptionRole, text);
  if (closePrompt)
    closePrompt->refresh();
  if (blockedKey == page.key && !state.dirty && !state.busy)
    blockedKey.clear();
  if (currentPageKey() != page.key)
    return;

  QString message = text;
  if (blockedKey == page.key)
    message += state.busy ? tr("。请等本页操作结束后再关闭窗口。")
                          : tr("。请保存或放弃本页更改后再关闭窗口。");
  status->setText(message);
  status->setVisible(!status->text().isEmpty());
  const bool standard =
      section->saveMode() == SettingsSection::SaveMode::Explicit;
  apply->setVisible(standard);
  discard->setVisible(standard);
  apply->setEnabled(canApply(*section));
  // 即使刚失去写权限，用户仍可主动放弃本地草稿。
  discard->setEnabled(canDiscard(*section));
}

void SettingsPage::refreshCurrentPage() {
  const auto key = currentPageKey();
  if (key.isEmpty() || !isVisible())
    return;
  auto &entry = entries[key];
  title->setText(entry.page.title);
  if (!entry.section) {
    auto *area = qobject_cast<QScrollArea *>(entry.container);
    auto *parent = area ? area->viewport() : entry.container;
    auto *section = entry.page.create(parent);
    if (!section || (section->parentWidget() &&
                     section->parentWidget() != parent)) {
      placeholder->setText(tr("无法打开此分类，请重试。"));
      entry.item->setText("! " + entry.page.title);
      entry.item->setData(Qt::AccessibleDescriptionRole, placeholder->text());
      entry.item->setToolTip(entry.page.title + "\n" + placeholder->text());
      content->setCurrentWidget(placeholder);
      status->hide();
      apply->hide();
      discard->hide();
      retry->show();
      return;
    }
    entry.section = section;
    if (area)
      area->setWidget(section);
    else
      entry.container->layout()->addWidget(section);
    section->setAutoFillBackground(false);
    if (section->accessibleName().isEmpty())
      section->setAccessibleName(entry.page.title);
    connect(section, &SettingsSection::stateChanged, this,
            [this, key] { updateEntry(entries[key]); });
  }
  retry->hide();
  content->setCurrentWidget(entry.container);
  updateEntry(entry);
  // 刷新不可替换草稿或覆盖尚未返回的操作结果。
  if (!entry.section->state().dirty && !entry.section->state().busy)
    emit entry.section->refreshRequested();
}

void SettingsPage::showEvent(QShowEvent *event) {
  QWidget::showEvent(event);
  if (host != window()) {
    if (host)
      host->removeEventFilter(this);
    host = window();
    if (host != this)
      host->installEventFilter(this);
  }
  keepSelection = true;
  refreshCurrentPage();
}

void SettingsPage::updateNavigationSize() {
  if (!navigation)
    return;
  const int unit = qMax(16, navigation->fontMetrics().height());
  const bool compact = width() < qMax(820, unit * 44);
  // 给较长的译名留出空间，动态添加分类时保持表单宽度稳定。
  navigation->setFixedWidth(compact ? qBound(130, unit * 10, 176)
                                    : qBound(180, unit * 13, 260));
  const int side = qMax(20, unit);
  navigation->setIconSize({side, side});
}

void SettingsPage::resizeEvent(QResizeEvent *event) {
  QWidget::resizeEvent(event);
  updateNavigationSize();
}

void SettingsPage::changeEvent(QEvent *event) {
  QWidget::changeEvent(event);
  if (event->type() == QEvent::FontChange ||
      event->type() == QEvent::StyleChange ||
      event->type() == QEvent::DevicePixelRatioChange)
    updateNavigationSize();
}

bool SettingsPage::blockClose() {
  if (closePrompt) {
    closePrompt->raise();
    closePrompt->activateWindow();
    return true;
  }
  const auto pending = pendingPageKeys();
  if (pending.isEmpty())
    return false;
  const auto key =
      pending.contains(currentPageKey()) ? currentPageKey() : pending.first();
  blockedKey = key;
  (void)selectPage(key);
  updateEntry(entries[key]);
  emit closeBlocked(key);
  if (!blockedKey.isEmpty()) {
    closePrompt = new CloseDialog(*this);
    connect(closePrompt, &QDialog::finished, this, [this](int result) {
      closePrompt.clear();
      // 重新走窗口关闭流程，检查其他分类和首页的游戏会话。
      if (result == QDialog::Accepted && host)
        QTimer::singleShot(0, host, &QWidget::close);
    });
    closePrompt->open();
  }
  return true;
}

void SettingsPage::closeEvent(QCloseEvent *event) {
  if (blockClose())
    event->ignore();
  else
    QWidget::closeEvent(event);
}

bool SettingsPage::eventFilter(QObject *watched, QEvent *event) {
  // 切回首页后也保护隐藏分类。无待处理项时，继续交给首页的游戏会话检查。
  if (event->type() == QEvent::Close && watched == host && host == window() &&
      blockClose()) {
    event->ignore();
    return true;
  }
  return QWidget::eventFilter(watched, event);
}
