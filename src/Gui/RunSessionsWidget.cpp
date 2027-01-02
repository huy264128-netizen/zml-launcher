#include "LauncherSpacing_p.hpp"
#include "Gui/RunSessionsWidget.hpp"

#include "GameRunner/RunSessionManager.hpp"
#include "Gui/GameLogWidget.hpp"
#include "Gui/RuntimeMonitorWidget.hpp"
#include "RuntimeMonitorScale_p.hpp"
#include "../Render/CardBackdrop_p.hpp"
#include <QCoreApplication>
#include <QComboBox>
#include <QFile>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QTimer>
#include <QVBoxLayout>
#ifdef Q_OS_LINUX
#include <unistd.h>
#elif defined(Q_OS_WIN)
#include <windows.h>
#include <psapi.h>
#endif

namespace {
using Phase = RunSession::Phase;
using zml::runtime_monitor::formatMemory;
using zml::runtime_monitor::formatToolTip;

QString phaseName(const RunSession &entry) {
    switch (entry.phase()) {
    case Phase::Queued: return QObject::tr("等待安装");
    case Phase::Resolving: return QObject::tr("查询版本");
    case Phase::Installing: return QObject::tr("安装缺失文件");
    case Phase::Preparing: return QObject::tr("准备中");
    case Phase::Running: return entry.processId() ? QObject::tr("运行中") : QObject::tr("启动中");
    case Phase::Stopping: return QObject::tr("正在停止");
    case Phase::Building: return QObject::tr("编译游戏");
    case Phase::Refreshing: return QObject::tr("刷新登录");
    case Phase::InstallingJava: return QObject::tr("准备 Java");
    case Phase::Idle:
        if (entry.stopped()) return entry.processId() ? QObject::tr("已停止") : QObject::tr("已取消");
        if (!entry.error().isEmpty() || !entry.processId()) return QObject::tr("启动失败");
        return entry.exitCode() == 0 ? QObject::tr("已退出") : QObject::tr("异常退出");
    }
    return {};
}

struct ProcessSample {
    qint64 cpuMs = -1;
    qint64 resident = -1;
};

// 仅查询当前会话自己的子进程。读取失败时保留 PID 和计时，不把缺失数据当成零。
ProcessSample sample(qint64 pid) {
    ProcessSample result;
#ifdef Q_OS_LINUX
    QFile stat(QStringLiteral("/proc/%1/stat").arg(pid));
    if (!stat.open(QIODevice::ReadOnly)) return result;
    const auto record = stat.readAll();
    const auto end = record.lastIndexOf(')');
    if (end < 0 || end + 2 >= record.size()) return result;
    // comm 可以包含空格和括号。右括号后的第一个字段是 state (3)。
    const auto fields = record.sliced(end + 2).split(' ');
    if (fields.size() < 22) return result;
    const auto ticks = sysconf(_SC_CLK_TCK), pageSize = sysconf(_SC_PAGESIZE);
    if (ticks > 0) result.cpuMs = (fields[11].toLongLong() + fields[12].toLongLong()) * 1000 / ticks;
    if (pageSize > 0) result.resident = fields[21].toLongLong() * pageSize;
#elif defined(Q_OS_WIN)
    const HANDLE child = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, DWORD(pid));
    if (!child) return result;
    FILETIME created, ended, kernel, user;
    auto time = [](FILETIME value) {
        return (quint64(value.dwHighDateTime) << 32) | value.dwLowDateTime;
    };
    if (GetProcessTimes(child, &created, &ended, &kernel, &user))
        result.cpuMs = qint64((time(kernel) + time(user)) / 10000);
    PROCESS_MEMORY_COUNTERS counters{};
    if (K32GetProcessMemoryInfo(child, &counters, sizeof(counters)))
        result.resident = qint64(counters.WorkingSetSize);
    CloseHandle(child);
#else
    Q_UNUSED(pid);
#endif
    return result;
}

