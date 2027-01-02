#include "LauncherSpacing_p.hpp"
#include "Gui/GameLogWidget.hpp"
#include "Gui/ThemeColors.hpp"

#include <QComboBox>
#include <QEvent>
#include <QFontDatabase>
#include <QFontMetricsF>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QShortcut>
#include <QTextBlock>
#include <QTextCursor>
#include <QVBoxLayout>
#include <algorithm>

namespace {
using Level = GameLogParser::Level;
using Line = GameLogParser::Line;
constexpr int maxBlocks = 10000;

QColor levelColor(Level level, bool dark) {
    if (const auto *theme = ThemeColors::current()) {
        switch (level) {
        case Level::Trace: return theme->logTrace;
        case Level::Debug: return theme->logDebug;
        case Level::Info:  return theme->logInfo;
        case Level::Warn:  return theme->logWarn;
        case Level::Error: return theme->logError;
        case Level::Fatal: return theme->logFatal;
        default: return {};
        }
    }
    switch (level) {
    case Level::Trace: return dark ? 0xa1afbf : 0x5e6b7d;
    case Level::Debug: return dark ? 0xbba5ff : 0x6642ad;
    case Level::Info:  return dark ? 0x79c7ff : 0x1164ad;
    case Level::Warn:  return dark ? 0xffc166 : 0x9b5500;
    case Level::Error: return dark ? 0xff8585 : 0xc12934;
    case Level::Fatal: return dark ? 0xff8eca : 0xa30961;
    default: return {};
    }
}

QColor ansiColor(int index, bool dark) {
    // 标准终端色在白底上过亮，按日志区的实际底色选用可读的色阶。
    static constexpr QRgb lightColors[] = {
        0x171b22, 0xa41928, 0x126331, 0x8b5606, 0x144f98, 0x87328e, 0x096677, 0x505c69,
        0x6a737e, 0xd12d3d, 0x138244, 0xa26800, 0x1f6fd5, 0xb13898, 0x007b89, 0x384456};
    static constexpr QRgb darkColors[] = {
        0x98a3b2, 0xf77676, 0x73ce8c, 0xeab857, 0x78aaf2, 0xcf8de3, 0x65c9d3, 0xd3dbe5,
        0xb0bac8, 0xff9a9a, 0x98eda4, 0xffdb73, 0x96c5ff, 0xf9a4ee, 0x8debf5, 0xffffff};
    if (index < 0 || index > 255) return {};
    if (index < 16) {
        if (const auto *theme = ThemeColors::current()) {
            static constexpr QColor ThemeColors::*ansi[] = {
                &ThemeColors::ansiBlack, &ThemeColors::ansiRed,
                &ThemeColors::ansiGreen, &ThemeColors::ansiYellow,
                &ThemeColors::ansiBlue, &ThemeColors::ansiMagenta,
                &ThemeColors::ansiCyan, &ThemeColors::ansiWhite,
                &ThemeColors::ansiBrightBlack, &ThemeColors::ansiBrightRed,
                &ThemeColors::ansiBrightGreen, &ThemeColors::ansiBrightYellow,
                &ThemeColors::ansiBrightBlue, &ThemeColors::ansiBrightMagenta,
                &ThemeColors::ansiBrightCyan, &ThemeColors::ansiBrightWhite,
            };
            return theme->*ansi[index];
        }
        return dark ? darkColors[index] : lightColors[index];
    }
    // 256 色扩展索引和真彩色是日志内容的一部分，保留游戏指定的 RGB。
    if (index >= 232) {
        const int gray = 8 + (index - 232) * 10;
        return QColor(gray, gray, gray);
    }
    index -= 16;
    const auto channel = [](int n) { return n == 0 ? 0 : 55 + n * 40; };
    return QColor(channel(index / 36), channel(index / 6 % 6), channel(index % 6));
}

void applyCode(QTextCharFormat &format, QStringView code, bool dark) {
    if (code.startsWith(u'§')) {
        const auto key = code.back().toLower();
        const auto index = QStringView(u"0123456789abcdef").indexOf(key);
        if (index >= 0) {
            static constexpr int colors[] = {0, 4, 2, 6, 1, 5, 3, 7, 8, 12, 10, 14, 9, 13, 11, 15};
            format = {};
            format.setForeground(ansiColor(colors[index], dark));
        } else if (key == u'r') format = {};
        else if (key == u'l') format.setFontWeight(QFont::Bold);
        else if (key == u'o') format.setFontItalic(true);
        else if (key == u'n') format.setFontUnderline(true);
        else if (key == u'm') format.setFontStrikeOut(true);
        return;
    }

    const auto args = code.sliced(2, code.size() - 3).split(u';');
    for (qsizetype i = 0; i < args.size(); ++i) {
        const int n = args[i].toInt();
        if (n == 0) format = {};
        else if (n == 1) format.setFontWeight(QFont::Bold);
        else if (n == 3) format.setFontItalic(true);
        else if (n == 4) format.setFontUnderline(true);
        else if (n == 9) format.setFontStrikeOut(true);
        else if (n == 22) format.clearProperty(QTextFormat::FontWeight);
        else if (n == 23) format.clearProperty(QTextFormat::FontItalic);
        else if (n == 24) format.clearProperty(QTextFormat::TextUnderlineStyle);
        else if (n == 29) format.clearProperty(QTextFormat::FontStrikeOut);
        else if (n == 39) format.clearForeground();
        else if (n >= 30 && n <= 37) format.setForeground(ansiColor(n - 30, dark));
        else if (n >= 90 && n <= 97) format.setForeground(ansiColor(n - 90 + 8, dark));
        else if ((n == 38 || n == 48) && i + 1 < args.size()) {
            const int mode = args[++i].toInt();
            QColor color;
            if (mode == 5 && i + 1 < args.size()) {
                color = ansiColor(args[++i].toInt(), dark);
            } else if (mode == 2 && i + 3 < args.size()) {
                color = QColor(args[i + 1].toInt(), args[i + 2].toInt(), args[i + 3].toInt());
                i += 3;
            }
            if (n == 38 && color.isValid()) format.setForeground(color);
        }
    }
}

void writeLine(QTextCursor &cursor, const Line &line, const QString &keyword, bool dark) {
    const auto accent = levelColor(line.level, dark);
    QTextCharFormat body;
    if (line.level != Level::Info && accent.isValid()) body.setForeground(accent);
    if (line.level == Level::Fatal) body.setFontWeight(QFont::Bold);
    const int start = cursor.position();
    cursor.insertText(line.text, body);
    const auto style = [&](qsizetype offset, qsizetype length, const QTextCharFormat &format) {
        if (length <= 0 || format.isEmpty()) return;
        auto range = cursor;
        range.setPosition(start + offset);
        range.setPosition(start + offset + length, QTextCursor::KeepAnchor);
        range.mergeCharFormat(format);
    };
    if (line.levelStart >= 0) {
        QTextCharFormat header;
        header.setForeground(levelColor(Level::Trace, dark));
        style(0, line.levelStart, header);
        header.setForeground(accent);
        header.setFontWeight(QFont::Bold);
        style(line.levelStart, line.levelLength, header);
    }
    QTextCharFormat effect;
    for (qsizetype i = 0; i < line.codes.size(); ++i) {
        const auto &change = line.codes[i];
        applyCode(effect, change.code, dark);
        const auto end = i + 1 < line.codes.size() ? line.codes[i + 1].offset : line.text.size();
        style(change.offset, end - change.offset, effect);
    }
    if (!keyword.isEmpty()) {
        QTextCharFormat hit;
        const auto *theme = ThemeColors::current();
        hit.setBackground(theme ? theme->logMatch : QColor(dark ? 0x775516 : 0xffe289));
        hit.setForeground(theme ? theme->logMatchText : QColor(dark ? 0xfff2bd : 0x472c04));
        qsizetype from = 0;
        while ((from = line.text.indexOf(keyword, from, Qt::CaseInsensitive)) >= 0) {
            style(from, keyword.size(), hit);
            from += keyword.size();
        }
    }
}
} // namespace

