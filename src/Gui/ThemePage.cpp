#include "LauncherSpacing_p.hpp"
#include "CardGlass_p.hpp"
#include "Gui/ThemePage.hpp"
#include "AppContext/AppContext.hpp"
#include "Gui/GeneralSettingsSection.hpp"
#include "Gui/MainWindow.hpp"
#include "Gui/TabManager.hpp"
#include "Gui/TopBar.hpp"
#include "LauncherIcon_p.hpp"
#include "ThemeCardDelegate_p.hpp"
#include "ThemePreview_p.hpp"
#include "../Render/ThemeWallpaper_p.hpp"
#include <QImageReader>
#include <QFileDialog>
#include <QComboBox>
#include <QColorDialog>
#include <QSlider>
#include <QStackedWidget>
#include <QTabBar>
#include <QScrollArea>
#include <QShortcut>
#include <optional>

namespace {
using LauncherTheme::Source;
using LauncherTheme::Theme;

QImage resolveWallpaper(const QString &choice, const QString &theme) {
  if (choice.size() == 7 && choice.startsWith('#') && QColor::isValidColorName(choice))
    return zml::render::solidWallpaper(QColor(choice));
  if (choice.isEmpty()) return zml::render::themeWallpaper(theme);
  if (choice == "valley" || LauncherTheme::builtIn().contains(choice))
    return zml::render::themeWallpaper(choice);
  if (!QDir::isAbsolutePath(choice) || !QFileInfo(choice).isFile()) return {};
  QImageReader reader(choice);
  reader.setDecideFormatFromContent(true);
  if (reader.format() != "png" && reader.format() != "jpeg") return {};
  const auto size = reader.size();
  if (size.isEmpty() || qint64(size.width()) * size.height() > 64000000) return {};
  reader.setAutoTransform(true);
  if (size.width() > 3840 || size.height() > 3840)
    reader.setScaledSize(size.scaled(3840, 3840, Qt::KeepAspectRatio));
  auto image = reader.read();
  if (image.hasAlphaChannel()) {
    image = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    QPainter painter(&image);
    painter.setCompositionMode(QPainter::CompositionMode_DestinationOver);
    painter.fillRect(image.rect(), QColor("#253448"));
  }
  return image;
}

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
  setProperty("standaloneCards", true);
  setWindowTitle(tr("外观设置中心"));
  setAccessibleName(windowTitle());
  setAttribute(Qt::WA_StyledBackground);
  tabs.createTab(windowTitle(), this, TabManager::Entry::Button);
}

