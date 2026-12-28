#include "Gui/AssistantCard.hpp"
#include "Gui/ThemeColors.hpp"
#include "Agent/InstanceTools.hpp"
#include <QAbstractTextDocumentLayout>
#include <QCheckBox>
#include <QComboBox>
#include <QFontDatabase>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QToolButton>
#include <QVBoxLayout>

namespace {
// 徽标按当前系统配色动态绘制，切换明暗主题和高分屏时保持清晰对比。
class CardBadge final : public QWidget {
public:
  explicit CardBadge(bool question, QWidget *parent)
      : QWidget(parent), question(question) {
    setFixedSize(28, 28);
  }

protected:
  void paintEvent(QPaintEvent *) override {
    const auto pal = palette();
    const auto base = pal.color(QPalette::Base);
    const auto ink = pal.color(QPalette::Text);
    const auto accent = pal.color(QPalette::Highlight);
    const bool dark = base.lightness() < ink.lightness();
    const auto surface = dark ? pal.color(QPalette::Window) : base;
    const auto mix = [](QColor a, QColor b, float r) {
      return QColor::fromRgbF(a.redF() + (b.redF() - a.redF()) * r,
                              a.greenF() + (b.greenF() - a.greenF()) * r,
                              a.blueF() + (b.blueF() - a.blueF()) * r);
    };
    const auto *theme = ThemeColors::current();
    const auto fill = theme ? theme->badge : mix(surface, accent, dark ? 0.24f : 0.12f);
    const auto stroke = theme ? theme->badgeText :
        mix(accent, dark ? QColor(Qt::white) : ink, dark ? 0.36f : 0.20f);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(fill);
    painter.drawRoundedRect(QRectF(0, 0, width(), height()), 8, 8);
    painter.setBrush(Qt::NoBrush);
    painter.setPen(
        QPen(stroke, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    if (question) {
      painter.drawEllipse(QRectF(6, 6, 16, 16));
      auto font = painter.font();
      font.setBold(true);
      font.setPixelSize(13);
      painter.setFont(font);
      painter.drawText(QRectF(0, 0, 28, 28), Qt::AlignCenter, "?");
    } else {
      painter.drawRoundedRect(QRectF(8, 6, 12, 16), 2, 2);
      painter.drawLine(11, 11, 17, 11);
      painter.drawPolyline(QPolygonF{{11, 16}, {13, 18}, {17, 14}});
    }
  }

private:
  bool question;
};
} // namespace

AssistantCard::AssistantCard(const Content &content, QWidget *parent)
    : QFrame(parent) {
  const bool question = content.choices.has_value();
  setObjectName(question ? "questionCard" : "approvalCard");
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Maximum);
  // 卡片、徽标与按钮样式由主窗口样式表（LauncherStyle_p.hpp）统一提供。
  auto *column = new QVBoxLayout(this);
  column->setContentsMargins(18, 15, 18, 15);
  column->setSpacing(8);
  auto *header = new QHBoxLayout;
  header->addWidget(new CardBadge(question, this));
  auto label = [this](const QString &name, const QString &text) {
    auto *view = new QLabel(this);
    view->setObjectName(name);
    view->setTextFormat(Qt::PlainText);
    view->setWordWrap(true);
    view->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    view->setText(text);
    return view;
  };
  auto *title = label("approvalTitle", content.title);
  header->addWidget(title, 1);
  auto *badge = label("approvalStats", {});
  badge->setWordWrap(false);
  badge->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
  badge->setText(
      badge->fontMetrics().elidedText(content.instance, Qt::ElideMiddle, 145));
  badge->setToolTip(Qt::convertFromPlainText(content.instance));
  badge->setAccessibleName(content.instance);
  header->addWidget(badge);
  auto *toggle = new QToolButton(this);
  toggle->setObjectName("toggleApprovalDetails");
  toggle->setFixedSize(32, 32);
  toggle->setCheckable(true);
  toggle->setCursor(Qt::PointingHandCursor);
  header->addWidget(toggle);
  column->addLayout(header);
  auto *body = new QWidget(this);
  auto *details = new QVBoxLayout(body);
  details->setContentsMargins(0, 0, 0, 0);
  details->setSpacing(6);
  column->addWidget(body);
  if (question) {
    auto *prompt = label("assistantQuestion", content.details);
    prompt->setTextInteractionFlags(Qt::TextSelectableByMouse);
    details->addWidget(prompt);
    if (content.choices->isEmpty()) {
      answer = new QLineEdit(body);
      answer->setPlaceholderText(tr("输入你的回答"));
      details->addWidget(answer);
    } else {
      auto *options = new QComboBox(body);
      options->setObjectName("assistantChoices");
      options->setSizeAdjustPolicy(
          QComboBox::AdjustToMinimumContentsLengthWithIcon);
      options->setEditable(true);
      options->setInsertPolicy(QComboBox::NoInsert);
      options->setCompleter(nullptr);
      options->addItems(*content.choices);
      options->setCurrentIndex(-1);
      answer = options->lineEdit();
      answer->setPlaceholderText(tr("选择一项，或直接输入你的回答"));
      details->addWidget(options);
    }
    answer->setObjectName("assistantAnswer");
    answer->setAccessibleName(tr("回答助手"));
    answer->setMaxLength(256);
  } else {
    // 同名实例须能在本机核对完整目录，路径不进入工具结果。
    auto *path =
        new QLineEdit(QDir::toNativeSeparators(content.directory), body);
    path->setObjectName("localInstancePath");
    path->setAccessibleName(tr("实例位置"));
    path->setReadOnly(true);
    path->setFocusPolicy(Qt::ClickFocus);
    path->setCursorPosition(path->text().size());
    details->addWidget(path);
    auto *preview = new QPlainTextEdit(body);
    preview->setObjectName("changePreview");
    preview->setAccessibleName(tr("操作详情"));
    preview->setReadOnly(true);
    preview->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    preview->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    preview->setMinimumHeight(56);
    preview->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    connect(preview->document()->documentLayout(),
            &QAbstractTextDocumentLayout::documentSizeChanged, preview,
            [preview] {
              const int lines = qBound(2, preview->document()->lineCount(), 10);
              // 等宽字体的中文回退字形通常高于拉丁字形。
              preview->setMaximumHeight(
                  lines * (preview->fontMetrics().lineSpacing() + 3) + 28);
            });
    preview->setPlainText(content.details);
    details->addWidget(preview);
  }

