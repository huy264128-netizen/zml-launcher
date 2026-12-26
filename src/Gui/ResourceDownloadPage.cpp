#include "Gui/ResourceDownloadPage.hpp"
#include "AppContext/AppContext.hpp"
#include "Download/MirrorSources.hpp"
#include "Gui/ModDependencyView.hpp"
#include "IO/LimitedHttp.hpp"
#include "ModLibrary/ResourceInstaller.hpp"
#include "ResourceItemStyle_p.hpp"
#include <QAbstractItemView>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialog>
#include <QEventLoop>
#include <QFileInfo>
#include <QFontMetrics>
#include <QFrame>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QImage>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QSettings>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStyledItemDelegate>
#include <QToolButton>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>
#include <algorithm>

namespace {
constexpr int kIconRenderSize = 96;
constexpr int kIconCacheLimit = 256;
constexpr qint64 kIconMaxBytes = 2 * 1024 * 1024;

enum ProjectItemRole {
  ProjectSummaryRole = Qt::UserRole + 1,
  ProjectIconUrlRole,
  ProjectPixmapRole,
};

enum ReleaseItemRole {
  ReleaseIndexRole = Qt::UserRole + 1,
  ReleaseVersionRole,
  ReleaseChannelRole,
  ReleaseMetaLineRole,
  ReleaseFileLineRole,
  ReleaseDateSizeRole,
  ReleaseWarningRole,
};

QString releaseChannel(ModRelease::Channel channel) {
  switch (channel) {
  case ModRelease::Channel::Stable:
    return QObject::tr("稳定版");
  case ModRelease::Channel::Beta:
    return QStringLiteral("Beta");
  case ModRelease::Channel::Alpha:
    return QStringLiteral("Alpha");
  case ModRelease::Channel::Unknown:
    return QObject::tr("未知");
  }
  return {};
}

QString loaderDisplayName(const QString &loader) {
  return ResourceItemStyle::loaderName(loader, QObject::tr("原版"));
}

QString formatFileSize(qint64 bytes) {
  if (bytes < 0)
    return {};
  if (bytes < 1024)
    return QStringLiteral("%1 B").arg(bytes);
  if (bytes < 1024 * 1024)
    return QStringLiteral("%1 KB").arg(bytes / 1024.0, 0, 'f', 1);
  if (bytes < 1024LL * 1024 * 1024)
    return QStringLiteral("%1 MB").arg(bytes / (1024.0 * 1024.0), 0, 'f', 2);
  return QStringLiteral("%1 GB").arg(bytes / (1024.0 * 1024.0 * 1024.0), 0, 'f',
                                     2);
}

QString summarizeList(const QStringList &items, int limit) {
  if (items.isEmpty())
    return {};
  if (items.size() <= limit)
    return items.join(QStringLiteral(", "));
  QStringList head = items.mid(0, limit);
  return QObject::tr("%1 +%2").arg(head.join(QStringLiteral(", ")))
      .arg(items.size() - limit);
}

bool isLoopbackHost(const QString &host) {
  const auto lower = host.toLower();
  return lower == QStringLiteral("localhost") ||
         lower == QStringLiteral("127.0.0.1") ||
         lower == QStringLiteral("::1");
}

bool validIconUrl(const QUrl &url) {
  if (!url.isValid() || url.host().isEmpty())
    return false;
  if (url.scheme() == QStringLiteral("https"))
    return true;
  return url.scheme() == QStringLiteral("http") && isLoopbackHost(url.host());
}

QPixmap makeRoundedPixmap(const QImage &source, int size = kIconRenderSize,
                          int radius = 18) {
  if (source.isNull())
    return {};
  QImage scaled = source.scaled(size, size, Qt::KeepAspectRatioByExpanding,
                                Qt::SmoothTransformation);
  const int x = (scaled.width() - size) / 2;
  const int y = (scaled.height() - size) / 2;
  QImage cropped = scaled.copy(x, y, size, size);

  QImage out(size, size, QImage::Format_ARGB32_Premultiplied);
  out.fill(Qt::transparent);
  QPainter painter(&out);
  painter.setRenderHint(QPainter::Antialiasing);
  painter.setRenderHint(QPainter::SmoothPixmapTransform);
  QPainterPath clip;
  clip.addRoundedRect(QRectF(0, 0, size, size), radius, radius);
  painter.setClipPath(clip);
  painter.drawImage(0, 0, cropped);
  painter.end();
  return QPixmap::fromImage(out);
}

using ResourceItemStyle::mixColor;

QString elideTwoLines(const QString &text, const QFontMetrics &fm, int width,
                      QString *line2Out) {
  const QString cleaned = text.simplified();
  if (cleaned.isEmpty() || width <= 0) {
    if (line2Out)
      line2Out->clear();
    return {};
  }
  if (fm.horizontalAdvance(cleaned) <= width) {
    if (line2Out)
      line2Out->clear();
    return cleaned;
  }
  // 粗略按字符找到第一行最大前缀，尽量在空格处断行。
  int cut = cleaned.size();
  int lo = 1, hi = cleaned.size();
  while (lo <= hi) {
    const int mid = (lo + hi) / 2;
    if (fm.horizontalAdvance(cleaned.left(mid)) <= width) {
      cut = mid;
      lo = mid + 1;
    } else {
      hi = mid - 1;
    }
  }
  if (cut < cleaned.size()) {
    const int space = cleaned.lastIndexOf(QLatin1Char(' '), cut);
    if (space > cut / 2)
      cut = space;
  }
  const QString first = cleaned.left(cut).trimmed();
  const QString rest = cleaned.mid(cut).trimmed();
  if (line2Out)
    *line2Out = fm.elidedText(rest, Qt::ElideRight, width);
  return first;
}

class ProjectItemDelegate final : public QStyledItemDelegate {
public:
  using QStyledItemDelegate::QStyledItemDelegate;

  QSize sizeHint(const QStyleOptionViewItem &option,
                 const QModelIndex &index) const override {
    Q_UNUSED(index);
    const QFontMetrics titleFm(option.font);
    const int height = std::max(68, titleFm.height() * 3 + 22);
    return {240, height};
  }

  void paint(QPainter *painter, const QStyleOptionViewItem &option,
             const QModelIndex &index) const override {
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing);
    painter->setRenderHint(QPainter::SmoothPixmapTransform);

    QStyleOptionViewItem opt(option);
    initStyleOption(&opt, index);
    opt.text.clear();
    opt.icon = QIcon();
    const QStyle *style =
        opt.widget ? opt.widget->style() : QApplication::style();
    style->drawPrimitive(QStyle::PE_PanelItemViewItem, &opt, painter,
                         opt.widget);

    const QColor textCol = opt.palette.color(QPalette::Text);
    const QColor baseCol = opt.palette.color(QPalette::Base);
    const bool dark = baseCol.lightness() < textCol.lightness();
    const QColor mutedCol = mixColor(baseCol, textCol, dark ? 0.66 : 0.60);
    const QColor dividerCol = mixColor(baseCol, textCol, dark ? 0.11 : 0.08);

    const QRect content = opt.rect.adjusted(10, 8, -10, -8);
    using ResourceItemStyle::iconSize;
    const QRect iconRect(content.left(),
                         content.top() + (content.height() - iconSize) / 2,
                         iconSize, iconSize);

    const QPixmap pixmap = index.data(ProjectPixmapRole).value<QPixmap>();
    if (!pixmap.isNull())
      painter->drawPixmap(iconRect, pixmap);

    const int textLeft = iconRect.right() + 12;
    const int textWidth = std::max(0, content.right() - textLeft + 1);

    QFont titleFont = opt.font;
    titleFont.setWeight(QFont::DemiBold);
    const QFontMetrics titleFm(titleFont);
    const QString title =
        titleFm.elidedText(index.data(Qt::DisplayRole).toString(),
                           Qt::ElideRight, textWidth);
    const QRect titleRect(textLeft, content.top(), textWidth,
                          titleFm.height());
    painter->setFont(titleFont);
    painter->setPen(textCol);
    painter->drawText(titleRect, Qt::AlignLeft | Qt::AlignVCenter, title);

    QFont descFont = opt.font;
    if (descFont.pointSizeF() > 0)
      descFont.setPointSizeF(std::max(8.5, descFont.pointSizeF() - 1.0));
    const QFontMetrics descFm(descFont);
    QString descLine2;
    const QString descLine1 = elideTwoLines(
        index.data(ProjectSummaryRole).toString(), descFm, textWidth, &descLine2);

    painter->setFont(descFont);
    painter->setPen(mutedCol);
    const int descTop = titleRect.bottom() + 3;
    if (!descLine1.isEmpty()) {
      painter->drawText(QRect(textLeft, descTop, textWidth, descFm.height()),
                        Qt::AlignLeft | Qt::AlignVCenter, descLine1);
    }
    if (!descLine2.isEmpty()) {
      painter->drawText(
          QRect(textLeft, descTop + descFm.height() + 1, textWidth,
                descFm.height()),
          Qt::AlignLeft | Qt::AlignVCenter, descLine2);
    }

