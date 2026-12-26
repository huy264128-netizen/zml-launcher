#include "Gui/ModDependencyView.hpp"
#include "LauncherSpacing_p.hpp"
#include <QCheckBox>
#include <QComboBox>
#include <QFont>
#include <QFrame>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QSizePolicy>
#include <QStyle>
#include <QTextDocument>
#include <QVBoxLayout>
#include <algorithm>
#include <utility>

namespace {
constexpr int logoSize = 44;
constexpr int versionWidth = 166;
constexpr int downloadWidth = 32;
constexpr int columnSpacing = 16;
constexpr int rowMargin = 18;

QColor blend(const QColor &base, const QColor &tint, qreal amount) {
  const auto mix = [amount](qreal a, qreal b) { return a + (b - a) * amount; };
  return QColor::fromRgbF(mix(base.redF(), tint.redF()),
                          mix(base.greenF(), tint.greenF()),
                          mix(base.blueF(), tint.blueF()));
}

QString viewStyle(const QPalette &palette) {
  const auto window = palette.color(QPalette::Window);
  const auto text = palette.color(QPalette::WindowText);
  const auto accent = palette.color(QPalette::Highlight);
  return QStringLiteral(R"(
    QFrame#dependencyCard {
      background: %1;
      border: 1px solid %2;
      border-radius: 12px;
    }
    QFrame#dependencyCard[selected="true"] {
      background: %3;
      border-color: %4;
    }
    QFrame#dependencyCard:hover { border-color: %5; }
    QPushButton#dependencyConfirm:enabled {
      background: %6;
      color: %7;
      border: 1px solid %6;
      padding: 8px 18px;
    }
    QPushButton#dependencyConfirm:hover { background: %8; }
    QPushButton#dependencyConfirm:pressed { background: %4; color: %7; }
  )")
      .arg(blend(window, text, 0.042).name(), blend(window, text, 0.12).name(),
           blend(window, accent, 0.11).name(),
           blend(window, accent, 0.46).name(),
           blend(window, accent, 0.64).name(), accent.name(),
           palette.color(QPalette::HighlightedText).name(),
           blend(accent, text, 0.13).name());
}

QPixmap placeholder(const QString &name, const QPalette &palette,
                    qreal pixelRatio) {
  QPixmap image(qRound(logoSize * pixelRatio), qRound(logoSize * pixelRatio));
  image.setDevicePixelRatio(pixelRatio);
  image.fill(Qt::transparent);
  QPainter painter(&image);
  painter.setRenderHint(QPainter::Antialiasing);
  const auto hue = int(qHash(name, 0) % 360);
  const bool dark = palette.color(QPalette::Base).lightness() < 128;
  painter.setPen(Qt::NoPen);
  painter.setBrush(QColor::fromHsl(hue, 108, dark ? 66 : 224));
  painter.drawRoundedRect(QRectF(0, 0, logoSize, logoSize), 11, 11);
  painter.setPen(QColor::fromHsl(hue, dark ? 137 : 144, dark ? 215 : 69));
  auto font = painter.font();
  font.setBold(true);
  font.setPixelSize(21);
  painter.setFont(font);
  painter.drawText(QRect(0, 0, logoSize, logoSize), Qt::AlignCenter,
                   name.left(1).toUpper());
  return image;
}

QLabel *textLabel(const QString &text, QWidget *parent) {
  auto *label = new QLabel(text, parent);
  label->setTextFormat(Qt::PlainText);
  return label;
}

void emphasize(QLabel *label) {
  auto font = label->font();
  font.setBold(true);
  label->setFont(font);
}
} // namespace