// 进程模式没有 JVMTI 数据。在当前 PID 的实际采样时间上绘制最近一分钟，不补造缺失值。
class ProcessChart final : public QWidget {
  Q_DECLARE_TR_FUNCTIONS(ProcessChart)
    struct Value { qint64 at; double value; };
    QList<Value> points;
    bool memory;

    QString format(double value) const {
        return memory ? formatMemory(qint64(value), locale())
                      : tr("%1%").arg(locale().toString(value, 'f', 1));
    }

public:
    explicit ProcessChart(bool memory) : memory(memory) {
        setMinimumHeight(84);
        setAccessibleName(memory ? tr("最近一分钟的物理内存占用") : tr("最近一分钟的进程 CPU 使用率"));
    }

    void append(qint64 ms, double value) {
        points.append({ms, value});
        while (points.size() > 65 || ms - points.first().at > 60000) points.removeFirst();
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.fillRect(rect(), zml::render::cardTint(palette().base().color()));
        const QRectF area = QRectF(rect()).adjusted(12, 12, -12, -fontMetrics().height() - 8);
        p.setPen(palette().midlight().color());
        for (int i = 0; i <= 4; ++i) {
            const auto y = area.top() + i * area.height() / 4;
            p.drawLine(QPointF(area.left(), y), QPointF(area.right(), y));
        }
        p.setPen(palette().text().color());
        double high = 0;
        bool valid = false;
        for (const auto &point : std::as_const(points)) {
            high = qMax(high, point.value);
            if (point.value >= 0) valid = true;
        }
        if (!valid) {
            p.drawText(rect(), Qt::AlignCenter, tr("暂无监控数据"));
            return;
        }
        const auto end = points.constLast().at;
        const auto duration = qBound(qint64{1000}, end, qint64{60000});
        const auto scale = qMax(memory ? 1. : 100., high);
        const QRectF footer(area.left(), area.bottom() + 4, area.width(), fontMetrics().height());
        p.drawText(footer, Qt::AlignLeft, tr("最近 %1 秒").arg(duration / 1000));
        p.drawText(footer, Qt::AlignRight, tr("峰值 %1   ·   刻度上限 %2").arg(format(high), format(scale)));
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(palette().highlight().color(), 2));
        p.setBrush(palette().highlight());
        QPointF previous;
        qint64 last = -1;
        for (const auto &point : std::as_const(points)) {
            if (point.value < 0) { last = -1; continue; }
            const QPointF position(area.right() - area.width() * (end - point.at) / duration,
                                   area.bottom() - area.height() * point.value / scale);
            if (last >= 0 && point.at - last < 3000) p.drawLine(previous, position);
            else p.drawEllipse(position, 2, 2);
            previous = position;
            last = point.at;
        }
        if (last >= 0) p.drawEllipse(previous, 3, 3);
    }
};

class ProcessMonitor final : public QWidget {
  Q_DECLARE_TR_FUNCTIONS(ProcessMonitor)
    QLabel *cpu, *rss;
    ProcessChart *cpuHistory, *memoryHistory;
public:
    explicit ProcessMonitor(QWidget *parent) : QWidget(parent) {
        setObjectName("sessionProcessMonitor");
        auto *layout = new QVBoxLayout(this);
        auto title = [&](const QString &name) {
            auto *value = new QLabel(this);
            value->setObjectName(name);
            auto font = value->font();
            font.setBold(true);
            font.setPointSizeF(font.pointSizeF() + 2);
            value->setFont(font);
            layout->addWidget(value);
            return value;
        };
        cpu = title("sessionCpu");
        cpu->setText(tr("CPU 使用率"));
        cpu->setToolTip(tr("一个 CPU 核心满载时显示 100%。"));
        layout->addWidget(cpuHistory = new ProcessChart(false), 1);
        rss = title("sessionResidentMemory");
        rss->setText(tr("内存占用"));
        layout->addWidget(memoryHistory = new ProcessChart(true), 1);
        auto *note = new QLabel(tr("要查看 Java 堆内存，请在「启动设置」中选择「ZML Host」、关闭 GraalVM 后重新启动游戏。"), this);
        note->setWordWrap(true);
        layout->addWidget(note);
    }