    if (!(opt.state & (QStyle::State_Selected | QStyle::State_MouseOver))) {
      painter->setPen(dividerCol);
      painter->drawLine(opt.rect.left() + 64, opt.rect.bottom(),
                        opt.rect.right() - 10, opt.rect.bottom());
    }
    painter->restore();
  }
};

class ReleaseItemDelegate final : public QStyledItemDelegate {
public:
  using QStyledItemDelegate::QStyledItemDelegate;

  QSize sizeHint(const QStyleOptionViewItem &option,
                 const QModelIndex &index) const override {
    Q_UNUSED(index);
    const QFontMetrics fm(option.font);
    const int height = std::max(74, fm.height() * 3 + 28);
    return {320, height};
  }

  void paint(QPainter *painter, const QStyleOptionViewItem &option,
             const QModelIndex &index) const override {
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing);

    QStyleOptionViewItem opt(option);
    initStyleOption(&opt, index);
    opt.text.clear();
    opt.icon = QIcon();
    const QStyle *style =
        opt.widget ? opt.widget->style() : QApplication::style();
    style->drawPrimitive(QStyle::PE_PanelItemViewItem, &opt, painter,
                         opt.widget);

    const QColor textCol = opt.palette.color(QPalette::Text);
    const QColor baseCol = opt.palette.color(QPalette::Base);
    const bool dark = baseCol.lightness() < textCol.lightness();
    const QColor mutedCol = mixColor(baseCol, textCol, dark ? 0.68 : 0.62);
    const QColor subtleCol = mixColor(baseCol, textCol, dark ? 0.52 : 0.48);
    const QColor dividerCol = mixColor(baseCol, textCol, dark ? 0.11 : 0.08);

    const QRect content = opt.rect.adjusted(12, 8, -12, -8);

    QFont titleFont = opt.font;
    titleFont.setWeight(QFont::DemiBold);
    const QFontMetrics titleFm(titleFont);

    QFont smallFont = opt.font;
    if (smallFont.pointSizeF() > 0)
      smallFont.setPointSizeF(std::max(8.5, smallFont.pointSizeF() - 1.0));
    const QFontMetrics smallFm(smallFont);

    QFont badgeFont = smallFont;
    badgeFont.setWeight(QFont::DemiBold);
    const QFontMetrics badgeFm(badgeFont);

    // Row 1: 版本号 + 发布渠道徽标 (左) | 日期与大小 (右)
    const QString dateSize = index.data(ReleaseDateSizeRole).toString();
    const int dateWidth =
        dateSize.isEmpty() ? 0 : smallFm.horizontalAdvance(dateSize) + 12;

    const auto channel = static_cast<ModRelease::Channel>(
        index.data(ReleaseChannelRole).toInt());
    const QString channelText = releaseChannel(channel);
    const int badgePadX = 7;
    const int badgeW = badgeFm.horizontalAdvance(channelText) + badgePadX * 2;
    const int badgeH = std::max(18, badgeFm.height() + 2);
    const int row1H = std::max(titleFm.height(), badgeH);

    const int maxVersionW =
        std::max(40, content.width() - dateWidth - badgeW - 10);
    const QString versionText = titleFm.elidedText(
        index.data(ReleaseVersionRole).toString(), Qt::ElideRight, maxVersionW);
    const int actualVersionW = titleFm.horizontalAdvance(versionText);

    painter->setFont(titleFont);
    painter->setPen(textCol);
    painter->drawText(QRect(content.left(), content.top(), actualVersionW, row1H),
                      Qt::AlignLeft | Qt::AlignVCenter, versionText);

    // 渠道徽标配色
    QColor badgeBg;
    QColor badgeFg;
    switch (channel) {
    case ModRelease::Channel::Stable:
      badgeBg = dark ? QColor(16, 185, 129, 46) : QColor(16, 185, 129, 32);
      badgeFg = dark ? QColor(QStringLiteral("#34d399"))
                     : QColor(QStringLiteral("#047857"));
      break;
    case ModRelease::Channel::Beta:
      badgeBg = dark ? QColor(245, 158, 11, 48) : QColor(245, 158, 11, 34);
      badgeFg = dark ? QColor(QStringLiteral("#fbbf24"))
                     : QColor(QStringLiteral("#b45309"));
      break;
    case ModRelease::Channel::Alpha:
      badgeBg = dark ? QColor(239, 68, 68, 48) : QColor(239, 68, 68, 30);
      badgeFg = dark ? QColor(QStringLiteral("#f87171"))
                     : QColor(QStringLiteral("#b91c1c"));
      break;
    case ModRelease::Channel::Unknown:
      badgeBg = mixColor(baseCol, textCol, dark ? 0.14 : 0.08);
      badgeFg = mutedCol;
      break;
    }
    const QRect badgeRect(content.left() + actualVersionW + 8,
                          content.top() + (row1H - badgeH) / 2, badgeW, badgeH);
    painter->setPen(Qt::NoPen);
    painter->setBrush(badgeBg);
    painter->drawRoundedRect(badgeRect, 5, 5);
    painter->setFont(badgeFont);
    painter->setPen(badgeFg);
    painter->drawText(badgeRect, Qt::AlignCenter, channelText);

    if (!dateSize.isEmpty()) {
      painter->setFont(smallFont);
      painter->setPen(mutedCol);
      painter->drawText(
          QRect(content.right() - dateWidth + 12, content.top(), dateWidth - 12,
                row1H),
          Qt::AlignRight | Qt::AlignVCenter, dateSize);
    }

    // Row 2: MC 版本 · 加载器 · 依赖概览 (左) | 警告标记 (右)
    const int row2Top = content.top() + row1H + 4;
    const QString warning = index.data(ReleaseWarningRole).toString();
    int warningW = 0;
    if (!warning.isEmpty()) {
      warningW = badgeFm.horizontalAdvance(warning) + 14;
      const QRect warnRect(content.right() - warningW + 1, row2Top, warningW,
                           smallFm.height() + 2);
      painter->setPen(Qt::NoPen);
      painter->setBrush(dark ? QColor(239, 68, 68, 40)
                             : QColor(239, 68, 68, 26));
      painter->drawRoundedRect(warnRect, 5, 5);
      painter->setFont(badgeFont);
      painter->setPen(dark ? QColor(QStringLiteral("#f87171"))
                           : QColor(QStringLiteral("#b91c1c")));
      painter->drawText(warnRect, Qt::AlignCenter, warning);
      warningW += 8;
    }

    const int metaW = std::max(0, content.width() - warningW);
    const QString metaLine = smallFm.elidedText(
        index.data(ReleaseMetaLineRole).toString(), Qt::ElideRight, metaW);
    painter->setFont(smallFont);
    painter->setPen(mutedCol);
    painter->drawText(QRect(content.left(), row2Top, metaW, smallFm.height()),
                      Qt::AlignLeft | Qt::AlignVCenter, metaLine);

    // Row 3: 文件名
    const int row3Top = row2Top + smallFm.height() + 3;
    const QString fileLine = smallFm.elidedText(
        index.data(ReleaseFileLineRole).toString(), Qt::ElideRight,
        content.width());
    painter->setFont(smallFont);
    painter->setPen(subtleCol);
    painter->drawText(
        QRect(content.left(), row3Top, content.width(), smallFm.height()),
        Qt::AlignLeft | Qt::AlignVCenter, fileLine);

    if (!(opt.state & (QStyle::State_Selected | QStyle::State_MouseOver))) {
      painter->setPen(dividerCol);
      painter->drawLine(opt.rect.left() + 12, opt.rect.bottom(),
                        opt.rect.right() - 12, opt.rect.bottom());
    }
    painter->restore();
  }
};
} // namespace

