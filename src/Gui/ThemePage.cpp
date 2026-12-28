#include "Gui/ThemePage.hpp"
#include "AppContext/AppContext.hpp"
#include "Gui/GeneralSettingsSection.hpp"
#include "Gui/MainWindow.hpp"
#include "Gui/TabManager.hpp"
#include "Gui/TopBar.hpp"
#include "LauncherIcon_p.hpp"
#include "ThemeCardDelegate_p.hpp"
#include "ThemePreview_p.hpp"
#include <QFileDialog>
#include <QScrollArea>
#include <QShortcut>
#include <optional>

namespace {
using LauncherTheme::Source;
using LauncherTheme::Theme;

QIcon themeIcon(const Theme &theme) {
  if (!theme.logo.isNull())
    return QIcon(QPixmap::fromImage(theme.logo));
  if (theme.source == Source::Default && !QApplication::windowIcon().isNull())
    return QApplication::windowIcon();
  return LauncherIcon::make(LauncherIcon::Theme);
}
} // namespace

ThemePage::ThemePage(TabManager &tabs, AppContext &context, Services services)
    : tabs(tabs), context(context), services(std::move(services)),
      profile(context.launcherProfileDir) {
  setObjectName("themePage");
  setWindowTitle(tr("主题中心"));
  setAccessibleName(windowTitle());
  setAttribute(Qt::WA_StyledBackground);
  tabs.createTab(windowTitle(), this, TabManager::Entry::Button);
}

void ThemePage::attach(MainWindow &window, bool skipStartupTheme) {
  host = &window;
  bar = window.findChild<TopBar *>(Qt::FindDirectChildrenOnly);
  connect(bar, &TopBar::themeRequested, this, &ThemePage::open);
  if (!context.settings.theme.isEmpty()) {
    if (skipStartupTheme) {
      startupNotice =
          tr("本次启动已跳过主题。点击「恢复默认」可清除保存的主题选择。");
    } else {
      auto configured = LauncherTheme::load(context.launcherProfileDir,
                                            context.settings.theme);
      if (configured) {
        display(std::move(*configured));
        return;
      }
      startupNotice = tr("保存的主题缺失或无效，暂时使用默认主题。");
    }
  }
  display(*LauncherTheme::load(context.launcherProfileDir, {}));
}

void ThemePage::display(Theme theme) {
  applied = std::move(theme);
  host->setTheme(applied);
  bar->setCurrentTheme(applied.name,
                       applied.logo.isNull() ? QIcon{} : themeIcon(applied));
}

void ThemePage::open() {
  if (isVisible()) {
    list->setFocus();
    return;
  }
  tabs.selectTab(this);
}

void ThemePage::showEvent(QShowEvent *event) {
  QWidget::showEvent(event);
  if (!content)
    build();
  if (!host || phase != Phase::Ready)
    return;
  // 切到其他标签再回来时保留待预览项。只有显式返回或成功应用才结束本次选择。
  const auto preferred = candidate ? candidate->key : applied.key;
  baseline = context.settings.theme;
  rebuild(preferred);
  if (!startupNotice.isEmpty())
    status->setText(startupNotice);
  list->setFocus();
}

void ThemePage::cancel() {
  if (phase != Phase::Ready)
    return;
  candidate.reset();
  if (applied.isNative() || preview->graphicsProxyWidget())
    refreshPreview();
  tabs.goBack();
}