    void append(qint64 ms, double percent, qint64 resident) {
        cpu->setText(tr("CPU 使用率   %1").arg(percent < 0 ? QStringLiteral("—")
                         : tr("%1%").arg(locale().toString(percent, 'f', 1))));
        rss->setText(tr("内存占用   %1").arg(formatMemory(resident, locale())));
        cpuHistory->append(ms, percent);
        memoryHistory->append(ms, double(resident));
    }
};
}

RunSessionsWidget::RunSessionsWidget(RunSessionManager &source, QWidget *parent)
    : QWidget(parent), manager(source), logs(new QStackedWidget(parent)), monitors(new QStackedWidget(parent)) {
    setObjectName("runSessions");
    logs->setObjectName("sessionLogs");
    monitors->setObjectName("sessionMonitors");
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(LauncherSpacing::gap);
    auto *row = new QHBoxLayout;
    count = new QLabel(this);
    count->setObjectName("runSessionCount");
    row->addWidget(count);
    selector = new QComboBox(this);
    selector->setObjectName("runSessionSelector");
    selector->setAccessibleName(tr("选择要查看日志和运行数据的游戏"));
    selector->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    selector->setMinimumContentsLength(12);
    row->addWidget(selector, 1);
    action = new QPushButton(this);
    action->setObjectName("runSessionAction");
    row->addWidget(action);
    layout->addLayout(row);
    details = new QLabel(this);
    details->setObjectName("runSessionDetails");
    details->setTextFormat(Qt::PlainText);
    details->setTextInteractionFlags(Qt::TextSelectableByMouse);
    details->setWordWrap(true);
    layout->addWidget(details);

    timer = new QTimer(this);
    timer->setInterval(1000);
    connect(timer, &QTimer::timeout, this, &RunSessionsWidget::sampleProcesses);
    connect(&manager, &QObject::destroyed, timer, &QTimer::stop);
    connect(selector, &QComboBox::currentIndexChanged, this, &RunSessionsWidget::display);
    connect(action, &QPushButton::clicked, this, [this] {
        auto *entry = manager.find(selector->currentData().toUuid());
        if (!entry) return;
        if (entry->active()) confirmStop(entry);
        else manager.forget(entry->id());
    });
    connect(&manager, &RunSessionManager::sessionPrepared, this, &RunSessionsWidget::prepare);
    connect(&manager, &RunSessionManager::sessionRemoved, this, &RunSessionsWidget::remove);
    connect(&manager, &RunSessionManager::sessionChanged, this, [this](RunSession *entry) {
        updateRows();
        if (entry->phase() == Phase::Running && entry->processId() && pages.value(entry).lastElapsed < 0)
            sampleProcesses();
        else if (selector->currentData().toUuid() == entry->id()) updateDetails();
    });
    viewsFor(&manager.firstView());
    hide();
}

QWidget *RunSessionsWidget::logPage() const { return logs; }
QWidget *RunSessionsWidget::monitorPage() const { return monitors; }

RunSessionsWidget::Views &RunSessionsWidget::viewsFor(RunSession *entry) {
    auto &view = pages[entry];
    if (!view.logs) {
        view.logs = new GameLogWidget(logs);
        view.logs->setObjectName("homeGameLog");
        logs->addWidget(view.logs);
        connect(&entry->controller(), &OfflineLaunchController::sendLog, view.logs, &GameLogWidget::appendLog);
        connect(&entry->controller(), &OfflineLaunchController::finished, view.logs, &GameLogWidget::finish);
    }
    if (!view.monitor) {
        if (entry->mode() == "process" || entry->usesGraalVM())
            view.monitor = new ProcessMonitor(monitors);
        else view.monitor = new RuntimeMonitorWidget(entry->controller(), monitors);
        monitors->addWidget(view.monitor);
    }
    return view;
}

