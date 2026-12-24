#pragma once

#include "Gui/GameLogParser.hpp"
#include <QWidget>

class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;

// 首页的临时日志查看器；筛选只改变可见内容，历史记录按原始顺序保留。
class GameLogWidget final : public QWidget {
    Q_OBJECT
public:
    explicit GameLogWidget(QWidget *parent = nullptr);
    // 仅供本地规则匹配，返回最近的未筛选文本，包括尚未换行的末尾。
    [[nodiscard]] QString recentText(qsizetype limit = 128 * 1024) const;

public slots:
    void appendLog(const QByteArray &bytes);
    void finish();
    void clear();

protected:
    bool eventFilter(QObject *object, QEvent *event) override;

private:
    void refilter();
    void appendLines(QList<GameLogParser::Line> lines);
    void render(qsizetype first, int removeCount);
    bool matches(const GameLogParser::Line &line) const;

    GameLogParser parser;
    QList<GameLogParser::Line> history;
    QComboBox *levels;
    QLineEdit *filter;
    QPlainTextEdit *view;
    QLabel *count;
    QString keyword;
    int levelMask = -1;
};