  if (!question && !content.remember.isEmpty()) {
    remember =
        new QCheckBox(QString(content.remember).replace('&', "&&"), this);
    remember->setObjectName("rememberApproval");
    remember->setToolTip(
        tr("批准本次请求后，同类操作在本次对话中不再询问。新建对话会重置此选择。"));
    column->addWidget(remember);
  }
  footer = new QBoxLayout(QBoxLayout::TopToBottom);
  footer->setSpacing(8);
  auto *hint = label("approvalHint", content.hint);
  if (remember)
    connect(remember, &QCheckBox::toggled, hint,
            [hint, normal = content.hint](bool checked) {
              hint->setText(checked
                                ? tr("批准后，助手可在本次对话中自动执行这类操作，无需再次确认。")
                                : normal);
            });
  footer->addWidget(hint, 1);
  auto *buttons = new QHBoxLayout;
  buttons->addStretch();
  auto *decline = new QPushButton(question ? tr("跳过") : tr("拒绝"), this);
  decline->setObjectName(question ? "skipQuestion" : "declineInstanceChange");
  auto *confirm =
      new QPushButton(QString(content.confirm).replace('&', "&&"), this);
  confirm->setObjectName(question ? "sendAnswer" : "applyInstanceChange");
  confirm->setProperty("primary", true);
  for (auto *button : {decline, confirm}) {
    button->setAutoDefault(false);
    button->setCursor(Qt::PointingHandCursor);
    buttons->addWidget(button);
  }
  footer->addLayout(buttons);
  column->addLayout(footer);
  connect(toggle, &QToolButton::toggled, this,
          [body, toggle, confirm, question](bool open) {
            body->setVisible(open);
            toggle->setArrowType(open ? Qt::UpArrow : Qt::DownArrow);
            toggle->setToolTip(open ? tr("收起详情") : tr("展开详情"));
            toggle->setAccessibleName(toggle->toolTip());
            if (question)
              confirm->setVisible(open);
          });
  toggle->setChecked(true);
  if (answer) {
    confirm->setEnabled(false);
    connect(answer, &QLineEdit::textChanged, this,
            [hint, normal = content.hint, confirm](const QString &value) {
              const auto text = value.trimmed();
              const bool safe = zml::agent::safeAssistantAnswer(text);
              confirm->setEnabled(safe);
              hint->setText(
                  safe || text.isEmpty()
                      ? normal
                      : tr("回答中不能包含敏感信息、链接或本机完整路径。请删除后再发送。"));
            });
  }
  connect(decline, &QPushButton::clicked, this, &AssistantCard::decline);
  connect(confirm, &QPushButton::clicked, this, [this] { respond(true); });
}

void AssistantCard::resizeEvent(QResizeEvent *event) {
  QFrame::resizeEvent(event);
  footer->setDirection(width() < 510 ? QBoxLayout::TopToBottom
                                     : QBoxLayout::LeftToRight);
}

void AssistantCard::dismiss() {
  pending = false;
  setEnabled(false);
  hide();
  deleteLater();
}

void AssistantCard::decline() { respond(false); }

void AssistantCard::respond(bool accepted) {
  if (!pending)
    return;
  const auto text = accepted && answer ? answer->text().trimmed() : QString{};
  if (accepted && answer && !zml::agent::safeAssistantAnswer(text))
    return;
  dismiss();
  emit answered(accepted, text, accepted && remember && remember->isChecked());
}
