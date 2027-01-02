#include "Gui/AssistantTranscript.hpp"
#include "Gui/Clipboard.hpp"
#include <QAbstractTextDocumentLayout>
#include <QEvent>
#include <QFontDatabase>
#include <QImage>
#include <QLabel>
#include <QMimeData>
#include <QScrollBar>
#include <QSet>
#include <QTextBlock>
#include <QTextDocumentFragment>
#include <QTextEdit>
#include <QTextTable>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

namespace {
// 即使解析器在布局前请求了资源，也不走父控件、默认 provider 或文件加载。
class LocalDocument final : public QTextDocument {
public:
  using QTextDocument::QTextDocument;

protected:
  QVariant loadResource(int, const QUrl &) override {
    QImage blank(1, 1, QImage::Format_ARGB32);
    blank.fill(Qt::transparent);
    return blank;
  }
};

class MessageBody final : public QTextEdit {
public:
  explicit MessageBody(QWidget *parent) : QTextEdit(parent) {
    setObjectName("assistantMessageBody");
    setDocument(new LocalDocument(this));
    document()->setDocumentMargin(0);
    setReadOnly(true);
    setAcceptDrops(false);
    setAcceptRichText(false);
    setUndoRedoEnabled(false);
    setTextInteractionFlags(Qt::TextSelectableByMouse |
                            Qt::TextSelectableByKeyboard);
    setFrameShape(QFrame::NoFrame);
    viewport()->setAutoFillBackground(false);
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    connect(document()->documentLayout(),
            &QAbstractTextDocumentLayout::documentSizeChanged, this,
            [this](const QSizeF &size) { fit(size); });
    connect(horizontalScrollBar(), &QScrollBar::rangeChanged, this,
            [this] { fit(document()->size()); });
  }

  void display(const QString &text, bool markdown, qsizetype rendered) {
    auto *doc = document();
    const auto selection = textCursor();
    const int anchor = selection.anchor(), end = selection.position();
    const int left = horizontalScrollBar()->value();
    doc->setLayoutEnabled(false);
    // 超限降级后只追加新到的纯文本。跨包的 CRLF 需要按完整原文重新分行。
    const bool appendPlain =
        !formatted && rendered > 0 && text.at(rendered - 1) != '\r';
    formatted = false;
#if QT_CONFIG(textmarkdownreader)
    // 限制复杂表格的解析开销。超限仍可完整阅读、选择和复制原文。
    if (markdown && text.size() <= 65536 && text.count('|') <= 1024) {
      doc->setMarkdown(text, {QTextDocument::MarkdownDialectGitHub,
                              QTextDocument::MarkdownNoHTML});
      sanitize();
      formatted = true;
    }
#else
    Q_UNUSED(markdown)
#endif
    if (!formatted) {
      if (appendPlain) {
        QTextCursor cursor(doc);
        cursor.movePosition(QTextCursor::End);
        cursor.insertText(text.sliced(rendered));
      } else {
        doc->setPlainText(text);
      }
    }
    doc->setLayoutEnabled(true);
    fit(doc->size());
    if (anchor != end) {
      QTextCursor cursor(doc);
      cursor.setPosition(qMin(anchor, doc->characterCount() - 1));
      cursor.setPosition(qMin(end, doc->characterCount() - 1),
                         QTextCursor::KeepAnchor);
      setTextCursor(cursor);
    }
    horizontalScrollBar()->setValue(left);
  }

protected:
  void changeEvent(QEvent *event) override {
    QTextEdit::changeEvent(event);
    if (formatted && event->type() == QEvent::PaletteChange) {
      document()->setLayoutEnabled(false);
      sanitize();
      document()->setLayoutEnabled(true);
    }
  }

  QMimeData *createMimeDataFromSelection() const override {
    auto *data = new QMimeData;
    data->setText(textCursor().selection().toPlainText());
    return data;
  }

private:
  bool formatted = false;

  void fit(const QSizeF &size) {
    const int extra = horizontalScrollBar()->maximum() > 0
                          ? horizontalScrollBar()->sizeHint().height()
                          : 0;
    const int desired = qCeil(size.height()) + extra;
    if (minimumHeight() != desired || maximumHeight() != desired)
      setFixedHeight(desired);
  }