void ThemePage::attach(MainWindow &window, bool skipStartupTheme) {
  host = &window;
  host->setWallpaperTransparency(context.settings.wallpaperTransparency);
  host->setVisualEffect(context.settings.effect());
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

void ThemePage::updateWallpaper(const QImage &image) {
  currentWallpaper = image;
  host->setWallpaper(image);
  if (wallpaperPreview) {
    const auto mode = image.size() == QSize(1, 1) ? Qt::IgnoreAspectRatio : Qt::KeepAspectRatio;
    wallpaperPreview->setPixmap(QPixmap::fromImage(
        image.scaled(wallpaperPreview->size(), mode, Qt::SmoothTransformation)));
  }
}

void ThemePage::display(Theme theme) {
  applied = std::move(theme);
  host->setTheme(applied);
  wallpaperNotice.clear();
  auto image = resolveWallpaper(context.settings.wallpaper, applied.key);
  if (image.isNull()) {
    wallpaperNotice = tr("保存的背景不可用，暂时跟随主题。");
    image = zml::render::themeWallpaper(applied.key);
  }
  updateWallpaper(image);
  bar->setCurrentTheme(applied.name,
                       applied.logo.isNull() ? QIcon{} : themeIcon(applied));
}

void ThemePage::open() {
  if (isVisible()) {
    navigation->setFocus();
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
  if (!notice().isEmpty())
    status->setText(notice());
  if (navigation->currentIndex() == 0)
    list->setFocus();
  else
    navigation->setFocus();
}

void ThemePage::cancel() {
  if (phase != Phase::Ready)
    return;
  navigation->setCurrentIndex(0);
  candidate.reset();
  if (applied.isNative() || preview->graphicsProxyWidget())
    refreshPreview();
  tabs.goBack();
}

void ThemePage::build() {
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(18, 16, 18, 16);
  layout->setSpacing(10);
  auto *heading = new QFrame;
  heading->setObjectName("themeHeading");
  new zml::render::CardGlass(heading);
  auto *header = new QHBoxLayout(heading);
  currentLabel = new ThemeTextLabel(ThemeTextLabel::Title);
  currentLabel->setObjectName("themeCurrent");
  navigation = new QTabBar;
  navigation->setObjectName("appearanceTabs");
  navigation->setAccessibleName(windowTitle());
  navigation->setExpanding(false);
  navigation->setDrawBase(false);
  navigation->addTab(tr("主题"));
  navigation->addTab(tr("外观选项"));
  header->addWidget(navigation);
  header->addStretch();
  importButton = new QPushButton(tr("导入主题…"));
  importButton->setObjectName("importTheme");
  importButton->setAutoDefault(false);
  importButton->setToolTip(tr("仅导入可信的本地 QSS 文件或 ZIP 主题包。"));
  header->addWidget(importButton);
  layout->addWidget(heading);

  auto *pages = new QStackedWidget;
  layout->addWidget(pages, 1);
  auto *themes = new QWidget;
  auto *themeLayout = new QVBoxLayout(themes);
  themeLayout->setContentsMargins(0, 0, 0, 0);
  themeLayout->setSpacing(10);
  pages->addWidget(themes);

  auto *options = new QWidget;
  options->setObjectName("appearanceOptions");
  auto *optionsLayout = new QVBoxLayout(options);
  optionsLayout->setContentsMargins(0, 0, 0, 0);
  auto *panel = new QFrame;
  panel->setObjectName("settingsPanel");
  new zml::render::CardGlass(panel);
  auto *effects = new QVBoxLayout(panel);
  effects->setContentsMargins(18, 16, 18, 16);
  effects->setSpacing(LauncherSpacing::gap);
  auto *background = new QComboBox;
  background->setObjectName("wallpaperChoice");
  auto *backgroundLabel = new QLabel(tr("窗口背景"));
  backgroundLabel->setBuddy(background);
  background->addItem(tr("跟随主题"), QString{});
  background->addItem(tr("山谷"), "valley");
  for (const auto &key : LauncherTheme::builtIn())
    if (auto theme = LauncherTheme::load(profile, key))
      background->addItem(theme->name, key);
  const int custom = background->count();
  const auto restoreBackground = [this, background, custom] {
    const auto &choice = context.settings.wallpaper;
    if (background->count() > custom) background->removeItem(custom);
    int index = background->findData(choice);
    if (index < 0) {
      background->addItem(choice.startsWith('#') ? tr("纯色 %1").arg(choice) : tr("自定义图片"), choice);
      index = custom;
    }
    background->setCurrentIndex(index);
    background->setToolTip(index == custom ? choice : QString());
  };
  restoreBackground();
  auto *choose = new QPushButton(tr("选择图片…"));
  choose->setObjectName("chooseWallpaper");
  auto *solid = new QPushButton(tr("选择纯色…"));
  solid->setObjectName("chooseSolidColor");
  auto *backgroundRow = new QHBoxLayout;
  backgroundRow->addWidget(backgroundLabel);
  backgroundRow->addStretch();
  backgroundRow->addWidget(background);
  backgroundRow->addWidget(solid);
  backgroundRow->addWidget(choose);
  effects->addLayout(backgroundRow);
  wallpaperPreview = new QLabel;
  wallpaperPreview->setObjectName("wallpaperPreview");
  wallpaperPreview->setAlignment(Qt::AlignCenter);
  wallpaperPreview->setFixedSize(160, 100);
  auto *previewRow = new QHBoxLayout;
  previewRow->setSpacing(18);
  previewRow->addWidget(wallpaperPreview);
  auto *settings = new QVBoxLayout;
  previewRow->addLayout(settings, 1);
  effects->addLayout(previewRow);
  updateWallpaper(currentWallpaper);
  auto *hint = new ThemeTextLabel;
  hint->setText(tr("跟随主题时，应用主题会同时更换背景。选择固定背景或本地图片后，切换主题会保留背景。"));
  settings->addWidget(hint);
  auto *slider = new QSlider(Qt::Horizontal);
  slider->setObjectName("wallpaperTransparency");
  slider->setRange(0, 100);
  slider->setTracking(false);
  slider->setValue(context.settings.wallpaperTransparency);
  auto *transparency = new QLabel(tr("背景透明度"));
  transparency->setBuddy(slider);
  auto *percentage = new QLabel(QString::number(slider->value()) + '%');
  percentage->setMinimumWidth(percentage->fontMetrics().horizontalAdvance("100%"));
  auto *adjust = new QHBoxLayout;
  adjust->addWidget(transparency);
  adjust->addWidget(slider, 1);
  adjust->addWidget(percentage);
  settings->addLayout(adjust);
  auto *label = new QLabel(tr("视觉特效"));
  auto *glass = new QComboBox;
  glass->setObjectName("visualEffect");
  label->setBuddy(glass);
  glass->addItem(tr("关闭"), int(VisualEffect::Off));
  glass->addItem(tr("毛玻璃"), int(VisualEffect::Frosted));
  glass->addItem(tr("液态玻璃"), int(VisualEffect::Liquid));
  glass->setMinimumWidth(160);
  auto *row = new QHBoxLayout;
  row->addWidget(label);
  row->addStretch();
  row->addWidget(glass);
  effects->addLayout(row);
  auto *effectDescription = new ThemeTextLabel;
  effectDescription->setText(tr("毛玻璃会模糊壁纸，液态玻璃会在边缘产生折射和高光。关闭后保留半透明底色。"));
  glass->setAccessibleDescription(effectDescription->text());
  effects->addWidget(effectDescription);
  optionsLayout->addWidget(panel);
  optionsLayout->addStretch();
  auto *feedback = new ThemeTextLabel(ThemeTextLabel::Status);
  feedback->setText(tr("更改后自动保存，切换主题时保留。"));
  effects->addWidget(feedback);
  pages->addWidget(options);

  const auto previewTransparency = [this, percentage](int value) {
    percentage->setText(QString::number(value) + '%');
    host->setWallpaperTransparency(value);
  };
  connect(slider, &QSlider::sliderMoved, this, previewTransparency);
  connect(slider, &QSlider::valueChanged, this, [this, slider, feedback, previewTransparency](int value) {
    if (phase == Phase::Ready && allowed(feedback)) {
      if (context.saveWallpaper(context.settings.wallpaper, value)) {
        previewTransparency(value);
        if (services.notifyChanged) services.notifyChanged();
        feedback->setText(tr("已保存背景透明度：%1%").arg(value));
        return;
      }
      feedback->setText(tr("无法保存外观选项，请检查配置目录的写入权限。"));
    }
    QSignalBlocker block(slider);
    slider->setValue(context.settings.wallpaperTransparency);
    previewTransparency(slider->value());
  });

  const auto saveBackground = [this, feedback, background, restoreBackground, slider](const QString &choice) {
    restoreBackground();
    if (phase != Phase::Ready || !allowed(feedback)) return;
    auto image = resolveWallpaper(choice, applied.key);
    if (image.isNull()) {
      feedback->setText(tr("无法读取背景，请选择有效的 PNG 或 JPEG 图片。"));
      return;
    }
    if (!context.saveWallpaper(choice, slider->value())) {
      feedback->setText(tr("无法保存外观选项，请检查配置目录的写入权限。"));
      return;
    }
    wallpaperNotice.clear();
    restoreBackground();
    updateWallpaper(image);
    if (services.notifyChanged) services.notifyChanged();
    feedback->setText(tr("已保存背景：%1").arg(background->currentText()));
  };
  connect(background, &QComboBox::activated, this, [background, saveBackground](int index) {
    saveBackground(background->itemData(index).toString());
  });
  connect(solid, &QPushButton::clicked, this, [this, feedback, saveBackground] {
    if (phase != Phase::Ready || !allowed(feedback)) return;
    phaseChanged(Phase::Choosing);
    const QColor initial = currentWallpaper.size() == QSize(1, 1)
        ? currentWallpaper.pixelColor(0, 0) : palette().window().color();
    auto *picker = new QColorDialog(initial, this);
    picker->setAttribute(Qt::WA_DeleteOnClose);
    connect(picker, &QDialog::finished, this, [this, picker, saveBackground](int result) {
      phaseChanged(Phase::Ready);
      if (result == QDialog::Accepted) saveBackground(picker->selectedColor().name());
    });
    picker->open();
  });
  connect(choose, &QPushButton::clicked, this, [this, feedback, saveBackground] {
    if (phase != Phase::Ready || !allowed(feedback)) return;
    phaseChanged(Phase::Choosing);
    auto *picker = new QFileDialog(this, tr("选择背景图片"), {}, tr("图片 (*.png *.jpg *.jpeg *.PNG *.JPG *.JPEG)"));
    picker->setFileMode(QFileDialog::ExistingFile);
    picker->setAttribute(Qt::WA_DeleteOnClose);
    connect(picker, &QDialog::finished, this, [this, picker, saveBackground](int result) {
      phaseChanged(Phase::Ready);
      if (result == QDialog::Accepted && picker->selectedFiles().size() == 1)
        saveBackground(picker->selectedFiles().first());
    });
    picker->open();
  });

  const auto restoreEffect = [this, glass] {
    glass->setCurrentIndex(glass->findData(int(context.settings.effect())));
  };
  restoreEffect();
  connect(glass, &QComboBox::activated, this, [this, glass, feedback, restoreEffect](int index) {
    const auto effect = VisualEffect(glass->itemData(index).toInt());
    if (effect == context.settings.effect()) return;
    if (phase != Phase::Ready || !allowed(feedback)) {
      restoreEffect();
      return;
    }
    if (!context.saveVisualEffect(effect)) {
      restoreEffect();
      feedback->setText(tr("无法保存外观选项，请检查配置目录的写入权限。"));
      return;
    }
    host->setVisualEffect(effect);
    if (services.notifyChanged)
      services.notifyChanged();
    feedback->setText(tr("已保存视觉特效：%1").arg(glass->currentText()));
  });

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
  list->setFrameShape(QFrame::NoFrame);
  list->viewport()->setAutoFillBackground(false);
  list->setItemDelegate(new ThemeCardDelegate(list));
  // 大字体、两行提示时允许两个滚动区收缩，避免状态栏与预览重叠。
  list->setMinimumSize(0, 70);
  list->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
  content->addWidget(list, 5);

  auto *samplePanel = new QFrame;
  samplePanel->setObjectName("themeSamplePanel");
  new zml::render::CardGlass(samplePanel);
  auto *sample = new QVBoxLayout(samplePanel);
  sample->setSpacing(LauncherSpacing::gap);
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
  content->addWidget(samplePanel, 6);
  themeLayout->addLayout(content, 1);

  status = new ThemeTextLabel(ThemeTextLabel::Status);
  status->setObjectName("themeStatus");
  themeLayout->addWidget(status);
  auto *footer = new QFrame;
  footer->setObjectName("settingsPanel");
  new zml::render::CardGlass(footer);
  auto *actions = new QHBoxLayout(footer);
  actions->setContentsMargins(LauncherSpacing::strip);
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
  actions->addWidget(currentLabel, 1);
  actions->addWidget(back);
  actions->addWidget(apply);
  layout->addWidget(footer);
  connect(navigation, &QTabBar::currentChanged, pages, &QStackedWidget::setCurrentIndex);
  connect(navigation, &QTabBar::currentChanged, this, [this](int index) {
    importButton->setVisible(index == 0);
    restore->setVisible(index == 0);
    apply->setVisible(index == 0);
  });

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
  layout()->setContentsMargins(narrow ? QMargins(8, 5, 8, 5) : QMargins(18, 16, 18, 16));
  layout()->setSpacing(narrow ? 6 : 10);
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
  if (!applied.overridesPalette() && !applied.isNative()) {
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
  auto samplePalette = sample.palette();
  samplePalette.setResolveMask(~QPalette::ResolveMask{});
  preview->setPalette(samplePalette);
  auto sheet = MainWindow::composedStyle(sample);
  if (applied.overridesPalette() && !sample.overridesPalette() && !sample.isNative())
    sheet.prepend(
        QStringLiteral("QWidget { color: %1; } QWidget:disabled { color: %2; }")
            .arg(samplePalette.windowText().color().name(),
                 samplePalette.color(QPalette::Disabled, QPalette::Text).name()));
  // 预览区通常透出当前主题的玻璃背景。跨明暗预览时需衬上候选底色。
  preview->setBackdrop(sample.source == Source::Default && sample.key != applied.key
                           ? samplePalette.window().color() : QColor{});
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
  navigation->setEnabled(ready);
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
  setPalette(applied.overridesPalette() ? applied.palette() : QPalette{});
  if (!applied.isNative())
    setStyleSheet(applied.source == Source::Imported
                      ? MainWindow::composedStyle({}, applied.colors)
                      : MainWindow::composedStyle(applied));
  currentLabel->setText(tr("当前主题：%1").arg(applied.name));
  currentLabel->setToolTip(themeToolTip(currentLabel->text()));
  {
    const QSignalBlocker block(list);
    list->clear();
    addCard({}, Source::Default);
    addCard(LauncherTheme::lightKey, Source::Default);
    addCard(LauncherTheme::darkKey, Source::Default);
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

bool ThemePage::allowed(QLabel *message) {
  const auto *general = host->findChild<GeneralSettingsSection *>();
  if (services.canSave && services.canSave() &&
      context.requireInit != context.settings.initialized &&
      (!general || !general->state().busy))
    return true;
  (message ? message : status)->setText(tr("暂时无法更改外观，请等待正在进行的操作结束后重试。"));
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
    status->setText(tr("主题设置已更改，请重新打开外观设置中心。"));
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
  status->setText(tr("已应用「%1」。").arg(applied.name) + wallpaperNotice);
  list->setFocus();
}
