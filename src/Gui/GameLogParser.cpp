#include "Gui/GameLogParser.hpp"

#include <QDateTime>
#include <QRegularExpression>
#include <QXmlStreamReader>

namespace {
using Level = GameLogParser::Level;
using Line = GameLogParser::Line;
constexpr QStringView eventStart = u"<log4j:Event";
constexpr QStringView eventEnd = u"</log4j:Event>";

Level levelFor(QStringView name) {
    if (name.compare(u"INFO", Qt::CaseInsensitive) == 0) return Level::Info;
    if (name.compare(u"WARN", Qt::CaseInsensitive) == 0 ||
        name.compare(u"WARNING", Qt::CaseInsensitive) == 0) return Level::Warn;
    if (name.compare(u"ERROR", Qt::CaseInsensitive) == 0 ||
        name.compare(u"SEVERE", Qt::CaseInsensitive) == 0) return Level::Error;
    if (name.compare(u"FATAL", Qt::CaseInsensitive) == 0) return Level::Fatal;
    if (name.compare(u"DEBUG", Qt::CaseInsensitive) == 0) return Level::Debug;
    if (name.compare(u"TRACE", Qt::CaseInsensitive) == 0) return Level::Trace;
    return Level::Other;
}

// 记录在可见文本中的位置，复制和筛选时不会夹带 ANSI 或 Minecraft 格式码。
Line decodeColors(QStringView raw) {
    Line line;
    if (raw.contains(u'\x1b') || raw.contains(u'§')) {
        static const QRegularExpression codes(
            QStringLiteral(R"(\x1b(?:\[[0-9;?]*(?:[@-~]|$)|$)|§[0-9a-fk-or])"),
            QRegularExpression::CaseInsensitiveOption);
        auto it = codes.globalMatchView(raw);
        qsizetype from = 0;
        while (it.hasNext()) {
            const auto match = it.next();
            line.text += raw.sliced(from, match.capturedStart() - from);
            if (match.capturedView().startsWith(u'§') || match.capturedView().endsWith(u'm'))
                line.codes.append({line.text.size(), match.captured()});
            from = match.capturedEnd();
        }
        raw.slice(from);
    }
    line.text += raw;
    return line;
}

Line parseText(QStringView raw, Level previous) {
    Line line = decodeColors(raw);
    // 只在行首的时间、线程和级别字段中匹配，正文中的 ERROR 等字样不改变级别。
    static const QRegularExpression header(
        QStringLiteral(R"(^\s*(?:\[?(?:\d{4}-\d\d-\d\d[ T])?\d{1,2}:\d\d:\d\d(?:[.,]\d+)?\]?\s*(?:[\w.-]+\s+)??)?)"
                       R"((?:\[[^\]]+\]\s+)??(?:\[(?:[^\]]*/)?)?)"
                       R"((TRACE|DEBUG|INFO|WARN(?:ING)?|ERROR|SEVERE|FATAL)(?=\]|\s|:|$))"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression exception(
        QStringLiteral(R"(^\s*(?:Exception in thread |Caused by:|Suppressed:|at \S+\(|\.\.\. \d+ more|(?:[\w$]+\.)*[\w$]*(?:Exception|Error|Throwable)\b))"));
    const auto match = header.match(line.text);
    if (match.hasMatch()) {
        line.levelStart = match.capturedStart(1);
        line.levelLength = match.capturedLength(1);
        line.level = levelFor(match.capturedView(1));
    } else if (exception.match(line.text).hasMatch()) {
        line.level = previous == Level::Warn || previous == Level::Fatal ? previous : Level::Error;
    }
    return line;
}

// 原版客户端可能在 stdout 输出独立的 Log4j XML 片段（没有根节点和命名空间声明）。
bool parseEvent(QStringView fragment, QList<Line> &lines) {
    // 模组偶尔把 ANSI 颜色码写进 CDATA。XML 1.0 禁止 ESC，解析后再还原。
    QString escaped;
    if (fragment.contains(u'\x1b')) {
        escaped = fragment.toString();
        escaped.replace(u'\x1b', u'\u241b');
        fragment = escaped;
    }
    QXmlStreamReader xml(fragment);
    xml.setNamespaceProcessing(false);
    if (!xml.readNextStartElement() || xml.qualifiedName() != u"log4j:Event")
        return false;
    const auto attrs = xml.attributes();
    const auto level = attrs.value("level").toString();
    const auto thread = attrs.value("thread").toString();
    const auto logger = attrs.value("logger").toString();
    bool hasTime = false;
    const auto millis = attrs.value("timestamp").toLongLong(&hasTime);
    QString message, throwable;
    while (xml.readNextStartElement()) {
        if (xml.qualifiedName() == u"log4j:Message")
            message = xml.readElementText();
        else if (xml.qualifiedName() == u"log4j:Throwable")
            throwable = xml.readElementText();
        else
            xml.skipCurrentElement();
    }
    if (xml.hasError()) return false;

    QString prefix;
    if (hasTime) prefix += QDateTime::fromMSecsSinceEpoch(millis).toString("[HH:mm:ss] ");
    prefix += u'[';
    if (!thread.isEmpty()) prefix += thread + u'/';
    prefix += level + u']';
    if (!logger.isEmpty()) prefix += " [" + logger + u']';
    if (!throwable.isEmpty()) message += u'\n' + throwable;
    if (!escaped.isEmpty()) message.replace(u'\u241b', u'\x1b');
    if (message.endsWith(u'\n')) message.chop(1);
    const auto severity = levelFor(level);
    const auto first = lines.size();
    for (const auto part : QStringView(message).split(u'\n')) {
        Line line = lines.size() == first ? parseText(prefix + ": " + part, Level::Other)
                                          : decodeColors(part);
        line.level = severity;
        lines.append(std::move(line));
    }
    return true;
}
} // namespace

QList<GameLogParser::Line> GameLogParser::append(QByteArrayView bytes, bool endOfStream) {
    QString text = decoder.decode(bytes);
    if (endOfStream) decoder.resetState();
    if (!text.isEmpty()) {
        if (afterCR && text.startsWith(u'\n')) text.remove(0, 1);
        afterCR = text.endsWith(u'\r');
        text.replace(QStringLiteral("\r\n"), QStringLiteral("\n")).replace(u'\r', u'\n');
        text.replace(QChar::ParagraphSeparator, u'\n');
        pending += text;
    }
    preview.reset();
    QList<Line> lines;
    QStringView input(pending);
    while (!input.isEmpty()) {
        if (afterEvent) {
            afterEvent = false;
            if (input.startsWith(u'\n')) {
                input.slice(1);
                continue;
            }
        }
        const auto newline = input.indexOf(u'\n');
        const auto raw = newline < 0 ? input : input.first(newline);
        if (raw.trimmed().startsWith(eventStart)) {
            const auto end = input.indexOf(eventEnd);
            if (end >= 0 && parseEvent(input.first(end + eventEnd.size()), lines)) {
                previous = lines.last().level;
                input.slice(end + eventEnd.size());
                afterEvent = true;
                continue;
            }
            // 残缺事件不能无限积压或吞掉下一个事件，解析失败则保留原文。
            if (end < 0 && !endOfStream && input.size() < 1024 * 1024 &&
                !input.sliced(raw.size()).contains(eventStart))
                break;
        }
        if (newline < 0) {
            // 保留最后一行的换行状态。事件只收到起始标签的一部分时暂不展示。
            const auto trimmed = raw.trimmed();
            if (endOfStream || trimmed.isEmpty() || !eventStart.startsWith(trimmed))
                preview = parseText(raw, previous);
            break;
        }
        lines.append(parseText(raw, previous));
        previous = lines.last().level;
        input.slice(newline + 1);
    }
    pending.remove(0, pending.size() - input.size());
    return lines;
}

void GameLogParser::clear() {
    decoder.resetState();
    pending.clear();
    preview.reset();
    previous = Other;
    afterCR = afterEvent = false;
}
