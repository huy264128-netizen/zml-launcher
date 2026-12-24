#pragma once

#include <QList>
#include <QStringConverter>
#include <optional>

// 两种 Runner 都只保证字节顺序，UTF-8 字符、行和 Log4j 事件都可能跨块。
class GameLogParser {
public:
    enum Level { Other = 1, Trace = 2, Debug = 4, Info = 8, Warn = 16, Error = 32, Fatal = 64 };

    struct ColorCode {
        qsizetype offset;
        QString code;
    };
    struct Line {
        QString text;
        Level level = Other;
        qsizetype levelStart = -1;
        qsizetype levelLength = 0;
        QList<ColorCode> codes;
    };

    // 返回已结束的行；未换行的文本可以立即预览，后续数据到达时重新解析。
    QList<Line> append(QByteArrayView bytes, bool endOfStream = false);
    const std::optional<Line> &partialLine() const { return preview; }
    void clear();

private:
    QStringDecoder decoder{QStringDecoder::Utf8};
    QString pending;
    std::optional<Line> preview;
    Level previous = Other;
    bool afterCR = false;
    bool afterEvent = false;
};