ResourceDownloadPage::ResourceDownloadPage(
    AppContext &context, DownloadManager &downloads,
    std::function<void(DownloadTaskPtr)> taskAdded, QWidget *parent)
    : QWidget(parent), context(context), downloads(downloads),
      taskAdded(std::move(taskAdded)), controls(new QWidget(this)),
      status(new QLabel(this)), instancePicker(new QComboBox),
      instanceSummary(new QLabel(controls)), sourcePicker(new QComboBox),
      kindPicker(new QComboBox), worldPicker(new QComboBox),
      filePickerRow(new QWidget(controls)), filePicker(new QComboBox),
      keyword(new QLineEdit), projectsCount(new QLabel(controls)),
      projects(new QListWidget), projectCard(new QFrame(controls)),
      projectIcon(new QLabel(projectCard)),
      projectTitle(new QLabel(projectCard)),
      projectSummary(new QLabel(projectCard)),
      openProjectPage(new QPushButton(tr("项目主页"), projectCard)),
      toggleDetails(new QToolButton(projectCard)),
      versionsCount(new QLabel(controls)), channelFilter(new QComboBox),
      versions(new QListWidget), details(new QPlainTextEdit),
      moreProjects(new QPushButton(tr("加载更多项目"))),
      moreVersions(new QPushButton(tr("加载更多版本"))),
      installButton(new QPushButton(tr("安装到所选实例"))),
      confirmModDependencies(new QCheckBox(tr("安装前确认模组依赖"))) {
  auto *layout = new QVBoxLayout(this);
  layout->addWidget(controls, 1);
  layout->addWidget(status);
  status->setObjectName("resourceStatus");
  status->setTextFormat(Qt::PlainText);
  status->setWordWrap(true);
  status->setTextInteractionFlags(Qt::TextSelectableByMouse);

  projects->setObjectName("resourceProjects");
  versions->setObjectName("resourceVersions");
  details->setObjectName("resourceDetails");
  installButton->setObjectName("installResource");
  keyword->setObjectName("resourceKeyword");
  filePicker->setObjectName("resourceFiles");
  filePicker->setAccessibleName(tr("安装文件"));
  instanceSummary->setObjectName("resourceInstanceSummary");
  projectsCount->setObjectName("resourceProjectsCount");
  versionsCount->setObjectName("resourceVersionsCount");
  projectCard->setObjectName("resourceProjectCard");
  projectTitle->setObjectName("resourceProjectTitle");
  projectSummary->setObjectName("resourceProjectSummary");

  for (auto *combo : {instancePicker, worldPicker, filePicker}) {
    combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    combo->setMinimumContentsLength(12);
  }
  keyword->setAccessibleName(tr("搜索资源"));
  keyword->setClearButtonEnabled(true);
  new QShortcut(QKeySequence::Find, this, [this] {
    keyword->setFocus();
    keyword->selectAll();
  });

  projects->setAccessibleName(tr("搜索结果"));
  projects->setItemDelegate(new ProjectItemDelegate(projects));
  projects->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
  projects->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  projects->setUniformItemSizes(true);

  versions->setAccessibleName(tr("可用版本"));
  versions->setItemDelegate(new ReleaseItemDelegate(versions));
  versions->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
  versions->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  versions->setUniformItemSizes(true);

  details->setAccessibleName(tr("版本详情"));
  details->setReadOnly(true);
  details->setMaximumHeight(124);
  details->setVisible(false);

  auto *body = new QVBoxLayout(controls);
  body->setSpacing(10);

  auto *targetRow = new QHBoxLayout;
  auto *instanceLabel = new QLabel(tr("目标实例"), controls);
  instanceLabel->setBuddy(instancePicker);
  instancePicker->setObjectName("resourceInstancePicker");
  instancePicker->setAccessibleName(tr("目标实例"));
  auto *refreshInstancesButton = new QPushButton(tr("刷新实例"), controls);
  targetRow->addWidget(instanceLabel);
  targetRow->addWidget(instancePicker, 1);
  worldPicker->setObjectName("resourceWorldPicker");
  worldPicker->setAccessibleName(tr("数据包目标存档"));
  worldPicker->setPlaceholderText(tr("选择存档"));
  worldLabel = new QLabel(tr("目标存档"), controls);
  worldLabel->setBuddy(worldPicker);
  targetRow->addWidget(worldLabel);
  targetRow->addWidget(worldPicker, 1);
  targetRow->addWidget(refreshInstancesButton);
  body->addLayout(targetRow);

  instanceSummary->setTextFormat(Qt::PlainText);
  instanceSummary->setWordWrap(true);
  body->addWidget(instanceSummary);

  auto *filters = new QHBoxLayout;
  auto *sourceLabel = new QLabel(tr("来源"), controls);
  sourceLabel->setBuddy(sourcePicker);
  sourcePicker->setObjectName("resourceSourcePicker");
  sourcePicker->setAccessibleName(tr("资源来源"));
  sourcePicker->addItem(QStringLiteral("Modrinth"), QStringLiteral("modrinth"));
  sourcePicker->addItem(QStringLiteral("CurseForge"),
                        QStringLiteral("curseforge"));
  kindPicker->setObjectName("resourceKindPicker");
  kindPicker->setAccessibleName(tr("资源类型"));
  for (auto type : {ResourceKind::Mod, ResourceKind::ResourcePack,
                    ResourceKind::ShaderPack, ResourceKind::DataPack,
                    ResourceKind::World})
    kindPicker->addItem(InstanceResources::label(type), int(type));
  auto *settings = new QPushButton(tr("镜像源"), controls);
  settings->setObjectName("openMirrorSettings");
  connect(settings, &QPushButton::clicked, this, [this] {
    emit mirrorSettingsRequested(sourcePicker->currentData().toString());
  });
  auto *searchButton = new QPushButton(tr("搜索"));
  searchButton->setObjectName("resourceSearch");
  filters->addWidget(kindPicker);
  filters->addWidget(sourceLabel);
  filters->addWidget(sourcePicker);
  filters->addWidget(keyword, 1);
  filters->addWidget(searchButton);
  filters->addWidget(settings);
  body->addLayout(filters);

  auto *splitter = new QSplitter(Qt::Horizontal, controls);
  splitter->setChildrenCollapsible(false);

  // 左侧：搜索结果列表（带 Mod 图标与简介）
  auto *leftPane = new QWidget(splitter);
  auto *left = new QVBoxLayout(leftPane);
  left->setContentsMargins(0, 0, 4, 0);
  left->setSpacing(6);
  auto *leftHeader = new QHBoxLayout;
  auto *leftHeading = new QLabel(tr("搜索结果"), leftPane);
  leftHeading->setObjectName("resourceSectionHeading");
  leftHeader->addWidget(leftHeading);
  leftHeader->addStretch();
  leftHeader->addWidget(projectsCount);
  left->addLayout(leftHeader);
  left->addWidget(projects, 1);
  left->addWidget(moreProjects);

  // 右侧：紧凑项目头部 + 大空间版本列表
  auto *rightPane = new QWidget(splitter);
  auto *right = new QVBoxLayout(rightPane);
  right->setContentsMargins(4, 0, 0, 0);
  right->setSpacing(8);

  auto *cardLayout = new QHBoxLayout(projectCard);
  cardLayout->setContentsMargins(12, 10, 12, 10);
  cardLayout->setSpacing(12);
  projectIcon->setFixedSize(48, 48);
  projectIcon->setScaledContents(true);
  auto *cardText = new QVBoxLayout;
  cardText->setSpacing(2);
  projectTitle->setTextFormat(Qt::PlainText);
  projectSummary->setTextFormat(Qt::PlainText);
  projectSummary->setWordWrap(true);
  cardText->addWidget(projectTitle);
  cardText->addWidget(projectSummary);
  auto *cardActions = new QHBoxLayout;
  cardActions->setSpacing(6);
  openProjectPage->setToolTip(tr("在浏览器中打开项目主页"));
  toggleDetails->setText(tr("详情"));
  toggleDetails->setCheckable(true);
  toggleDetails->setToolTip(tr("展开或收起技术详情与依赖信息"));
  cardActions->addWidget(openProjectPage);
  cardActions->addWidget(toggleDetails);
  cardLayout->addWidget(projectIcon, 0, Qt::AlignVCenter);
  cardLayout->addLayout(cardText, 1);
  cardLayout->addLayout(cardActions, 0);
  right->addWidget(projectCard);

  auto *rightHeader = new QHBoxLayout;
  auto *rightHeading = new QLabel(tr("可用版本"), rightPane);
  rightHeading->setObjectName("resourceSectionHeading");
  channelFilter->setObjectName("resourceChannelFilter");
  channelFilter->setAccessibleName(tr("发布渠道筛选"));
  channelFilter->addItem(tr("全部渠道"), -1);
  channelFilter->addItem(tr("仅稳定版"), int(ModRelease::Channel::Stable));
  channelFilter->addItem(QStringLiteral("Beta"),
                         int(ModRelease::Channel::Beta));
  channelFilter->addItem(QStringLiteral("Alpha"),
                         int(ModRelease::Channel::Alpha));
  rightHeader->addWidget(rightHeading);
  rightHeader->addWidget(versionsCount);
  rightHeader->addStretch();
  rightHeader->addWidget(channelFilter);
  right->addLayout(rightHeader);

  right->addWidget(versions, 1);

  auto *fileRowLayout = new QHBoxLayout(filePickerRow);
  fileRowLayout->setContentsMargins(0, 0, 0, 0);
  fileRowLayout->setSpacing(8);
  auto *fileLabel = new QLabel(tr("安装文件"), filePickerRow);
  fileLabel->setBuddy(filePicker);
  fileRowLayout->addWidget(fileLabel);
  fileRowLayout->addWidget(filePicker, 1);
  right->addWidget(filePickerRow);

  right->addWidget(moreVersions);
  right->addWidget(details);

  splitter->addWidget(leftPane);
  splitter->addWidget(rightPane);
  splitter->setStretchFactor(0, 5);
  splitter->setStretchFactor(1, 7);
  body->addWidget(splitter, 1);

  auto *actions = new QHBoxLayout;
  actions->addWidget(confirmModDependencies);
  actions->addStretch();
  actions->addWidget(installButton);
  body->addLayout(actions);

  confirmModDependencies->setObjectName("confirmModDependencies");
  confirmModDependencies->setChecked(
      QSettings().value("mods/confirmModDependencies", true).toBool());
  connect(confirmModDependencies, &QCheckBox::toggled, this, [](bool checked) {
    QSettings().setValue("mods/confirmModDependencies", checked);
  });
  connect(installButton, &QPushButton::clicked, this,
          &ResourceDownloadPage::installSelected);
  connect(refreshInstancesButton, &QPushButton::clicked, this,
          &ResourceDownloadPage::reloadInstances);
  connect(instancePicker, &QComboBox::currentIndexChanged, this,
          [this](int) { resetQuery(); });
  connect(openProjectPage, &QPushButton::clicked, this, [this] {
    const int row = projects->currentRow();
    if (row >= 0 && row < projectResults.size() &&
        projectResults.at(row).projectUrl.isValid()) {
      QDesktopServices::openUrl(projectResults.at(row).projectUrl);
    }
  });
  connect(toggleDetails, &QToolButton::toggled, details, &QWidget::setVisible);

  reloadInstances();
  resetQuery();
  connect(kindPicker, &QComboBox::currentIndexChanged, this,
          &ResourceDownloadPage::resetQuery);
  connect(sourcePicker, &QComboBox::currentIndexChanged, this,
          &ResourceDownloadPage::resetQuery);
  connect(worldPicker, &QComboBox::currentIndexChanged, this, [this] {
    updateInstanceInfo();
    installButton->setEnabled(canInstall());
  });
  connect(filePicker, &QComboBox::currentIndexChanged, this, [this](int row) {
    if (row >= 0)
      showVersion(selectedReleaseIndex());
    else
      installButton->setEnabled(false);
  });
  connect(channelFilter, &QComboBox::currentIndexChanged, this, [this](int) {
    rebuildVersionList(selectedReleaseIndex());
  });
  connect(searchButton, &QPushButton::clicked, this, [this] { search(false); });
  connect(keyword, &QLineEdit::returnPressed, this, [this] { search(false); });
  connect(moreProjects, &QPushButton::clicked, this, [this] { search(true); });
  connect(moreVersions, &QPushButton::clicked, this,
          [this] { loadVersions(true); });
  connect(projects, &QListWidget::currentRowChanged, this, [this](int row) {
    updateProjectHeader();
    if (row >= 0)
      loadVersions(false);
  });
  connect(versions, &QListWidget::currentRowChanged, this, [this](int) {
    showVersion(selectedReleaseIndex());
  });
  connect(versions, &QListWidget::itemDoubleClicked, this,
          [this](QListWidgetItem *) {
            if (canInstall())
              installSelected();
          });
}

