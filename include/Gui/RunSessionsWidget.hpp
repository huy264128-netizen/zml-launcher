#pragma once

#include <QHash>
#include <QUuid>
#include <QWidget>

class QComboBox;
class QLabel;
class QPushButton;
class QStackedWidget;
class QTimer;
class GameLogWidget;
class RunSession;
class RunSessionManager;

// 顶部会话选择器与首页已有的日志、运行监控标签共用一个选中项。
// 查看其他会话不更改右侧选中的实例、账号、运行方式或 Quick Play 目标。
class RunSessionsWidget final : public QWidget {
    Q_OBJECT
public:
    explicit RunSessionsWidget(RunSessionManager &manager, QWidget *parent);
    [[nodiscard]] QWidget *logPage() const;
    [[nodiscard]] QWidget *monitorPage() const;
    [[nodiscard]] QString recentText(RunSession *session) const;
    void select(RunSession *session);
    void confirmStop(RunSession *session);

private:
    struct Views {
        GameLogWidget *logs = nullptr;
        QWidget *monitor = nullptr;
        QUuid id;
        qint64 lastCpu = -1, lastElapsed = -1, resident = -1;
        double percent = -1;
    };
    Views &viewsFor(RunSession *session);
    void prepare(RunSession *session);
    void remove(RunSession *session);
    void updateRows();
    void display();
    void updateDetails();
    void sampleProcesses();
    RunSessionManager &manager;
    QHash<RunSession *, Views> pages;
    QComboBox *selector;
    QLabel *count, *details;
    QPushButton *action;
    QStackedWidget *logs, *monitors;
    QTimer *timer;
};