void ThemePage::build() {
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(18, 16, 18, 16);
  layout->setSpacing(10);
  auto *header = new QHBoxLayout;
  auto *title = new QLabel(tr("主题中心"));
  title->setTextFormat(Qt::PlainText);
  title->setWordWrap(true);
  auto font = title->font();
  font.setWeight(QFont::DemiBold);
  if (font.pointSizeF() > 0)
    font.setPointSizeF(font.pointSizeF() + 4);
  title->setFont(font);
  header->addWidget(title);
  currentLabel = new ThemeTextLabel(ThemeTextLabel::Title);
  currentLabel->setObjectName("themeCurrent");
  header->addSpacing(10);
  header->addWidget(currentLabel, 1);
  importButton = new QPushButton(tr("导入主题…"));
  importButton->setObjectName("importTheme");
  importButton->setAutoDefault(false);
  importButton->setToolTip(tr("仅导入可信的本地 QSS 文件或 ZIP 主题包。"));
  header->addWidget(importButton);
  layout->addLayout(header);

  content = new QBoxLayout(QBoxLayout::LeftToRight);
  content->setSpacing(14);
  list = new QListWidget;
  list->setObjectName("themeLibrary");
  list->setAccessibleName(tr("主题列表"));
  list->setAccessibleDescription(tr("用上下方向键选择主题，在预览区试用。"));
  list->setSelectionMode(QAbstractItemView::SingleSelection);
  // Ctrl+单击当前条目也要保留候选标记，避免目录与右侧预览不一致。
  connect(list, &QListWidget::itemSelectionChanged, this, [this] {
    if (auto *item = list->currentItem();
        item && !list->selectionModel()->hasSelection() &&
        item->flags().testFlag(Qt::ItemIsEnabled))
      item->setSelected(true);
  });
  list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
  list->setMouseTracking(true);
  list->setItemDelegate(new ThemeCardDelegate(list));
  // 大字体、两行提示时允许两个滚动区收缩，避免状态栏与预览重叠。
  list->setMinimumSize(0, 70);
  list->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
  content->addWidget(list, 5);

  auto *sample = new QVBoxLayout;
  sample->setSpacing(6);
  caption = new ThemeTextLabel(ThemeTextLabel::Title);
  caption->setObjectName("themePreviewTitle");
  auto labelFont = caption->font();
  labelFont.setWeight(QFont::DemiBold);
  caption->setFont(labelFont);
  auto *summary = new QHBoxLayout;
  summary->setSpacing(12);
  previewLogo = new QLabel;
  previewLogo->setFixedSize(44, 44);
  summary->addWidget(previewLogo);
  auto *description = new QVBoxLayout;
  description->setSpacing(3);
  description->addWidget(caption);
  details = new ThemeTextLabel(ThemeTextLabel::Description);
  details->setObjectName("themeDescription");
  description->addWidget(details);
  summary->addLayout(description, 1);
  sample->addLayout(summary);
  sample->addSpacing(4);
  sampleArea = new QScrollArea;
  sampleArea->setObjectName("themePreview");
  sampleArea->setAccessibleName(tr("交互预览"));
  sampleArea->setWidgetResizable(true);
  sampleArea->setMinimumSize(0, 60);
  sampleArea->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
  sampleArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  preview = new ThemePreview;
  sampleArea->setWidget(preview);
  sample->addWidget(sampleArea, 1);
  content->addLayout(sample, 6);
  layout->addLayout(content, 1);

  status = new ThemeTextLabel(ThemeTextLabel::Status);
  status->setObjectName("themeStatus");
  layout->addWidget(status);
  auto *actions = new QHBoxLayout;
  restore = new QPushButton(tr("恢复默认"));
  restore->setObjectName("restoreDefaultTheme");
  restore->setToolTip(tr("立即保存并应用默认主题"));
  auto *back = new QPushButton(tr("返回"));
  back->setObjectName("cancelTheme");
  apply = new QPushButton(tr("应用主题"));
  apply->setProperty("primary", true);
  apply->setObjectName("applyTheme");
  for (auto *button : {restore, back, apply})
    button->setAutoDefault(false);
  actions->addWidget(restore);
  actions->addStretch();
  actions->addWidget(back);
  actions->addWidget(apply);
  layout->addLayout(actions);

  back->setToolTip(tr("返回上一页，放弃本次预览"));
  connect(back, &QPushButton::clicked, this, &ThemePage::cancel);
  new QShortcut(
      QKeySequence(Qt::Key_Escape), this, [this] { cancel(); },
      Qt::WidgetWithChildrenShortcut);
  connect(importButton, &QPushButton::clicked, this, &ThemePage::browse);
  connect(apply, &QPushButton::clicked, this, &ThemePage::save);
  connect(restore, &QPushButton::clicked, this, [this] {
    list->setCurrentRow(0);
    save();
  });
  connect(list, &QListWidget::currentItemChanged, this, [this] { select(); });
  arrange();
}

void ThemePage::resizeEvent(QResizeEvent *event) {
  QWidget::resizeEvent(event);
  arrange();
}

void ThemePage::arrange() {
  if (!content)
    return;
  const bool narrow = width() < qMax(820, fontMetrics().height() * 44);
  details->setVisible(!narrow);
  previewLogo->setVisible(!narrow);
  content->setDirection(narrow ? QBoxLayout::TopToBottom
                               : QBoxLayout::LeftToRight);
  content->setSpacing(narrow ? 8 : 14);
  // 切换到单列时先让布局完成，否则缩小后的视口可能会滚离选中项。
  QTimer::singleShot(0, list, [this] {
    if (list->currentItem())
      list->scrollToItem(list->currentItem(),
                         QAbstractItemView::PositionAtCenter);
  });
}

bool ThemePage::event(QEvent *event) {
  if (event->type() == QEvent::ApplicationPaletteChange && preview)
    QTimer::singleShot(0, this, &ThemePage::refreshPreview);
  return QWidget::event(event);
}