QString RunSessionsWidget::recentText(RunSession *entry) const {
    const auto view = pages.value(entry);
    return view.logs ? view.logs->recentText() : QString{};
}

void RunSessionsWidget::prepare(RunSession *entry) {
    auto &view = viewsFor(entry);
    {
        const QSignalBlocker blocker(selector);
        const bool reusing = !view.id.isNull();
        if (reusing) selector->removeItem(selector->findData(view.id));
        if (reusing || ((entry->mode() == "process" || entry->usesGraalVM()) &&
                        qobject_cast<RuntimeMonitorWidget *>(view.monitor))) {
            // 切换账号重新启动时，连排队期间也不能显示上次会话的线程和堆数据。
            delete view.monitor;
            view = Views{view.logs};
            viewsFor(entry);
        }
        view.id = entry->id();
        view.logs->clear();
        selector->addItem({}, view.id);
        selector->setCurrentIndex(selector->count() - 1);
    }
    show();
    updateRows();
    display();
}

void RunSessionsWidget::remove(RunSession *entry) {
    const auto view = pages.take(entry);
    selector->removeItem(selector->findData(view.id));
    delete view.logs;
    delete view.monitor;
    if (!selector->count()) {
        viewsFor(&manager.firstView());
        timer->stop();
        hide();
        return;
    }
    updateRows();
    display();
}

void RunSessionsWidget::select(RunSession *entry) {
    if (entry) selector->setCurrentIndex(selector->findData(entry->id()));
}

void RunSessionsWidget::updateRows() {
    count->setText(tr("启动或运行中 %1").arg(manager.activeCount()));
    QHash<QString, int> duplicates;
    for (const auto *entry : manager.sessions()) ++duplicates[entry->name()];
    for (int i = 0; i < selector->count(); ++i) {
        const auto *entry = manager.find(selector->itemData(i).toUuid());
        if (!entry) continue;
        auto mode = entry->mode() == "jni" ? tr("ZML Host") : tr("标准启动");
        if (entry->usesGraalVM()) mode = tr("GraalVM");
        const auto path = QDir::toNativeSeparators(entry->instancePath());
        auto title = tr("%1  ·  %2  ·  %3").arg(entry->name(), phaseName(*entry), mode);
        if (duplicates.value(entry->name()) > 1) title += tr("  ·  %1").arg(QDir::toNativeSeparators(entry->rootPath()));
        selector->setItemText(i, title);
        selector->setItemData(i, formatToolTip(title + '\n' + path), Qt::ToolTipRole);
    }
}

void RunSessionsWidget::display() {
    auto *entry = manager.find(selector->currentData().toUuid());
    if (!entry) return;
    const auto view = pages.value(entry);
    logs->setCurrentWidget(view.logs);
    monitors->setCurrentWidget(view.monitor);
    updateDetails();
}

void RunSessionsWidget::sampleProcesses() {
    bool running = false;
    for (auto it = pages.begin(); it != pages.end(); ++it) {
        const auto *entry = it.key();
        if (entry->phase() != Phase::Running || !entry->processId()) continue;
        running = true;
        auto &view = it.value();
        const auto ms = entry->elapsedMs();
        if (view.lastElapsed >= 0 && ms - view.lastElapsed < 500) continue;
        const auto stats = sample(entry->processId());
        view.resident = stats.resident;
        view.percent = view.lastCpu >= 0 && stats.cpuMs >= view.lastCpu && ms > view.lastElapsed
            ? 100.0 * (stats.cpuMs - view.lastCpu) / (ms - view.lastElapsed) : -1;
        view.lastCpu = stats.cpuMs;
        view.lastElapsed = ms;
        if (auto *monitor = dynamic_cast<ProcessMonitor *>(view.monitor))
            monitor->append(ms, view.percent, stats.resident);
    }
    if (running && !timer->isActive()) timer->start();
    if (!running) timer->stop();
    updateDetails();
}