GameLogWidget::GameLogWidget(QWidget *parent) : QWidget(parent) {
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(LauncherSpacing::gap);
    auto *toolbar = new QHBoxLayout;
    levels = new QComboBox(this);
    levels->setObjectName("gameLogLevelFilter");
    levels->setAccessibleName(tr("日志级别"));
    levels->addItem(tr("全部级别"), -1);
    levels->addItem(tr("警告及以上"), Level::Warn | Level::Error | Level::Fatal);
    levels->addItem(tr("错误及以上"), Level::Error | Level::Fatal);
    levels->insertSeparator(levels->count());
    levels->addItem(tr("信息 INFO"), Level::Info);
    levels->addItem(tr("警告 WARN"), Level::Warn);
    levels->addItem(tr("错误 ERROR"), Level::Error);
    levels->addItem(tr("致命 FATAL"), Level::Fatal);
    levels->addItem(tr("调试 DEBUG"), Level::Debug);
    levels->addItem(tr("跟踪 TRACE"), Level::Trace);
    levels->addItem(tr("其他输出"), Level::Other);
    // 分隔线也占一项，屏幕空间足够时让所有级别一次显示完整。
    levels->setMaxVisibleItems(levels->count());
    filter = new QLineEdit(this);
    filter->setObjectName("gameLogFilter");
    filter->setAccessibleName(tr("筛选日志"));
    filter->setPlaceholderText(filter->accessibleName());
    filter->setToolTip(tr("按关键词、线程或来源筛选日志"));
    filter->setAccessibleDescription(filter->toolTip());
    filter->setClearButtonEnabled(true);
    auto *find = new QShortcut(QKeySequence::Find, this);
    connect(find, &QShortcut::activated, filter, [this] {
        filter->setFocus();
        filter->selectAll();
    });
    auto *reset = new QPushButton(tr("清空当前日志"), this);
    reset->setToolTip(tr("清空本次运行在查看器中的全部日志，包括已筛掉的行。磁盘上的日志文件会保留。"));
    reset->setObjectName("clearGameLog");
    toolbar->addWidget(levels);
    toolbar->addWidget(filter, 1);
    toolbar->addWidget(reset);
    layout->addLayout(toolbar);

    view = new QPlainTextEdit(this);
    view->setObjectName("gameLog");
    view->setReadOnly(true);
    view->setMaximumBlockCount(maxBlocks);
    view->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    view->setTabStopDistance(4 * QFontMetricsF(view->font()).horizontalAdvance(u' '));
    // 很长的路径、类名或无空格的输出无需反复查找单词边界。
    view->setWordWrapMode(QTextOption::WrapAnywhere);
    view->document()->setDocumentMargin(8);
    layout->addWidget(view, 1);
    auto *footer = new QHBoxLayout;
    auto *notice = new QLabel(tr("临时日志查看器"), this);
    notice->setObjectName("gameLogNotice");
    count = new QLabel(this);
    count->setObjectName("gameLogCount");
    footer->addWidget(notice);
    footer->addStretch();
    footer->addWidget(count);
    layout->addLayout(footer);

    connect(reset, &QPushButton::clicked, this, &GameLogWidget::clear);
    connect(levels, &QComboBox::currentIndexChanged, this, &GameLogWidget::refilter);
    connect(filter, &QLineEdit::textChanged, this, &GameLogWidget::refilter);
    view->installEventFilter(this);
    refilter();
}