const ResourceDownloadPage::InstanceTarget *
ResourceDownloadPage::selectedInstance() const {
  const int idx = instancePicker->currentIndex();
  if (idx < 0 || idx >= instanceTargets.size())
    return nullptr;
  return &instanceTargets.at(idx);
}

int ResourceDownloadPage::selectedReleaseIndex() const {
  if (auto *item = versions->currentItem()) {
    bool ok = false;
    const int idx = item->data(ReleaseIndexRole).toInt(&ok);
    if (ok && idx >= 0 && idx < releaseResults.size())
      return idx;
  }
  return -1;
}

bool ResourceDownloadPage::isReleaseCompatible(
    const ModRelease &release) const {
  const auto *target = selectedInstance();
  if (!target)
    return false;
  if (!target->filter.minecraftVersion.isEmpty() &&
      !release.minecraftVersions.contains(target->filter.minecraftVersion))
    return false;
  if (kind() == ResourceKind::Mod) {
    return !target->filter.loader.isEmpty() &&
           release.loaders.contains(target->filter.loader);
  }
  if (kind() == ResourceKind::DataPack &&
      sourcePicker->currentData() == "modrinth" &&
      !release.loaders.contains("datapack")) {
    return false;
  }
  return true;
}

ResourceKind ResourceDownloadPage::kind() const {
  return static_cast<ResourceKind>(kindPicker->currentData().toInt());
}

QPixmap ResourceDownloadPage::fallbackIcon(const QString &name,
                                           ResourceKind resourceKind) const {
  QImage img(kIconRenderSize, kIconRenderSize,
             QImage::Format_ARGB32_Premultiplied);
  img.fill(Qt::transparent);

  QPainter painter(&img);
  ResourceItemStyle::drawInitial(painter, img.rect(), name,
                                 InstanceResources::label(resourceKind),
                                 palette(), font());
  painter.end();
  return QPixmap::fromImage(img);
}

void ResourceDownloadPage::requestProjectIcon(const QUrl &url) {
  if (!validIconUrl(url))
    return;
  const QString key = url.toString();
  if (iconCache.contains(key) || pendingIcons.contains(key))
    return;
  pendingIcons.insert(key);

  fetchIcon(url, zml::sources::fileUrls({url.toString(QUrl::FullyEncoded)}));
}

void ResourceDownloadPage::fetchIcon(const QUrl &url, QStringList candidates) {
  const auto key = url.toString();
  auto req = zml::http::request(QUrl(candidates.takeFirst()));
  req.setRawHeader("User-Agent", zml::sources::userAgent);
  req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                   QNetworkRequest::NoLessSafeRedirectPolicy);
  req.setTransferTimeout(10000);
  req.setRawHeader("Accept", "image/*");

  auto *reply = iconNetwork.get(req);
  zml::http::receive(
      reply, this, kIconMaxBytes,
      [this, url, key, candidates](zml::http::Response response) {
        const QImage image = response.ok() ? QImage::fromData(response.body) : QImage{};
        if (image.isNull() && !candidates.isEmpty())
          return fetchIcon(url, candidates);
        pendingIcons.remove(key);
        if (image.isNull())
          return;
        const QPixmap rounded = makeRoundedPixmap(image);
        if (rounded.isNull())
          return;
        if (iconCache.size() >= kIconCacheLimit)
          iconCache.clear();
        iconCache.insert(key, rounded);
        applyLoadedIcon(url, rounded);
      });
}

void ResourceDownloadPage::applyLoadedIcon(const QUrl &url,
                                           const QPixmap &pixmap) {
  const QString key = url.toString();
  if (auto *dialog = findChild<ModDependencyView *>())
    dialog->applyIcon(url, pixmap);
  bool updatedList = false;
  for (int i = 0; i < projects->count(); ++i) {
    auto *item = projects->item(i);
    if (item->data(ProjectIconUrlRole).toString() == key) {
      item->setData(ProjectPixmapRole, pixmap);
      updatedList = true;
    }
  }
  if (updatedList)
    projects->viewport()->update();

  const int row = projects->currentRow();
  if (row >= 0 && row < projectResults.size() &&
      projectResults.at(row).iconUrl.toString() == key) {
    projectIcon->setPixmap(pixmap);
  }
}

void ResourceDownloadPage::updateProjectHeader() {
  const int row = projects->currentRow();
  if (row < 0 || row >= projectResults.size()) {
    projectIcon->setPixmap(fallbackIcon({}, kind()));
    projectTitle->setText(tr("选择左侧项目以浏览版本"));
    projectSummary->setText(
        tr("搜索并点击左侧的%1，右侧将列出所有可用版本。双击版本即可快速安装。")
            .arg(InstanceResources::label(kind())));
    openProjectPage->setVisible(false);
    toggleDetails->setEnabled(false);
    return;
  }
  const auto &project = projectResults.at(row);
  const QString iconKey = project.iconUrl.toString();
  if (!iconKey.isEmpty() && iconCache.contains(iconKey))
    projectIcon->setPixmap(iconCache.value(iconKey));
  else
    projectIcon->setPixmap(fallbackIcon(project.name, project.kind));

  projectTitle->setText(project.name);
  projectSummary->setText(project.summary.isEmpty() ? tr("暂无项目简介。")
                                                    : project.summary);
  projectSummary->setToolTip(project.summary);
  openProjectPage->setVisible(project.projectUrl.isValid());
  toggleDetails->setEnabled(true);
}