void ThemePage::refreshPreview() {
  // 候选样式和调色板只给预览根控件，不能影响目录、操作栏或当前主题。
  auto neutral = QApplication::palette();
  neutral.setResolveMask(~QPalette::ResolveMask{});
  if (!applied.colors && !applied.isNative()) {
    const auto base = MainWindow::composedStyle();
    if (styleSheet() != base)
      setStyleSheet(base);
  }
  const auto &sample = candidate ? *candidate : applied;
  const auto *colors = sample.colors ? &*sample.colors : nullptr;
  const bool isolate = sample.isNative() && !applied.isNative();
  preview->setStyleSheet({});
  if (isolate && !preview->graphicsProxyWidget()) {
    sampleArea->takeWidget();
    sampleArea->setWidget(new NativePreviewView(preview));
  } else if (!isolate && preview->graphicsProxyWidget()) {
    // 先解除场景对示例的所有权，再让滚动区替换并销毁旧视图。
    preview->graphicsProxyWidget()->setWidget(nullptr);
    sampleArea->setWidget(preview);
  }
  preview->setPalette(colors ? colors->palette() : neutral);
  auto sheet = MainWindow::composedStyle(sample);
  if (applied.colors && !colors && !sample.isNative())
    sheet.prepend(
        QStringLiteral("QWidget { color: %1; } QWidget:disabled { color: %2; }")
            .arg(neutral.windowText().color().name(),
                 neutral.color(QPalette::Disabled, QPalette::Text).name()));
  preview->setStyleSheet(sheet);
  preview->setIconTheme(colors);
  if (isolate)
    sampleArea->widget()->setMinimumHeight(preview->minimumSizeHint().height());
  list->viewport()->update();
}

void ThemePage::phaseChanged(Phase next) {
  phase = next;
  const bool ready = phase == Phase::Ready;
  importButton->setEnabled(ready);
  list->setEnabled(ready);
  restore->setEnabled(ready && (!baseline.isEmpty() || !applied.key.isEmpty()));
  apply->setEnabled(ready && candidate &&
                    (candidate->key != baseline || *candidate != applied));
}

void ThemePage::group(const QString &title) {
  auto *header = new QListWidgetItem(title, list);
  header->setData(ThemeCardDelegate::Heading, true);
  header->setFlags(Qt::NoItemFlags);
}

void ThemePage::addCard(const QString &key, Source source) {
  const auto result = LauncherTheme::load(profile, key);
  auto *item = new QListWidgetItem(list);
  item->setData(ThemeCardDelegate::Key, key);
  if (!result) {
    item->setText(tr("不可用的主题"));
    item->setIcon(LauncherIcon::make(LauncherIcon::Warning));
    item->setData(Qt::AccessibleTextRole, item->text() + ' ' + key);
    item->setData(Qt::AccessibleDescriptionRole, result.error());
    item->setData(ThemeCardDelegate::Byline, key);
    item->setToolTip(themeToolTip(result.error() + '\n' + key));
    item->setFlags(Qt::NoItemFlags);
    return;
  }
  const auto &theme = *result;
  const auto active = key == applied.key ? tr("使用中") : QString{};
  QStringList byline{source == Source::Imported ? tr("已导入") : tr("内置")};
  if (!theme.version.isEmpty())
    byline << theme.version;
  if (!theme.author.isEmpty())
    byline << theme.author;
  if (source == Source::Default || theme.isNative())
    byline << "ZML";
  else if (!theme.colors)
    byline << tr("样式覆盖");
  const auto meta = byline.join(QStringLiteral("  ·  "));
  item->setIcon(themeIcon(theme));
  item->setText(theme.name);
  item->setData(ThemeCardDelegate::Active, active);
  item->setData(ThemeCardDelegate::Byline, meta);
  item->setData(Qt::AccessibleTextRole,
                QStringList{theme.name, active, meta}.join(' '));
  item->setData(Qt::AccessibleDescriptionRole, theme.description);
  item->setToolTip(themeToolTip(theme.name + '\n' + theme.description + '\n' +
                                meta + '\n' + key));
}