void GameLogWidget::appendLog(const QByteArray &bytes) {
    appendLines(parser.append(bytes));
}

void GameLogWidget::finish() {
    appendLines(parser.append({}, true));
}

QString GameLogWidget::recentText(qsizetype limit) const {
    if (limit <= 0) return {};
    QStringList lines;
    const auto &pending = parser.partialLine();
    if (pending) {
        lines.append(pending->text.right(limit));
        limit -= lines.last().size() + 1;
    }
    for (auto it = history.crbegin(); it != history.crend() && limit > 0; ++it) {
        lines.prepend(it->text.right(limit));
        limit -= lines.first().size() + 1;
    }
    return lines.join('\n');
}

void GameLogWidget::clear() {
    parser.clear();
    history.clear();
    refilter();
}

bool GameLogWidget::eventFilter(QObject *object, QEvent *event) {
    // 父组件接到主题切换通知时，文本框的底色可能还没更新。
    if (object == view && event->type() == QEvent::PaletteChange) {
        const int scroll = view->verticalScrollBar()->value();
        auto cursor = view->textCursor();
        const int anchor = cursor.anchor(), position = cursor.position();
        refilter();
        cursor.setPosition(anchor);
        cursor.setPosition(position, QTextCursor::KeepAnchor);
        view->setTextCursor(cursor);
        view->verticalScrollBar()->setValue(scroll);
    }
    return QWidget::eventFilter(object, event);
}