void ResourceDownloadPage::rebuildVersionList(int preferredReleaseIndex) {
  const QSignalBlocker blocker(versions);
  versions->clear();

  const int filterChannel = channelFilter->currentData().toInt();
  int selectRow = -1;

  for (int i = 0; i < releaseResults.size(); ++i) {
    const auto &release = releaseResults.at(i);
    if (filterChannel >= 0 && int(release.channel) != filterChannel)
      continue;

    auto *item = new QListWidgetItem(versions);
    item->setData(ReleaseIndexRole, i);
    item->setData(ReleaseVersionRole,
                  release.version.isEmpty() ? release.releaseId
                                            : release.version);
    item->setData(ReleaseChannelRole, int(release.channel));

    // 主文件与大小
    const ModFile *primaryFile = nullptr;
    int downloadableCount = 0;
    for (const auto &file : release.files) {
      const bool okExt = kind() == ResourceKind::Mod
                             ? file.fileName.endsWith(".jar", Qt::CaseInsensitive)
                             : file.fileName.endsWith(".zip", Qt::CaseInsensitive);
      const bool okDownload =
          okExt && !file.urls.isEmpty() && !file.hashes.isEmpty() &&
          (kind() == ResourceKind::Mod || file.size > 0);
      if (okDownload)
        ++downloadableCount;
      if (!primaryFile || (file.primary && okDownload) ||
          (!primaryFile->primary && file.primary))
        primaryFile = &file;
    }

    QStringList dateSizeParts;
    if (release.publishedAt.isValid())
      dateSizeParts.append(
          release.publishedAt.toLocalTime().toString(QStringLiteral("yyyy-MM-dd")));
    if (primaryFile && primaryFile->size > 0)
      dateSizeParts.append(formatFileSize(primaryFile->size));
    item->setData(ReleaseDateSizeRole,
                  dateSizeParts.join(QStringLiteral(" · ")));

    // 元信息行：MC 版本 · 加载器 · 依赖计数
    QStringList metaParts;
    if (!release.minecraftVersions.isEmpty())
      metaParts.append(
          tr("MC %1").arg(summarizeList(release.minecraftVersions, 3)));
    if (!release.loaders.isEmpty()) {
      QStringList prettyLoaders;
      for (const auto &loader : release.loaders) {
        if (loader == "datapack")
          prettyLoaders.append(tr("数据包"));
        else
          prettyLoaders.append(loaderDisplayName(loader));
      }
      metaParts.append(prettyLoaders.join(QStringLiteral(" / ")));
    }
    if (kind() == ResourceKind::Mod && release.dependencies) {
      int reqCount = 0;
      int optCount = 0;
      for (const auto &dep : *release.dependencies) {
        if (dep.kind == ModDependency::Kind::Required)
          ++reqCount;
        else if (dep.kind == ModDependency::Kind::Optional)
          ++optCount;
      }
      if (reqCount > 0 && optCount > 0)
        metaParts.append(tr("必需依赖 %1 · 可选 %2").arg(reqCount).arg(optCount));
      else if (reqCount > 0)
        metaParts.append(tr("必需依赖 %1").arg(reqCount));
      else if (optCount > 0)
        metaParts.append(tr("可选依赖 %1").arg(optCount));
      else
        metaParts.append(tr("无依赖"));
    }
    item->setData(ReleaseMetaLineRole, metaParts.join(QStringLiteral(" · ")));

    QString fileLine;
    if (primaryFile) {
      fileLine = primaryFile->fileName;
      if (release.files.size() > 1)
        fileLine += tr("（共 %1 个文件）").arg(release.files.size());
    } else {
      fileLine = tr("无可用文件");
    }
    item->setData(ReleaseFileLineRole, fileLine);

    QString warning;
    if (!isReleaseCompatible(release))
      warning = tr("不兼容当前实例");
    else if (downloadableCount == 0)
      warning = tr("需官网下载");
    item->setData(ReleaseWarningRole, warning);

    QStringList tip;
    tip << (release.version.isEmpty() ? release.releaseId : release.version);
    if (!release.minecraftVersions.isEmpty())
      tip << tr("支持版本：%1").arg(release.minecraftVersions.join(", "));
    if (primaryFile)
      tip << tr("文件：%1").arg(primaryFile->fileName);
    item->setToolTip(tip.join('\n'));

    if (i == preferredReleaseIndex)
      selectRow = versions->count() - 1;
  }

  if (releaseResults.isEmpty()) {
    versionsCount->clear();
  } else if (versions->count() == releaseResults.size()) {
    versionsCount->setText(tr("（%1 个）").arg(versions->count()));
  } else {
    versionsCount->setText(
        tr("（显示 %1 / %2 个）").arg(versions->count()).arg(releaseResults.size()));
  }

  if (versions->count() > 0) {
    versions->setCurrentRow(selectRow >= 0 ? selectRow : 0);
    showVersion(selectedReleaseIndex());
  } else {
    filePicker->clear();
    details->clear();
    installButton->setEnabled(false);
  }
}

void ResourceDownloadPage::showDetailsMessage(const QString &text) {
  details->setPlainText(text);
  if (!text.isEmpty()) {
    const QSignalBlocker block(toggleDetails);
    toggleDetails->setChecked(true);
    details->setVisible(true);
  }
}

bool ResourceDownloadPage::selectInstance(const QString &gameDirectory) {
  return selectResource(gameDirectory, ResourceKind::Mod);
}

bool ResourceDownloadPage::selectResource(const QString &gameDirectory,
                                          ResourceKind selected,
                                          const QString &world) {
  if (working)
    return false;
  reloadInstances();
  for (int i = 0; i < instanceTargets.size(); ++i) {
    if (instanceTargets.at(i).gameDir.absolutePath() != gameDirectory)
      continue;
    const QSignalBlocker a(instancePicker), b(kindPicker);
    instancePicker->setCurrentIndex(i);
    kindPicker->setCurrentIndex(kindPicker->findData(int(selected)));
    resetQuery();
    if (selected == ResourceKind::DataPack)
      worldPicker->setCurrentIndex(worldPicker->findText(world));
    keyword->setFocus();
    return true;
  }
  return false;
}

void ResourceDownloadPage::sourceChanged(const QString &id) {
  if (sourcePicker->currentData() != id)
    return;
  if (working) {
    pendingSourceChange = true;
    return;
  }
  dependencyNames.clear();
  requestedNames.clear();
  resetQuery();
}

void ResourceDownloadPage::resetQuery() {
  projectCursor.clear();
  releaseCursor.clear();
  projectResults.clear();
  releaseResults.clear();
  projects->clear();
  projectsCount->clear();
  versions->clear();
  versionsCount->clear();
  filePicker->clear();
  details->clear();
  {
    const QSignalBlocker block(toggleDetails);
    toggleDetails->setChecked(false);
    details->setVisible(false);
  }
  {
    const QSignalBlocker block(channelFilter);
    channelFilter->setCurrentIndex(0);
  }
  status->clear();
  const auto selected = kind();
  const bool isMod = selected == ResourceKind::Mod;
  const bool isWorld = selected == ResourceKind::World;
  if (isWorld) {
    QSignalBlocker blocker(sourcePicker);
    sourcePicker->setCurrentIndex(sourcePicker->findData("curseforge"));
  }
  sourcePicker->setEnabled(!isWorld);
  confirmModDependencies->setVisible(isMod);
  filePickerRow->setVisible(!isMod);
  worldLabel->setVisible(selected == ResourceKind::DataPack);
  worldPicker->setVisible(selected == ResourceKind::DataPack);
  keyword->setPlaceholderText(
      tr("搜索%1").arg(InstanceResources::label(selected)));
  if (sourcePicker->currentData() == "curseforge" &&
      !CurseForgeSource::available())
    status->setText(tr("请点击「镜像源」为 CurseForge 设置 API Key 或启用 MCIM。"));
  reloadWorlds();
  updateInstanceInfo();
  updateProjectHeader();
  setBusy(false);
}

void ResourceDownloadPage::reloadWorlds() {
  const QSignalBlocker block(worldPicker);
  const auto *target = selectedInstance();
  const auto path = target ? target->gameDir.absolutePath() : QString{};
  const auto previous = worldPicker->property("instancePath").toString() == path
                            ? worldPicker->currentText()
                            : QString{};
  worldPicker->clear();
  worldPicker->setProperty("instancePath", path);
  if (target && kind() == ResourceKind::DataPack)
    worldPicker->addItems(InstanceResources::worlds(target->gameDir));
  worldPicker->setCurrentIndex(worldPicker->findText(previous));
}

bool ResourceDownloadPage::canInstall() const {
  const auto *target = selectedInstance();
  const int row = selectedReleaseIndex();
  if (!target || row < 0 || row >= releaseResults.size() ||
      projects->currentRow() < 0 ||
      projects->currentRow() >= projectResults.size())
    return false;
  const auto &release = releaseResults.at(row);
  if (!target->filter.minecraftVersion.isEmpty() &&
      !release.minecraftVersions.contains(target->filter.minecraftVersion))
    return false;
  if (sourcePicker->currentData() == "curseforge" &&
      !CurseForgeSource::available())
    return false;
  if (kind() == ResourceKind::Mod)
    return !target->filter.loader.isEmpty() &&
           release.loaders.contains(target->filter.loader) &&
           std::ranges::any_of(release.files, [](const ModFile &file) {
             return file.fileName.endsWith(".jar", Qt::CaseInsensitive) &&
                    !file.urls.isEmpty() && !file.hashes.isEmpty();
           });
  if (kind() == ResourceKind::DataPack &&
      (worldPicker->currentIndex() < 0 ||
       (sourcePicker->currentData() == "modrinth" &&
        !release.loaders.contains("datapack"))))
    return false;
  return filePicker->currentIndex() >= 0;
}