ModDependencyView::ModDependencyView(const ModInstallPlan &plan,
                                     ModInstallChoices choices,
                                     const QHash<QString, QString> &names,
                                     const QHash<QString, QPixmap> &icons,
                                     QWidget *parent)
    : QDialog(parent), initial(std::move(choices)) {
  setWindowTitle(tr("确认要安装的模组和前置"));
  setObjectName("modDependencyView");
  setStyleSheet(viewStyle(palette()));
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(LauncherSpacing::dialog);
  layout->setSpacing(15);

  auto *title = textLabel(tr("选择要安装的模组和前置"), this);
  auto titleFont = title->font();
  titleFont.setBold(true);
  titleFont.setPointSizeF(titleFont.pointSizeF() + 5);
  title->setFont(titleFont);
  layout->addWidget(title);

  auto *scroll = new QScrollArea(this);
  scroll->setObjectName("modDependencyList");
  scroll->setWidgetResizable(true);
  scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  scroll->setFrameShape(QFrame::NoFrame);
  scroll->setBackgroundRole(QPalette::Window);
  scroll->viewport()->setBackgroundRole(QPalette::Window);

  auto *list = new QWidget(scroll);
  list->setBackgroundRole(QPalette::Window);
  list->setAutoFillBackground(true);
  auto *stack = new QVBoxLayout(list);
  stack->setContentsMargins(1, 1, 8, 1);
  stack->setSpacing(8);

  const auto addCard = [&](const QString &key, const QString &title,
                           const QString &description,
                           const ModProjectOptions &options,
                           const QString &releaseId, bool checked) {
    auto *row = new QFrame(list);
    row->setObjectName("dependencyCard");
    row->setMinimumHeight(78);
    auto *line = new QHBoxLayout(row);
    line->setContentsMargins(rowMargin, 13, rowMargin, 13);
    line->setSpacing(columnSpacing);

    auto *logo = new QLabel(row);
    logo->setFixedSize(logoSize, logoSize);
    logo->setAlignment(Qt::AlignCenter);
    const auto iconKey = options.project.iconUrl.toString();
    if (!iconKey.isEmpty())
      logos.insert(iconKey, logo);
    const auto pixmap = icons.value(iconKey);
    logo->setPixmap(
        pixmap.isNull()
            ? placeholder(title, palette(), devicePixelRatioF())
            : QIcon(pixmap).pixmap({logoSize, logoSize}, devicePixelRatioF()));
    line->addWidget(logo);

    auto *info = new QVBoxLayout;
    info->setSpacing(3);
    auto *name = textLabel(title, row);
    name->setWordWrap(true);
    name->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    name->setToolTip(Qt::convertFromPlainText(options.project.summary));
    emphasize(name);
    auto *summary = textLabel(description, row);
    summary->setWordWrap(true);
    summary->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    summary->setTextInteractionFlags(Qt::TextSelectableByMouse);
    info->addWidget(name);
    info->addWidget(summary);
    line->addLayout(info, 1);

    auto *version = new QComboBox(row);
    version->setObjectName("dependencyVersion");
    version->setAccessibleName(tr("%1 的版本").arg(title));
    version->setFixedWidth(versionWidth);
    version->setSizeAdjustPolicy(
        QComboBox::AdjustToMinimumContentsLengthWithIcon);
    for (const auto &choice : options.versions) {
      version->addItem(choice.label.isEmpty() ? choice.id : choice.label,
                       choice.id);
      version->setItemData(version->count() - 1, choice.id, Qt::ToolTipRole);
    }
    version->setCurrentIndex(std::max(0, version->findData(releaseId)));
    version->setEnabled(options.versions.size() > 1 && checked);
    const auto updateVersion = [version, summary, description, releaseId] {
      version->setToolTip(Qt::convertFromPlainText(version->currentText()));
      summary->setText(version->currentData().toString() == releaseId
                           ? description
                           : tr("版本已更改。点击「重新检查依赖」查看哪些文件会变动。"));
    };
    connect(version, &QComboBox::currentIndexChanged, version, updateVersion);
    updateVersion();
    line->addWidget(version);

    auto *downloadCell = new QWidget(row);
    downloadCell->setFixedWidth(downloadWidth);
    auto *cellLayout = new QHBoxLayout(downloadCell);
    cellLayout->setContentsMargins(0, 0, 0, 0);
    auto *download = new QCheckBox(downloadCell);
    download->setObjectName("dependencyDownload");
    download->setAccessibleName(tr("选择 %1").arg(title));
    download->setChecked(checked);
    download->setEnabled(!options.required);
    download->setToolTip(options.required ? tr("必须安装此项，无法取消选择")
                                          : tr("可选依赖"));
    connect(download, &QCheckBox::toggled, version, [version](bool selected) {
      version->setEnabled(selected && version->count() > 1);
    });
    cellLayout->addWidget(download, 0, Qt::AlignCenter);
    line->addWidget(downloadCell);

    row->setProperty("selected", download->isChecked());
    connect(download, &QCheckBox::toggled, row, [row](bool selected) {
      row->setProperty("selected", selected);
      row->style()->unpolish(row);
      row->style()->polish(row);
      row->update();
    });
    stack->addWidget(row);
    rows.append({key, options.optionalKeys, releaseId, version, download});
  };

  // 文件按安装顺序保存。界面先显示用户选择的主模组。
  for (auto it = plan.files.crbegin(); it != plan.files.crend(); ++it) {
    const auto &entry = *it;
    const auto key = modProjectKey(entry.ref);
    auto options = plan.options.value(key);
    if (options.versions.isEmpty())
      options.versions.append({entry.ref.releaseId, entry.version});
    QStringList detail{entry.isRoot       ? tr("主模组")
                       : options.required ? tr("必需前置")
                                          : tr("可选依赖")};
    if (entry.enable)
      detail << tr("启用已有文件，无需下载") << entry.enable->fileName;
    else
      detail << tr("安装") << entry.file.fileName;
    if (!entry.existingVersion.isEmpty())
      detail << tr("已有版本 %1").arg(entry.existingVersion);
    if (!entry.disabledAlternative.isEmpty())
      detail << tr("保留已禁用文件 %1").arg(entry.disabledAlternative);
    addCard(key, entry.title.isEmpty() ? entry.ref.projectId : entry.title,
            detail.join(" · "), options, entry.ref.releaseId, true);
  }
  auto keys = plan.optionalProjects.keys();
  keys.sort();
  for (const auto &key : keys) {
    const auto id = plan.optionalProjects.value(key);
    ModProjectOptions options;
    options.optionalKeys.insert(key);
    options.versions.append({{}, tr("自动匹配")});
    addCard(key, names.value(id, id), tr("可选依赖 · 勾选后重新检查，自动匹配版本和必需前置"),
            options, {}, false);
  }

  const auto addNote = [stack, list](const QString &text) {
    auto *note = textLabel(text, list);
    note->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    note->setWordWrap(true);
    note->setTextInteractionFlags(Qt::TextSelectableByMouse);
    stack->addWidget(note);
  };
  for (const auto &item : plan.removals)
    addNote(tr("将移除旧版本 · %1 · %2 · %3")
                .arg(item.fileName, item.version, item.reason));
  for (const auto &item : plan.skipped)
    addNote(tr("已跳过 · %1 · %2（已有版本 %3 · %4）")
                .arg(item.title, item.reason, item.existingVersion,
                     item.existingFileName));
  stack->addStretch();
  scroll->setWidget(list);
  layout->addWidget(scroll, 1);

  auto *footer = new QHBoxLayout;
  auto *count = textLabel({}, this);
  count->setObjectName("dependencySelectionCount");
  footer->addWidget(count, 1);
  auto *cancel = new QPushButton(tr("取消"), this);
  cancel->setObjectName("dependencyCancel");
  cancel->setDefault(true);
  connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
  footer->addWidget(cancel);
  auto *confirm = new QPushButton(this);
  confirm->setObjectName("dependencyConfirm");
  confirm->setAutoDefault(false);
  footer->addWidget(confirm);
  layout->addLayout(footer);

  const auto update = [this, count, confirm] {
    const auto selected = std::ranges::count_if(
        rows, [](const auto &row) { return row.download->isChecked(); });
    count->setText(tr("已选 %1 项，共 %2 项").arg(selected).arg(rows.size()));
    confirm->setText(selections() == initial ? tr("确认安装")
                                             : tr("重新检查依赖"));
    confirm->setEnabled(selected > 0);
  };
  for (const auto &row : std::as_const(rows)) {
    connect(row.download, &QCheckBox::toggled, this, update);
    connect(row.version, &QComboBox::currentIndexChanged, this, update);
  }
  connect(confirm, &QPushButton::clicked, this, &QDialog::accept);
  update();
  const auto available = screen()->availableGeometry().size();
  const int width = std::min(760, available.width());
  const auto margins = layout->contentsMargins();
  const int contentHeight = stack->heightForWidth(width - margins.left() - margins.right());
  resize(QSize(width, std::clamp(140 + contentHeight, 320, 540))
             .boundedTo(available));
}

ModInstallChoices ModDependencyView::selections() const {
  auto picked = initial;
  for (const auto &row : rows) {
    if (!row.download->isChecked()) {
      picked.optional.subtract(row.optionalKeys);
      picked.versions.remove(row.key);
      continue;
    }
    picked.optional.unite(row.optionalKeys);
    const auto version = row.version->currentData().toString();
    if (version != row.defaultVersion)
      picked.versions.insert(row.key, version);
  }
  return picked;
}

void ModDependencyView::applyIcon(const QUrl &url, const QPixmap &pixmap) {
  for (auto *logo : logos.values(url.toString()))
    logo->setPixmap(
        QIcon(pixmap).pixmap({logoSize, logoSize}, devicePixelRatioF()));
}