void ThemePage::rebuild(const QString &preferred) {
  // 内置外观完整继承当前主窗。外部包仅用其已校验的配色绘制操作区。
  setStyleSheet({});
  setPalette(applied.colors ? applied.colors->palette() : QPalette{});
  if (!applied.isNative())
    setStyleSheet(MainWindow::composedStyle(
        applied.source == Source::BuiltIn ? applied.sheet : QString{},
        applied.colors));
  currentLabel->setText(tr("当前主题：%1").arg(applied.name));
  currentLabel->setToolTip(themeToolTip(currentLabel->text()));
  {
    const QSignalBlocker block(list);
    list->clear();
    addCard({}, Source::Default);
    const auto bundled = LauncherTheme::builtIn();
    if (!bundled.isEmpty())
      group(tr("内置主题"));
    for (const auto &key : bundled)
      addCard(key, Source::BuiltIn);
    const auto imported = LauncherTheme::installed(profile);
    if (!imported.isEmpty())
      group(tr("已导入"));
    for (const auto &key : imported)
      addCard(key, Source::Imported);
    list->setCurrentRow(0);
    for (int i = 0; i < list->count(); ++i) {
      const auto *item = list->item(i);
      if (item->flags().testFlag(Qt::ItemIsEnabled) &&
          item->data(ThemeCardDelegate::Key).toString() == preferred) {
        list->setCurrentRow(i);
        break;
      }
    }
    list->scrollToItem(list->currentItem());
  }
  select();
  if (!candidate || candidate->key != preferred)
    status->setText(tr("该主题已移除或无法读取。可以恢复默认或选择其他主题。"));
}

void ThemePage::select() {
  const auto *item = list->currentItem();
  if (!item || !item->flags().testFlag(Qt::ItemIsEnabled))
    return;
  const auto key = item->data(ThemeCardDelegate::Key).toString();
  auto result = LauncherTheme::load(profile, key);
  if (result) {
    candidate = std::move(*result);
    caption->setText(tr("预览 · %1").arg(candidate->name));
    caption->setAccessibleDescription(candidate->description);
    caption->setToolTip(
        themeToolTip(candidate->name + '\n' + candidate->description));
    details->setText(candidate->description);
    details->setToolTip(themeToolTip(candidate->description));
    previewLogo->setPixmap(
        themeIcon(*candidate).pixmap(previewLogo->size(), devicePixelRatioF()));
    status->setText(tr("选择主题即可预览，仅在应用后保存。"));
  } else {
    candidate.reset();
    caption->setAccessibleDescription({});
    caption->setToolTip({});
    details->clear();
    details->setToolTip({});
    previewLogo->clear();
    caption->setText(tr("预览不可用"));
    status->setText(result.error());
  }
  refreshPreview();
  phaseChanged(Phase::Ready);
}

bool ThemePage::allowed() {
  const auto *general = host->findChild<GeneralSettingsSection *>();
  if (services.canSave && services.canSave() &&
      context.requireInit != context.settings.initialized &&
      (!general || !general->state().busy))
    return true;
  status->setText(tr("暂时无法更改主题，请等待正在进行的操作结束后重试。"));
  return false;
}

void ThemePage::browse() {
  if (phase != Phase::Ready || !allowed())
    return;
  phaseChanged(Phase::Choosing);
  auto *picker = new QFileDialog(this, tr("导入可信主题"), {},
                                 tr("主题文件 (*.qss *.zip)"));
  picker->setFileMode(QFileDialog::ExistingFile);
  picker->setAttribute(Qt::WA_DeleteOnClose);
  connect(picker, &QDialog::finished, this, [this, picker](int result) {
    phaseChanged(Phase::Ready);
    if (result != QDialog::Accepted || picker->selectedFiles().size() != 1 ||
        !allowed())
      return;
    phaseChanged(Phase::Importing);
    const auto installed =
        LauncherTheme::install(profile, picker->selectedFiles().first());
    if (!installed) {
      phaseChanged(Phase::Ready);
      status->setText(installed.error());
      return;
    }
    rebuild(*installed);
    if (candidate && candidate->key == *installed)
      status->setText(tr("已导入并选中预览。点击「应用主题」后才会切换。"));
    list->setFocus();
  });
  picker->open();
}

void ThemePage::save() {
  if (phase != Phase::Ready || !candidate || !apply->isEnabled() || !allowed())
    return;
  phaseChanged(Phase::Saving);
  // 选择后文件可能发生变化。只提交用户实际预览过的内容。
  auto latest = LauncherTheme::load(profile, candidate->key);
  if (!latest || *latest != *candidate) {
    rebuild(applied.key);
    status->setText(tr("预览的主题已更改或不可用。请重新选择，当前主题未变。"));
    return;
  }
  if (context.settings.theme != baseline) {
    phaseChanged(Phase::Ready);
    status->setText(tr("主题设置已更改，请重新打开主题中心。"));
    return;
  }
  if (const auto saved = context.saveLauncherTheme(baseline, latest->key);
      !saved) {
    phaseChanged(Phase::Ready);
    status->setText(
        tr("无法保存主题。请检查配置目录的写入权限后重试，当前主题未变。"));
    return;
  }
  startupNotice.clear();
  display(std::move(*latest));
  emit currentChanged();
  if (services.notifyChanged)
    services.notifyChanged();
  baseline = applied.key;
  rebuild(applied.key);
  status->setText(tr("已应用「%1」。").arg(applied.name));
  list->setFocus();
}