void ResourceDownloadPage::installArchive() {
  const auto *target = selectedInstance();
  const int releaseIndex = selectedReleaseIndex();
  if (!target || releaseIndex < 0 || !canInstall())
    return;
  const auto &release = releaseResults.at(releaseIndex);
  const auto file = release.files.at(filePicker->currentData().toInt());
  auto ref = projectResults.at(projects->currentRow()).ref;
  ref.releaseId = release.releaseId;
  const auto game = target->gameDir;
  const auto minecraft = target->filter.minecraftVersion;
  InstanceResources resources(game, target->root.modLibrary());
  ResourceTarget destination{kind(), {}};
  if (kind() == ResourceKind::DataPack)
    destination.world = worldPicker->currentText();
  if (kind() == ResourceKind::World) {
    bool ok = false;
    destination.world =
        QInputDialog::getText(this, tr("安装地图"),
                              tr("新存档名称（不会覆盖已有存档）"),
                              QLineEdit::Normal,
                              QFileInfo(file.fileName).completeBaseName(), &ok)
            .trimmed();
    if (!ok || destination.world.isEmpty())
      return;
  }
  setBusy(true);
  auto start = [this, resources = std::move(resources), game, destination,
                ref](ModFile selected) {
    status->setText(tr("正在检查共享库并安装%1…")
                        .arg(InstanceResources::label(destination.kind)));
    const QPointer<ResourceDownloadPage> page(this);
    installResource(
        downloads, resources, destination, ref, std::move(selected), taskAdded,
        [page, game](std::expected<ResourceInstall, QString> outcome) {
          if (!page)
            return;
          page->status->setText(
              outcome ? tr("安装完成：%1")
                            .arg(QDir::toNativeSeparators(outcome->path))
                      : outcome.error());
          page->setBusy(false);
          if (outcome)
            emit page->resourcesChanged(game.absolutePath());
        });
  };
  if (ref.sourceId != "curseforge")
    return start(file);

  // 搜索后作者可能关闭分发。命中本地库前也要重新核对精确发布，只使用最新直链。
  status->setText(tr("正在核对 CurseForge 分发权限和文件信息…"));
  (void)curseForge.getModInfo({ref, {}, {}}).then(
      this,
      [this, start = std::move(start), minecraft, file,
       type = destination.kind](std::expected<ModInfo, ModSourceError> info) {
        if (!info) {
          status->setText(info.error().message);
          setBusy(false);
          return;
        }
        const auto release = info->releases.value(0);
        const auto current = release.files.value(0);
        if (info->project.kind != type || current.urls.isEmpty() ||
            (!minecraft.isEmpty() &&
             !release.minecraftVersions.contains(minecraft)) ||
            current.fileName != file.fileName || current.size != file.size ||
            current.hashes.value("sha1") != file.hashes.value("sha1")) {
          status->setText(
              tr("该发布的分发权限、版本或文件已变更。请重新搜索并确认。"));
          setBusy(false);
          return;
        }
        start(current);
      });
}

void ResourceDownloadPage::reloadInstances() {
  if (working) {
    pendingReload = true;
    return;
  }
  const auto *prev = selectedInstance();
  const QString previousDir = prev ? prev->gameDir.absolutePath() : QString{};
  const ModFilter previousFilter = prev ? prev->filter : ModFilter{};

  const QSignalBlocker blocker(instancePicker);
  instancePicker->clear();
  instanceTargets.clear();

  int preferredIndex = -1;
  int selectedByRootIndex = -1;
  int firstModdedIndex = -1;

  for (const auto &root : std::as_const(context.minecraftDirs)) {
    for (const auto &instance : root.instances) {
      const auto &spec = instance.usingVersion ? instance.usingVersion->spec
                                               : instance.requiredVersion;
      QString loader;
      if (!spec.fabricVersion.isEmpty())
        loader = QStringLiteral("fabric");
      else if (!spec.quiltVersion.isEmpty())
        loader = QStringLiteral("quilt");
      else if (!spec.neoforgeVersion.isEmpty())
        loader = QStringLiteral("neoforge");
      else if (!spec.forgeVersion.isEmpty())
        loader = QStringLiteral("forge");

      const QString mcVersion = spec.minecraftVersion;
      const int idx = static_cast<int>(instanceTargets.size());
      instanceTargets.append({root,
                              instance.directory,
                              instance.name(),
                              {mcVersion, loader},
                              instance.mods});

      const QString versionPart =
          mcVersion.isEmpty() ? tr("未指定版本") : mcVersion;
      instancePicker->addItem(tr("%1 · %2 · %3")
                                  .arg(instance.name(), versionPart,
                                       loaderDisplayName(loader)));

      if (!previousDir.isEmpty() &&
          instance.directory.absolutePath() == previousDir)
        preferredIndex = idx;
      if (selectedByRootIndex < 0 && !root.selectedInstance.isEmpty() &&
          instance.name() == root.selectedInstance)
        selectedByRootIndex = idx;
      if (firstModdedIndex < 0 && !loader.isEmpty())
        firstModdedIndex = idx;
    }
  }

  if (instanceTargets.isEmpty()) {
    instancePicker->addItem(tr("暂无可用实例"));
    instancePicker->setEnabled(false);
  } else {
    instancePicker->setEnabled(true);
    int targetIdx = preferredIndex;
    if (targetIdx < 0)
      targetIdx = selectedByRootIndex;
    if (targetIdx < 0)
      targetIdx = firstModdedIndex;
    if (targetIdx < 0)
      targetIdx = 0;
    instancePicker->setCurrentIndex(targetIdx);
  }

  reloadWorlds();
  updateInstanceInfo();
  const auto *current = selectedInstance();
  const bool filterChanged =
      !current ||
      current->filter.minecraftVersion != previousFilter.minecraftVersion ||
      current->filter.loader != previousFilter.loader;
  if (filterChanged && (!projectResults.isEmpty() || !releaseResults.isEmpty())) {
    projectCursor.clear();
    releaseCursor.clear();
    projectResults.clear();
    releaseResults.clear();
    projects->clear();
    projectsCount->clear();
    versions->clear();
    versionsCount->clear();
    filePicker->clear();
    details->clear();
    updateProjectHeader();
  }
  setBusy(false);
}

void ResourceDownloadPage::updateInstanceInfo() {
  const auto *target = selectedInstance();
  if (!target) {
    instanceSummary->setText(
        tr("请先在首页创建并配置实例，再按实例搜索和安装资源。"));
    return;
  }
  const QString modsPath = target->gameDir.filePath(QStringLiteral("mods"));
  const QString mcVersion = target->filter.minecraftVersion.isEmpty()
                                ? tr("未指定")
                                : target->filter.minecraftVersion;
  if (kind() != ResourceKind::Mod) {
    auto dir = InstanceResources::directory(
        target->gameDir, {kind(), worldPicker->currentText()});
    if (!dir) {
      instanceSummary->setText(dir.error());
      return;
    }
    auto message =
        tr("Minecraft %1 · %2 · %3")
            .arg(mcVersion, InstanceResources::label(kind()),
                 QDir::toNativeSeparators(dir->path()));
    if (kind() == ResourceKind::ShaderPack)
      message += tr(" · 请在游戏中选择兼容的光影加载器。");
    instanceSummary->setText(message);
  } else if (target->filter.loader.isEmpty()) {
    instanceSummary->setText(
        tr("筛选：Minecraft %1 · 原版（未配置模组加载器，无法安装模组） · 目录：%2")
            .arg(mcVersion, modsPath));
  } else {
    instanceSummary->setText(
        tr("筛选：Minecraft %1 · %2 · 安装目录：%3")
            .arg(mcVersion, loaderDisplayName(target->filter.loader), modsPath));
  }
}

void ResourceDownloadPage::setBusy(bool busy) {
  const bool changed = working != busy;
  working = busy;
  controls->setEnabled(!busy);
  if (changed)
    emit busyChanged();
  if (!busy && pendingSourceChange) {
    pendingSourceChange = false;
    sourceChanged(sourcePicker->currentData().toString());
    return;
  }
  if (!busy && pendingReload) {
    pendingReload = false;
    reloadInstances();
    return;
  }
  instancePicker->setEnabled(!instanceTargets.isEmpty());
  moreProjects->setEnabled(!projectCursor.isEmpty());
  moreProjects->setVisible(!projectCursor.isEmpty());
  moreVersions->setEnabled(!releaseCursor.isEmpty());
  moreVersions->setVisible(!releaseCursor.isEmpty());
  installButton->setEnabled(canInstall());
}