void RunSessionsWidget::updateDetails() {
    auto *entry = manager.find(selector->currentData().toUuid());
    if (!entry) return;
    const auto description = tr("正在查看「%1」的日志和运行数据。切换查看对象不会影响选中的实例。")
                                 .arg(QDir::toNativeSeparators(entry->instancePath()));
    selector->setToolTip(formatToolTip(selector->currentText() + '\n' + description));
    const bool running = entry->phase() == Phase::Running && entry->processId();
    action->setText(!entry->active() ? tr("移除运行记录") : running ? tr("停止此游戏")
        : entry->phase() == Phase::Building ? tr("取消编译") : entry->stopped() ? tr("正在停止") : tr("取消启动"));
    action->setEnabled(entry->phase() != Phase::Stopping);
    action->setToolTip(!entry->active() ? tr("移除此记录和窗口中的日志，保留磁盘上的日志文件。")
        : entry->phase() == Phase::Installing ? tr("取消本次启动，已开始的安装任务会继续运行。")
        : tr("只影响此处选择的游戏"));
    QStringList parts;
    if (entry->processId()) {
        const auto ms = entry->elapsedMs();
        const auto seconds = ms / 1000;
        parts << tr("进程 ID %1").arg(entry->processId())
              << tr("运行时长 %1:%2:%3").arg(seconds / 3600, 2, 10, QChar('0'))
                     .arg(seconds / 60 % 60, 2, 10, QChar('0')).arg(seconds % 60, 2, 10, QChar('0'));
        if (running) {
            const auto view = pages.value(entry);
            if (view.resident >= 0) parts << tr("物理内存 %1").arg(formatMemory(view.resident, locale()));
            if (view.percent >= 0) parts << tr("CPU %1%").arg(locale().toString(view.percent, 'f', 1));
        }
    }
    if (const auto code = entry->exitCode()) parts << tr("退出码 %1").arg(*code);
    const auto message = entry->phase() == Phase::Running && !entry->processId()
        ? tr("正在创建游戏进程…") : entry->error().isEmpty() ? entry->status() : entry->error();
    if (!running) parts << fontMetrics().elidedText(message.simplified(), Qt::ElideRight, qMax(220, width() - 210));
    details->setText(parts.join(tr("   ·   ")));
    const auto fullText = message + '\n' + entry->errorPath() + '\n' + entry->instancePath();
    details->setToolTip(formatToolTip(fullText));
    details->setAccessibleDescription(fullText);
}

void RunSessionsWidget::confirmStop(RunSession *entry) {
    if (!entry || !entry->active() || entry->stopped()) return;
    const auto id = entry->id();
    if (!entry->processId() || entry->phase() != Phase::Running) {
        manager.stop(id);
        return;
    }
    auto *question = new QMessageBox(QMessageBox::Warning, tr("停止游戏"),
        tr("停止「%1」？未保存的进度可能丢失。\n%2\n其他游戏会继续运行。")
            .arg(entry->name(), QDir::toNativeSeparators(entry->instancePath())),
        QMessageBox::Yes | QMessageBox::Cancel, this);
    question->setTextFormat(Qt::PlainText);
    question->setObjectName("confirmStopSession");
    question->button(QMessageBox::Yes)->setText(tr("停止游戏"));
    question->button(QMessageBox::Cancel)->setText(tr("继续游戏"));
    question->setAttribute(Qt::WA_DeleteOnClose);
    question->setDefaultButton(QMessageBox::Cancel);
    connect(question, &QDialog::finished, this, [this, id](int result) {
        if (result == QMessageBox::Yes) manager.stop(id);
    });
    connect(&manager, &RunSessionManager::sessionFinished, question, [question, id](const QUuid &finished) {
        if (finished == id) question->reject();
    });
    question->open();
}