  void sanitize() {
    auto *doc = document();
    QList<QTextFragment> changes;
    QSet<QTextTable *> tables;
    for (auto block = doc->begin(); block.isValid(); block = block.next()) {
      QTextCursor cursor(block);
      if (auto *table = cursor.currentTable())
        tables.insert(table);
      auto format = block.blockFormat();
      if (format.hasProperty(QTextFormat::BlockCodeFence) ||
          format.hasProperty(QTextFormat::BlockCodeLanguage)) {
        auto codeFill = palette().alternateBase().color();
        codeFill.setAlpha(156);
        format.setBackground(codeFill);
        format.setLeftMargin(8);
        format.setRightMargin(8);
        cursor.setBlockFormat(format);
        cursor.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
        QTextCharFormat mono;
        mono.setFontFamilies(
            {QFontDatabase::systemFont(QFontDatabase::FixedFont).family()});
        cursor.mergeCharFormat(mono);
      }
      for (auto it = block.begin(); !it.atEnd(); ++it) {
        const auto fragment = it.fragment();
        const auto style = fragment.charFormat();
        if (style.isImageFormat() || style.isAnchor() ||
            !style.anchorHref().isEmpty() || !style.toolTip().isEmpty())
          changes.append(fragment);
      }
    }
    for (auto *table : tables) {
      auto format = table->format();
      format.setCellPadding(7);
      format.setCellSpacing(0);
      format.setBorderCollapse(true);
      format.setBorder(1);
      format.setBorderBrush(palette().brush(QPalette::Mid));
      format.setBorderStyle(QTextFrameFormat::BorderStyle_Solid);
      table->setFormat(format);
    }
    // 逆序替换对象，避免图片替代文字改变后续位置。链接只留下可选中的文字。
    for (auto it = changes.crbegin(); it != changes.crend(); ++it) {
      QTextCursor cursor(doc);
      cursor.setPosition(it->position());
      cursor.setPosition(it->position() + it->length(),
                         QTextCursor::KeepAnchor);
      auto style = it->charFormat();
      if (style.isImageFormat()) {
        auto alt = style.stringProperty(QTextFormat::ImageAltText);
        cursor.insertText(alt.isEmpty() ? AssistantTranscript::tr("[图片]")
                                        : QStringLiteral("[%1]").arg(alt),
                          QTextCharFormat{});
      } else {
        style.clearProperty(QTextFormat::IsAnchor);
        style.clearProperty(QTextFormat::AnchorHref);
        style.clearProperty(QTextFormat::AnchorName);
        style.clearProperty(QTextFormat::TextToolTip);
        style.clearForeground();
        style.setFontUnderline(false);
        cursor.setCharFormat(style);
      }
    }
  }
};
} // namespace

class AssistantTranscript::Message final : public QFrame {
public:
  Message(Speaker speaker, Format format, QWidget *parent)
      : QFrame(parent),
        markdown(speaker == Speaker::Assistant && format == Format::Automatic),
        body(new MessageBody(this)) {
    setObjectName(speaker == Speaker::User        ? "chatUserMessage"
                  : speaker == Speaker::Assistant ? "chatAssistantMessage"
                                                  : "chatNoticeMessage");
    auto *box = new QVBoxLayout(this);
    box->setContentsMargins(18, 10, 18, 15);
    box->setSpacing(5);
    auto *row = new QHBoxLayout;
    const auto name = speaker == Speaker::User ? AssistantTranscript::tr("你")
                      : speaker == Speaker::Assistant
                          ? AssistantTranscript::tr("助手")
                          : AssistantTranscript::tr("提示");
    auto *role = new QLabel(name, this);
    role->setObjectName("chatSpeaker");
    role->setTextFormat(Qt::PlainText);
    auto bold = role->font();
    bold.setWeight(QFont::DemiBold);
    role->setFont(bold);
    row->addWidget(role, 1);
    auto *copy = new QToolButton(this);
    copy->setObjectName("copyChatMessage");
    copy->setText(AssistantTranscript::tr("复制"));
    copy->setToolTip(markdown ? AssistantTranscript::tr("复制 Markdown 原文")
                              : AssistantTranscript::tr("复制消息"));
    copy->setAccessibleName(AssistantTranscript::tr("复制%1的消息").arg(name));
    connect(copy, &QToolButton::clicked, this, [this, copy] {
      zml::copyTextToClipboard(source);
      copy->setText(AssistantTranscript::tr("已复制"));
      QTimer::singleShot(1200, copy, [copy] {
        copy->setText(AssistantTranscript::tr("复制"));
      });
    });
    row->addWidget(copy);
    box->addLayout(row);
    body->setAccessibleName(name);
    box->addWidget(body);
  }