void ResourceDownloadPage::search(bool nextPage) {
  auto *source = sources.value(sourcePicker->currentData().toString());
  if (!source)
    return;
  const auto *target = selectedInstance();
  if (!target) {
    status->setText(tr("请先在首页创建实例。"));
    return;
  }
  if (!nextPage) {
    currentSearch = {keyword->text().trimmed(), target->filter, {}};
    currentSearch.filter.kind = kind();
    if (kind() != ResourceKind::Mod)
      currentSearch.filter.loader.clear();
    projectCursor.clear();
    releaseCursor.clear();
    projectResults.clear();
    releaseResults.clear();
    projects->clear();
    projectsCount->clear();
    versions->clear();
    versionsCount->clear();
    filePicker->clear();
    details->clear();
    updateProjectHeader();
  }
  auto request = currentSearch;
  request.cursor = projectCursor;
  setBusy(true);
  status->setText(tr("正在搜索 %1…").arg(sourcePicker->currentText()));
  (void)source->search(std::move(request))
      .then(this, [this](std::expected<ModSearchPage, ModSourceError> result) {
        if (result) {
          for (const auto &project : result->projects) {
            projectResults.append(project);
            auto *item = new QListWidgetItem(project.name, projects);
            item->setData(ProjectSummaryRole, project.summary);
            const QString iconKey = project.iconUrl.toString();
            item->setData(ProjectIconUrlRole, iconKey);
            if (!iconKey.isEmpty() && iconCache.contains(iconKey)) {
              item->setData(ProjectPixmapRole, iconCache.value(iconKey));
            } else {
              item->setData(ProjectPixmapRole,
                            fallbackIcon(project.name, project.kind));
              if (project.iconUrl.isValid())
                requestProjectIcon(project.iconUrl);
            }
            item->setToolTip(project.summary.isEmpty()
                                 ? project.name
                                 : project.name + QStringLiteral("\n") +
                                       project.summary);
          }
          projectCursor = result->nextCursor;
          projectsCount->setText(
              projectResults.isEmpty()
                  ? QString{}
                  : tr("%1 个项目").arg(projectResults.size()));
          status->setText(
              projectResults.isEmpty()
                  ? tr("没有匹配的%1。").arg(InstanceResources::label(kind()))
                  : tr("已加载 %1 个项目，点击左侧项目查看可用版本。")
                        .arg(projectResults.size()));
        } else {
          status->setText(result.error().message);
        }
        setBusy(false);
      });
}

void ResourceDownloadPage::loadVersions(bool nextPage) {
  const auto row = projects->currentRow();
  if (row < 0 || row >= projectResults.size())
    return;
  auto *source = sources.value(projectResults.at(row).ref.sourceId);
  if (!source)
    return;
  const int prevSelected = nextPage ? selectedReleaseIndex() : -1;
  if (!nextPage) {
    releaseCursor.clear();
    releaseResults.clear();
    versions->clear();
    versionsCount->clear();
    filePicker->clear();
    details->clear();
  }
  setBusy(true);
  status->setText(tr("正在查询版本…"));
  (void)source
      ->getModInfo(
          {projectResults.at(row).ref, currentSearch.filter, releaseCursor})
      .then(this, [this,
                   prevSelected](std::expected<ModInfo, ModSourceError> result) {
        if (result) {
          for (const auto &version : result->releases)
            releaseResults.append(version);
          releaseCursor = result->nextCursor;
          rebuildVersionList(prevSelected);
          status->setText(
              releaseResults.isEmpty()
                  ? tr("此项目没有符合筛选条件的版本。")
                  : tr("已加载 %1 个版本").arg(releaseResults.size()));
        } else {
          status->setText(result.error().message);
        }
        setBusy(false);
      });
}

void ResourceDownloadPage::showVersion(int releaseIndex) {
  if (releaseIndex < 0 || releaseIndex >= releaseResults.size()) {
    installButton->setEnabled(false);
    return;
  }
  const auto &release = releaseResults.at(releaseIndex);
  const QSignalBlocker block(filePicker);
  const auto previousFile = filePicker->currentText();
  filePicker->clear();
  if (kind() != ResourceKind::Mod) {
    for (int i = 0; i < release.files.size(); ++i) {
      const auto &file = release.files.at(i);
      if (!file.fileName.endsWith(".zip", Qt::CaseInsensitive) ||
          file.urls.isEmpty() || file.hashes.isEmpty() || file.size <= 0)
        continue;
      filePicker->addItem(file.fileName, i);
      if (file.primary)
        filePicker->setCurrentIndex(filePicker->count() - 1);
    }
    if (filePicker->findText(previousFile) >= 0)
      filePicker->setCurrentText(previousFile);
  }
  installButton->setEnabled(canInstall());

  QStringList lines;
  const int project = projects->currentRow();
  if (project >= 0 && project < projectResults.size() &&
      projectResults.at(project).projectUrl.isValid())
    lines << projectResults.at(project).projectUrl.toString();
  if (kind() != ResourceKind::Mod && !filePicker->count())
    lines << tr("此发布没有可自动安装并校验的 ZIP 文件。");
  lines << tr("Minecraft：%1").arg(release.minecraftVersions.join(", "))
        << tr("发布渠道：%1").arg(releaseChannel(release.channel))
        << tr("发布 ID：%1").arg(release.releaseId) << QString{} << tr("文件");
  for (int i = 0; i < release.files.size(); ++i) {
    if (kind() != ResourceKind::Mod && filePicker->count() &&
        i != filePicker->currentData().toInt())
      continue;
    const auto &file = release.files.at(i);
    lines << (file.primary ? tr("%1（主文件）").arg(file.fileName)
                           : file.fileName);
    for (const auto &url : file.urls)
      lines << url.toString(QUrl::RemoveQuery | QUrl::RemoveFragment |
                            QUrl::RemoveUserInfo);
    if (file.urls.isEmpty())
      lines << tr("未提供可分发且可校验的客户端下载地址。请查看官方项目页。");
    if (file.hashes.contains("sha1"))
      lines << QStringLiteral("SHA-1: ") + file.hashes.value("sha1");
    if (file.hashes.contains("sha512"))
      lines << QStringLiteral("SHA-512: ") + file.hashes.value("sha512");
  }

  lines << QString{} << tr("直接依赖");
  if (!release.dependencies)
    lines << tr("来源未提供依赖信息。");
  else if (release.dependencies->isEmpty())
    lines << tr("无");
  else {
    for (const auto &dep : *release.dependencies) {
      QString depKind;
      switch (dep.kind) {
      case ModDependency::Kind::Required:
        depKind = tr("必需");
        break;
      case ModDependency::Kind::Optional:
        depKind = tr("可选");
        break;
      case ModDependency::Kind::Incompatible:
        depKind = tr("不兼容");
        break;
      case ModDependency::Kind::Embedded:
        depKind = tr("内嵌");
        break;
      case ModDependency::Kind::Unknown:
        depKind = tr("未知");
        break;
      }
      QString target = dep.fileName;
      if (dep.target) {
        target = dep.target->sourceId == "modrinth"
                     ? dependencyNames.value(dep.target->projectId,
                                             dep.target->projectId)
                     : dep.target->projectId;
        if (!dep.target->releaseId.isEmpty()) {
          if (!target.isEmpty())
            target += QStringLiteral(" / ");
          target += dep.target->releaseId;
        }
      }
      lines << tr("%1 · %2").arg(depKind,
                                 target.isEmpty() ? tr("未知目标") : target);
    }
  }
  details->setPlainText(lines.join('\n'));
  if (kind() == ResourceKind::Mod)
    requestDependencyNames(release);
}

void ResourceDownloadPage::requestDependencyNames(const ModRelease &release) {
  if (!release.dependencies ||
      sourcePicker->currentData().toString() != "modrinth")
    return;
  QStringList ids;
  for (const auto &dep : *release.dependencies) {
    if (dep.target && !dep.target->projectId.isEmpty() &&
        !requestedNames.contains(dep.target->projectId)) {
      ids.append(dep.target->projectId);
      requestedNames.insert(dep.target->projectId);
    }
  }
  if (ids.isEmpty())
    return;
  (void)modrinth.projectNames(ids).then(
      this,
      [this](std::expected<QHash<QString, QString>, ModSourceError> result) {
        if (result) {
          for (auto it = result->cbegin(); it != result->cend(); ++it)
            dependencyNames.insert(it.key(), it.value());
          showVersion(selectedReleaseIndex());
        }
      });
}

