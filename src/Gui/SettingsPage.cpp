#include "Gui/SettingsPage.hpp"
#include <QCloseEvent>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QStyle>
#include <QVBoxLayout>
#include <utility>

namespace {
// 分类始终对应右侧的一个页面。Ctrl+点击或空白区点击不能取消高亮。
class CategoryList final : public QListWidget {
public:
  using QListWidget::QListWidget;

protected:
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
  using Mode = SettingsSection::SaveMode;
  const auto state = section.state();
  QStringList parts;
  if (!state.writable || state.error == Error::Load)
    parts << SettingsPage::tr("只读");
  else if (section.saveMode() == Mode::Immediate)
    parts << SettingsPage::tr("更改即时生效");
  else if (section.saveMode() == Mode::Explicit)
    parts << SettingsPage::tr("应用后生效");
  else
    parts << SettingsPage::tr("按本页操作分别保存");
  if (state.dirty)
    parts << SettingsPage::tr("有未保存的更改");
  if (state.busy)
    parts << SettingsPage::tr("处理中");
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
  layout->setContentsMargins(16, 14, 16, 14);
  layout->setSpacing(14);
  navigation = new CategoryList(this);
  navigation->setObjectName("settingsNavigation");
  navigation->setAccessibleName(tr("设置分类"));
  navigation->setAccessibleDescription(tr("使用上、下方向键切换分类"));
  navigation->setFocusPolicy(Qt::StrongFocus);
  navigation->setSelectionMode(QAbstractItemView::SingleSelection);
  navigation->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  navigation->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
  navigation->setTextElideMode(Qt::ElideRight);
  navigation->setWordWrap(true);
  navigation->setSpacing(2);
  navigation->setCursor(Qt::PointingHandCursor);
  layout->addWidget(navigation);
  setFocusProxy(navigation);
  updateNavigationSize();

  auto *panel = new QFrame(this);
  panel->setObjectName("settingsPanel");
  layout->addWidget(panel, 1);
  auto *column = new QVBoxLayout(panel);
  column->setContentsMargins(18, 16, 18, 16);
  column->setSpacing(10);
  title = new QLabel(tr("设置"), panel);
  title->setObjectName("settingsTitle");
  title->setTextFormat(Qt::PlainText);
  title->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  title->setWordWrap(true);
  auto heading = title->font();
  heading.setWeight(QFont::DemiBold);
  if (heading.pointSizeF() > 0)
    heading.setPointSizeF(heading.pointSizeF() + 3);
  title->setFont(heading);
  column->addWidget(title);
  status = new QLabel(panel);
  status->setObjectName("settingsStatus");
  status->setTextFormat(Qt::PlainText);
  status->setWordWrap(true);
  status->hide();
  column->addWidget(status);

  content = new QStackedWidget(panel);
  content->setObjectName("settingsContent");
  placeholder = new QLabel(tr("尚未添加设置分类。"), content);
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
    page.icon = style()->standardIcon(QStyle::SP_FileDialogDetailedView);
  auto *item = new QListWidgetItem(page.icon, page.title);
  item->setData(Qt::UserRole, key);
  item->setData(Qt::AccessibleTextRole, page.title);
  item->setToolTip(page.title);
  // 每个分类独立滚动。长表单和隐藏页的最小尺寸不会把整个窗口撑开。
  auto *area = new QScrollArea(content);
  area->setFrameShape(QFrame::NoFrame);
  area->setWidgetResizable(true);
  area->viewport()->setAutoFillBackground(false);
  area->setAccessibleName(page.title);
  content->addWidget(area);
  entries.insert(key, Entry{std::move(page), item, area, {}});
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
  entry.item->setToolTip(page.title + "\n" + text);
  entry.item->setData(Qt::AccessibleDescriptionRole, text);
  if (blockedKey == page.key && !state.dirty && !state.busy)
    blockedKey.clear();
  if (currentPageKey() != page.key)
    return;

  status->setText(blockedKey == page.key
                      ? text + tr("。请先处理本页操作或更改，再关闭窗口。")
                      : text);
  status->show();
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
    auto *section = entry.page.create(entry.area->viewport());
    if (!section || (section->parentWidget() &&
                     section->parentWidget() != entry.area->viewport())) {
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
    entry.area->setWidget(section);
    section->setAutoFillBackground(false);
    if (section->accessibleName().isEmpty())
      section->setAccessibleName(entry.page.title);
    connect(section, &SettingsSection::stateChanged, this,
            [this, key] { updateEntry(entries[key]); });
  }
  retry->hide();
  content->setCurrentWidget(entry.area);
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
  navigation->setFixedWidth(compact ? qBound(110, unit * 9, 160)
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
  const auto pending = pendingPageKeys();
  if (pending.isEmpty())
    return false;
  const auto key =
      pending.contains(currentPageKey()) ? currentPageKey() : pending.first();
  blockedKey = key;
  (void)selectPage(key);
  updateEntry(entries[key]);
  emit closeBlocked(key);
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