  void render() {
    if (rendered == source.size())
      return;
    body->display(source, markdown, rendered);
    rendered = source.size();
  }
  qsizetype rendered = 0;
  bool markdown;
  MessageBody *body;
  QString source;
};

AssistantTranscript::AssistantTranscript(QWidget *parent)
    : QScrollArea(parent), refresh(new QTimer(this)),
      jump(new QToolButton(viewport())) {
  setObjectName("chatMessages");
  setAccessibleName(tr("对话消息和工具记录"));
  setFrameShape(QFrame::NoFrame);
  setWidgetResizable(true);
  setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  auto *content = new QWidget;
  column = new QVBoxLayout(content);
  column->setContentsMargins(4, 6, 8, 6);
  column->setSpacing(10);
  column->setAlignment(Qt::AlignTop);
  column->setSizeConstraint(QLayout::SetMinAndMaxSize);
  setWidget(content);
  content->setAutoFillBackground(false);
  viewport()->setAutoFillBackground(false);
  jump->setObjectName("chatJumpToLatest");
  jump->setAccessibleName(tr("回到最新消息"));
  jump->setToolTip(jump->accessibleName());
  jump->setArrowType(Qt::DownArrow);
  jump->setFixedSize(36, 36);
  jump->hide();
  connect(jump, &QToolButton::clicked, this,
          &AssistantTranscript::scrollToLatest);
  auto *bar = verticalScrollBar();
  connect(bar, &QScrollBar::valueChanged, this, [this, bar](int value) {
    follow = value >= bar->maximum() - 4;
    updateJump();
  });
  connect(bar, &QScrollBar::rangeChanged, this, [this, bar](int, int maximum) {
    if (!maximum)
      follow = true;
    if (follow)
      bar->setValue(maximum);
    updateJump();
  });
  // 合并短时间内连续到达的增量。已完成的消息不会重新解析。
  refresh->setInterval(40);
  refresh->setSingleShot(true);
  connect(refresh, &QTimer::timeout, this, &AssistantTranscript::flushStream);
}

void AssistantTranscript::clear() {
  refresh->stop();
  stream = nullptr;
  messages.clear();
  histories.clear();
  while (auto *item = column->takeAt(0)) {
    delete item->widget();
    delete item;
  }
  follow = true;
  jump->hide();
}

void AssistantTranscript::resizeEvent(QResizeEvent *event) {
  QScrollArea::resizeEvent(event);
  updateJump();
}

void AssistantTranscript::updateJump() {
  auto *bar = verticalScrollBar();
  jump->setVisible(!isEmpty() && bar->maximum() - bar->value() > 4 &&
                   viewport()->height() > 55);
  if (!jump->isHidden()) {
    jump->move(viewport()->width() - jump->width() - 12,
               viewport()->height() - jump->height() - 10);
    jump->raise();
  }
}

bool AssistantTranscript::isEmpty() const { return column->count() == 0; }

QString AssistantTranscript::toPlainText() const {
  QStringList rows;
  for (const auto *message : messages)
    rows << message->body->toPlainText();
  return rows.join("\n\n");
}

void AssistantTranscript::scrollToLatest() {
  follow = true;
  verticalScrollBar()->setValue(verticalScrollBar()->maximum());
  jump->hide();
}

AssistantTranscript::Message *AssistantTranscript::addMessage(Speaker speaker,
                                                              Format format) {
  if (!verticalScrollBar()->maximum())
    follow = true;
  auto *message = new Message(speaker, format, widget());
  messages.append(message);
  column->addWidget(message);
  return message;
}

void AssistantTranscript::appendMessage(Speaker speaker, const QString &text,
                                        Format format) {
  flushStream();
  stream = nullptr;
  if (!text.isEmpty()) {
    auto *message = addMessage(speaker, format);
    message->source = text;
    message->render();
  }
}

void AssistantTranscript::appendDelta(const QString &delta) {
  if (delta.isEmpty())
    return;
  if (!stream)
    stream = addMessage(Speaker::Assistant);
  stream->source += delta;
  if (!refresh->isActive())
    refresh->start();
}

void AssistantTranscript::flushStream() {
  if (refresh->isActive())
    refresh->stop();
  if (stream)
    stream->render();
}

void AssistantTranscript::finishMessage(const QString &text) {
  refresh->stop();
  if (!stream)
    return appendMessage(Speaker::Assistant, text);
  if (text.isEmpty()) {
    messages.removeLast();
    delete stream;
  } else {
    if (stream->source != text) {
      stream->source = text;
      stream->rendered = 0;
    }
    stream->render();
  }
  stream = nullptr;
}