void ResourceDownloadPage::installSelected() {
  const auto project = projects->currentRow();
  const auto version = selectedReleaseIndex();
  if (project < 0 || version < 0 || !canInstall())
    return;
  if (kind() != ResourceKind::Mod) {
    installArchive();
    return;
  }
  const auto *target = selectedInstance();
  if (!target) {
    status->setText(tr("请先选择目标实例。"));
    return;
  }
  if (target->filter.loader.isEmpty()) {
    status->setText(tr("所选实例未配置模组加载器，无法安装模组。"));
    return;
  }
  const auto &release = releaseResults.at(version);
  if ((!target->filter.minecraftVersion.isEmpty() &&
       !release.minecraftVersions.contains(target->filter.minecraftVersion)) ||
      !release.loaders.contains(target->filter.loader)) {
    status->setText(tr("所选版本与当前实例不兼容。"));
    return;
  }
  auto reservation = InstanceModLock::acquire(target->gameDir);
  if (!reservation) {
    status->setText(reservation.error());
    return;
  }
  auto destination = *target;
  auto ref = projectResults.at(project).ref;
  ref.releaseId = release.releaseId;
  destination.root.modHashIndex.rebuild();
  destination.mods.rebuild();
  resolveForInstance(
      ref, destination.filter, QDir(destination.gameDir.filePath("mods")),
      destination.root.modLibrary(), destination.root.modHashIndex,
      destination.mods, std::move(*reservation));
}

void ResourceDownloadPage::resolveForInstance(
    const ModRef &ref, const ModFilter &filter, const QDir &target,
    ModLibrary library, ModHashIndex index, InstanceModIndex instanceMods,
    InstanceModLock::Ptr reservation, ModInstallChoices choices) {
  setBusy(true);
  status->setText(tr("正在解算模组依赖…"));
  (void)QtConcurrent::run([ref, filter, target, index, instanceMods, choices] {
    if (const auto error = instanceMods.error(); !error.isEmpty()) {
      ModInstallPlan plan;
      plan.unresolved.append(error);
      return plan;
    }
    std::unique_ptr<ModSource> workerSource;
    if (ref.sourceId == "curseforge")
      workerSource = std::make_unique<CurseForgeSource>();
    else
      workerSource = std::make_unique<ModrinthSource>();
    const auto lookup = [&workerSource](ModInfoQuery query) {
      using Result = std::expected<ModInfo, ModSourceError>;
      QFutureWatcher<Result> watcher;
      QEventLoop loop;
      QObject::connect(&watcher, &QFutureWatcher<Result>::finished, &loop,
                       &QEventLoop::quit);
      watcher.setFuture(workerSource->getModInfo(std::move(query)));
      if (!watcher.isFinished())
        loop.exec();
      return watcher.result();
    };
    return resolveMods(ref, filter, target, index, choices.optional, lookup,
                       instanceMods, choices.versions);
  })
      .then(this, [this, ref, filter, target, library, index, instanceMods,
                   choices, reservation](ModInstallPlan plan) {
        if (!plan.unresolved.isEmpty()) {
          status->setText(tr("模组依赖未解，安装未开始。"));
          showDetailsMessage(plan.unresolved.join('\n'));
          setBusy(false);
          return;
        }
        if (plan.files.isEmpty() && plan.optionalProjects.isEmpty()) {
          QStringList notes;
          for (const auto &entry : plan.skipped) {
            notes.append(tr("%1 · %2（已有版本：%3 · %4）")
                             .arg(entry.title, entry.reason,
                                  entry.existingVersion,
                                  entry.existingFileName));
          }
          status->setText(tr("实例中已存在兼容模组，无需下载。"));
          if (!notes.isEmpty())
            showDetailsMessage(notes.join('\n'));
          setBusy(false);
          return;
        }
        const bool changesDisabled =
            std::ranges::any_of(plan.files, [](const auto &entry) {
              return entry.enable || !entry.disabledAlternative.isEmpty();
            });
        const bool needsDialog =
            changesDisabled || !choices.optional.isEmpty() ||
            !choices.versions.isEmpty() ||
            (confirmModDependencies->isChecked() &&
             (plan.files.size() > 1 || !plan.optionalProjects.isEmpty() ||
              !plan.removals.isEmpty() || !plan.skipped.isEmpty()));
        if (!needsDialog)
          return installPlan(library, target, std::move(plan), instanceMods,
                             reservation);

        status->setText(tr("请确认模组依赖与文件变更。"));
        auto *dialog = new ModDependencyView(plan, choices,
                                             ref.sourceId == "modrinth"
                                                 ? dependencyNames
                                                 : QHash<QString, QString>{},
                                             iconCache, this);
        for (const auto &file : std::as_const(plan.files))
          requestProjectIcon(
              plan.options.value(modProjectKey(file.ref)).project.iconUrl);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        connect(
            dialog, &QDialog::finished, this,
            [this, dialog, ref, filter, target, library, index, instanceMods,
             choices, reservation, plan = std::move(plan)](int result) mutable {
              if (result != QDialog::Accepted) {
                status->setText(tr("已取消模组安装。"));
                return setBusy(false);
              }
              const auto picked = dialog->selections();
              if (picked != choices)
                return resolveForInstance(ref, filter, target, library, index,
                                          instanceMods, reservation, picked);
              installPlan(library, target, std::move(plan), instanceMods,
                          reservation);
            });
        dialog->open();
      });
}

void ResourceDownloadPage::installPlan(ModLibrary library, QDir target,
                                       ModInstallPlan plan,
                                       InstanceModIndex instanceMods,
                                       InstanceModLock::Ptr reservation) {
  if (plan.files.isEmpty()) {
    status->setText(tr("没有需要安装的文件。"));
    return setBusy(false);
  }
  // 替换已装模组时也遵守“更新前”策略。相同内容由快照服务复用。
  const bool updating = !plan.removals.isEmpty() ||
                        std::ranges::any_of(plan.files, [](const auto &item) {
                          return !item.existingFileName.isEmpty();
                        });
  status->setText(tr("正在检查安装前的保护策略…"));
  (void)QtConcurrent::run([guards = protection,
                           game = QFileInfo(target.path()).dir(), reservation,
                           updating]() -> std::expected<void, QString> {
    if (guards.install) {
      if (auto saved = guards.install(game, reservation, {}); !saved)
        return saved;
    }
    if (updating && guards.update)
      return guards.update(game, reservation, {});
    return {};
  })
      .then(this, [this, library, target, instanceMods, reservation,
                   plan = std::move(plan)](
                      std::expected<void, QString> saved) mutable {
        if (!saved) {
          status->setText(tr("未开始安装。%1").arg(saved.error()));
          return setBusy(false);
        }
        runInstall(library, target, std::move(plan.files),
                   std::move(plan.removals), instanceMods,
                   std::move(plan.skipped), reservation);
      });
}

void ResourceDownloadPage::runInstall(ModLibrary library, QDir target,
                                      QList<PlannedMod> files,
                                      QList<ModRemoval> removals,
                                      InstanceModIndex instanceMods,
                                      QList<SkippedMod> preSkipped,
                                      InstanceModLock::Ptr reservation) {
  const auto gameDir = QFileInfo(target.absolutePath()).absolutePath();
  status->setText(tr("正在安装 %1 个模组…").arg(files.size()));
  const QPointer<ResourceDownloadPage> page(this);
  installMods(
      downloads, std::move(library), std::move(target), std::move(files),
      std::move(removals), std::move(instanceMods), taskAdded,
      [page, gameDir,
       preSkipped = std::move(preSkipped)](ModInstallOutcome outcome) {
        if (!page)
          return;
        const qsizetype totalSkipped =
            preSkipped.size() + outcome.skippedCount;
        if (outcome.error.isEmpty()) {
          QString summary =
              tr("模组安装完成：安装 %1 个").arg(outcome.installedCount);
          if (outcome.enabledCount > 0)
            summary += tr("，启用 %1 个").arg(outcome.enabledCount);
          if (outcome.removedCount > 0)
            summary += tr("，移除旧版 %1 个").arg(outcome.removedCount);
          if (totalSkipped > 0)
            summary += tr("，跳过 %1 个").arg(totalSkipped);
          page->status->setText(tr("%1。").arg(summary));
        } else {
          page->status->setText(
              tr("安装停止，已安装 %1 个文件。").arg(outcome.installedCount));
        }

        QStringList notes;
        if (!outcome.error.isEmpty())
          notes.append(outcome.error);
        for (const auto &removed : outcome.removedFiles)
          notes.append(tr("已移除旧版 · %1").arg(removed));
        for (const auto &entry : preSkipped) {
          notes.append(tr("已跳过 · %1（%2，已有版本：%3 · %4）")
                           .arg(entry.title, entry.reason,
                                entry.existingVersion, entry.existingFileName));
        }
        for (const auto &note : outcome.skippedNotes)
          notes.append(tr("已跳过 · %1").arg(note));
        if (!notes.isEmpty())
          page->showDetailsMessage(notes.join('\n'));
        page->setBusy(false);
        emit page->modsChanged(gameDir);
      },
      std::move(reservation));
}