bool GameLogWidget::matches(const Line &line) const {
    return (levelMask & line.level) && line.text.contains(keyword, Qt::CaseInsensitive);
}

void GameLogWidget::refilter() {
    levelMask = levels->currentData().toInt();
    keyword = filter->text().trimmed();
    view->clear();
    render(0, 0);
}

void GameLogWidget::appendLines(QList<Line> lines) {
    // 最后一个文本块留给未换行的预览。过滤掉的旧记录也必须按相同上限淘汰。
    const auto limit = maxBlocks - 1;
    if (lines.size() > limit) lines.remove(0, lines.size() - limit);
    const auto drop = std::max<qsizetype>(0, history.size() + lines.size() - limit);
    const int removed = std::count_if(history.cbegin(), history.cbegin() + drop,
                                      [this](const Line &line) { return matches(line); });
    history.remove(0, drop);
    const auto first = history.size();
    history.append(std::move(lines));
    render(first, removed);
}

void GameLogWidget::render(qsizetype first, int removeCount) {
    auto *bar = view->verticalScrollBar();
    const auto selection = view->textCursor();
    const int anchor = selection.anchor(), position = selection.position();
    const bool follow = bar->value() == bar->maximum() && anchor == position;
    int scroll = bar->value();
    int removedChars = 0;
    // Qt clears the Base brush on scroll views with a translucent stylesheet.
    const auto base = view->palette().color(QPalette::Base);
    const bool dark = (base.alpha() == 255 ? base : palette().color(QPalette::Base)).lightness() < 128;
    QTextCursor cursor(view->document());
    cursor.beginEditBlock();
    if (removeCount > 0) {
        const auto kept = view->document()->findBlockByNumber(removeCount);
        removedChars = kept.position();
        scroll -= kept.firstLineNumber();
        cursor.setPosition(removedChars, QTextCursor::KeepAnchor);
        cursor.removeSelectedText();
    }
    // 增量更新只替换末尾预览，不移动用户的选择或重绘之前的所有行。
    cursor.movePosition(QTextCursor::End);
    cursor.movePosition(QTextCursor::StartOfBlock, QTextCursor::KeepAnchor);
    cursor.removeSelectedText();
    for (auto i = first; i < history.size(); ++i) {
        const auto &line = history.at(i);
        if (!matches(line)) continue;
        writeLine(cursor, line, keyword, dark);
        cursor.insertBlock();
    }
    const auto &partial = parser.partialLine();
    const bool showPartial = partial && matches(*partial);
    if (showPartial) writeLine(cursor, *partial, keyword, dark);
    cursor.endEditBlock();
    // QTextCursor 会把末尾新增的内容纳入已有选区；复制时只保留原来选中的范围。
    if (anchor != position) {
        const int end = cursor.position();
        cursor.setPosition(std::clamp(anchor - removedChars, 0, end));
        cursor.setPosition(std::clamp(position - removedChars, 0, end), QTextCursor::KeepAnchor);
        view->setTextCursor(cursor);
    }
    bar->setValue(follow ? bar->maximum() : scroll);

    const auto total = history.size() + partial.has_value();
    const int shown = view->blockCount() - 1 + showPartial;
    count->setText(tr("显示 %1 / %2 行").arg(locale().toString(shown), locale().toString(total)));
    view->setPlaceholderText(total ? tr("没有符合筛选条件的日志") : tr("暂无日志，游戏输出会显示在这里。"));
}
