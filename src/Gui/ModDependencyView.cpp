#include "Gui/ModDependencyView.hpp"
#include <QCheckBox>
#include <QComboBox>
#include <QFont>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QSizePolicy>
#include <QStyle>
#include <QVBoxLayout>
#include <utility>

namespace {
constexpr int logoSize = 44;
constexpr int versionWidth = 116;
constexpr int downloadWidth = 32;
constexpr int columnSpacing = 16;
constexpr int rowMargin = 15;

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
      border-radius: 8px;
      padding: 6px 14px;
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

ModDependencyView::ModDependencyView(const QList<ModDependencyRow> &mods,
                                     QWidget *parent)
    : QWidget(parent) {
  setObjectName("modDependencyView");
  setStyleSheet(viewStyle(palette()));
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(24, 21, 24, 18);
  layout->setSpacing(15);

  auto *title = textLabel(tr("下载模组依赖"), this);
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

  for (const auto &mod : mods) {
    auto *row = new QFrame(list);
    row->setObjectName("dependencyCard");
    row->setMinimumHeight(72);
    auto *line = new QHBoxLayout(row);
    line->setContentsMargins(rowMargin, 10, rowMargin, 10);
    line->setSpacing(columnSpacing);

    auto *logo = new QLabel(row);
    logo->setFixedSize(logoSize, logoSize);
    logo->setAlignment(Qt::AlignCenter);
    logo->setPixmap(
        mod.logo.isNull()
            ? placeholder(mod.name, palette(), devicePixelRatioF())
            : mod.logo.pixmap({logoSize, logoSize}, devicePixelRatioF()));
    line->addWidget(logo);

    auto *info = new QVBoxLayout;
    info->setSpacing(3);
    auto *name = textLabel(mod.name, row);
    name->setWordWrap(true);
    emphasize(name);
    auto *summary = textLabel(mod.summary, row);
    summary->setWordWrap(true);
    summary->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    summary->setForegroundRole(QPalette::PlaceholderText);
    info->addWidget(name);
    info->addWidget(summary);
    line->addLayout(info, 1);

    auto *version = new QComboBox(row);
    version->setObjectName("dependencyVersion");
    version->setAccessibleName(tr("%1 的版本").arg(mod.name));
    version->setFixedWidth(versionWidth);
    version->setSizeAdjustPolicy(
        QComboBox::AdjustToMinimumContentsLengthWithIcon);
    for (const auto &choice : mod.versions)
      version->addItem(choice.label, choice.id);
    const int preferred = version->findData(mod.defaultVersionId);
    if (preferred >= 0)
      version->setCurrentIndex(preferred);
    if (mod.versions.isEmpty())
      version->setPlaceholderText(tr("无可用版本"));
    version->setEnabled(mod.versions.size() > 1);
    line->addWidget(version);

    auto *downloadCell = new QWidget(row);
    downloadCell->setFixedWidth(downloadWidth);
    auto *cellLayout = new QHBoxLayout(downloadCell);
    cellLayout->setContentsMargins(0, 0, 0, 0);
    auto *download = new QCheckBox(downloadCell);
    download->setObjectName("dependencyDownload");
    download->setAccessibleName(tr("下载 %1").arg(mod.name));
    download->setChecked(!mod.versions.isEmpty() && mod.checked);
    download->setEnabled(!mod.versions.isEmpty());
    download->setToolTip(tr("下载 %1").arg(mod.name));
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
    rows.append({mod.id, version, download});
  }
  stack->addStretch();
  scroll->setWidget(list);
  layout->addWidget(scroll, 1);

  auto *footer = new QHBoxLayout;
  auto *count = textLabel({}, this);
  count->setObjectName("dependencySelectionCount");
  footer->addWidget(count, 1);
  auto *confirm = new QPushButton(tr("确认选择"), this);
  confirm->setObjectName("dependencyConfirm");
  footer->addWidget(confirm);
  layout->addLayout(footer);

  const auto update = [this, count] {
    count->setText(
        tr("已选 %1 项，共 %2 项").arg(selections().size()).arg(rows.size()));
  };
  for (const auto &row : std::as_const(rows)) {
    connect(row.download, &QCheckBox::toggled, this, update);
    connect(row.version, &QComboBox::currentIndexChanged, this, update);
  }
  connect(confirm, &QPushButton::clicked, this, [this, count] {
    count->setText(tr("已确认 %1 项下载").arg(selections().size()));
    emit selectionConfirmed();
  });
  update();
}

QList<ModDependencySelection> ModDependencyView::selections() const {
  QList<ModDependencySelection> selected;
  for (const auto &row : rows)
    if (row.download->isChecked() && row.version->currentIndex() >= 0)
      selected.append({row.modId, row.version->currentData().toString()});
  return selected;
}
