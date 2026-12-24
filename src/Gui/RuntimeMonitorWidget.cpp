#include "Gui/RuntimeMonitorWidget.hpp"
#include "GameRunner/OfflineLaunchController.hpp"

#include <QDateTime>
#include <QFontDatabase>
#include <QGridLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSplitter>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace {
QString bytes(qint64 n) {
    return n < 0 ? QStringLiteral("—") : QLocale().formattedDataSize(n, 1);
}

QLabel *label(const QString &text, bool strong = false) {
    auto *field = new QLabel(text);
    field->setTextFormat(Qt::PlainText);
    if (strong) {
        auto font = field->font();
        font.setBold(true);
        font.setPointSizeF(font.pointSizeF() + 2);
        field->setFont(font);
    }
    return field;
}
}

// 横轴使用 JVM 的运行时间，采样停顿时不补造数据。
class HeapHistory final : public QWidget {
    struct Sample { qint64 time, used, committed; };
    QList<Sample> samples;
public:
    HeapHistory() {
        setMinimumHeight(88);
        setMaximumHeight(154);
        setAccessibleName(tr("最近 60 秒的堆内存使用量"));
    }
    void clear() { samples.clear(); update(); }
    void append(qint64 time, qint64 used, qint64 committed) {
        if (time < 0 || used < 0) return;
        samples.append(Sample{time, used, committed});
        while (samples.size() > 61 || time - samples.first().time > 60000)
            samples.removeFirst();
        update();
    }
protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.fillRect(rect(), palette().base());
        const QRectF area = QRectF(rect()).adjusted(12, 12, -12, -fontMetrics().height() - 7);
        p.setPen(palette().midlight().color());
        for (int i = 0; i <= 4; ++i) {
            const auto y = area.top() + area.height() * i / 4;
            p.drawLine(QPointF(area.left(), y), QPointF(area.right(), y));
        }
        p.setPen(palette().text().color());
        if (samples.empty()) {
            p.drawText(rect(), Qt::AlignCenter, tr("等待堆内存数据"));
            return;
        }
        qint64 scale = 1;
        for (const auto &s : samples) scale = qMax(scale, qMax(s.committed, s.used));
        const auto end = samples.last().time;
        const auto duration = qMax<qint64>(1000, qMin<qint64>(60000, end));
        const QRectF foot(area.left(), area.bottom() + 3, area.width(), fontMetrics().height());
        p.drawText(foot, Qt::AlignLeft, tr("最近 %1 秒").arg(duration / 1000));
        p.drawText(foot, Qt::AlignRight, tr("纵轴上限 %1").arg(bytes(scale)));
        p.setRenderHint(QPainter::Antialiasing);
        const auto color = palette().highlight().color();
        p.setPen(QPen(color, 2));
        QPointF previous;
        qint64 last = -1;
        for (const auto &s : samples) {
            QPointF point(area.right() - area.width() * (end - s.time) / duration,
                          area.bottom() - area.height() * s.used / scale);
            if (last >= 0 && s.time - last <= 3000) p.drawLine(previous, point);
            else p.drawPoint(point);
            previous = point;
            last = s.time;
        }
        p.setBrush(color);
        p.drawEllipse(previous, 3, 3);
    }
};

RuntimeMonitorWidget::RuntimeMonitorWidget(OfflineLaunchController &source, QWidget *parent)
    : QWidget(parent), controller(source) {
    setObjectName("homeRuntimeMonitor");
    auto *layout = new QVBoxLayout(this);
    layout->setSpacing(10);
    auto *head = new QHBoxLayout;
    head->addWidget(label(tr("JVM 运行监控"), true));
    status = label(tr("请在启动设置中选择「JNI 独立宿主」并启动游戏"));
    status->setObjectName("runtimeStatus");
    status->setWordWrap(true);
    head->addStretch();
    head->addWidget(status);
    layout->addLayout(head);

    auto *stats = new QGridLayout;
    const QStringList titles{tr("已用堆内存"), tr("活动线程"), tr("已加载类"), tr("累计 GC 次数 / 耗时")};
    for (int i = 0; i < titles.size(); ++i) {
        stats->addWidget(label(titles[i]), 0, i);
        values[i] = label("—", true);
        stats->addWidget(values[i], 1, i);
        stats->setColumnStretch(i, 1);
    }
    values[0]->setObjectName("runtimeHeapUsed");
    layout->addLayout(stats);
    history = new HeapHistory;
    layout->addWidget(history, 1);
    memory = label({});
    memory->setWordWrap(true);
    layout->addWidget(memory);

    auto *bar = new QHBoxLayout;
    bar->addWidget(label(tr("线程快照"), true));
    summary = label(tr("抓取后选择线程查看调用栈"));
    summary->setWordWrap(true);
    bar->addWidget(summary, 1);
    search = new QLineEdit;
    search->setPlaceholderText(tr("筛选线程名或状态"));
    search->setClearButtonEnabled(true);
    search->setObjectName("runtimeThreadSearch");
    bar->addWidget(search);
    capture = new QPushButton(tr("抓取快照"));
    capture->setObjectName("runtimeCapture");
    capture->setEnabled(false);
    bar->addWidget(capture);
    layout->addLayout(bar);

    auto *split = new QSplitter(Qt::Horizontal);
    split->setChildrenCollapsible(false);
    threads = new QTreeWidget;
    threads->setObjectName("runtimeThreads");
    threads->setHeaderLabels({tr("线程名称"), tr("状态")});
    threads->setRootIsDecorated(false);
    threads->setAlternatingRowColors(true);
    threads->header()->setStretchLastSection(false);
    threads->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    threads->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    stack = new QPlainTextEdit;
    stack->setObjectName("runtimeFrames");
    stack->setReadOnly(true);
    stack->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    stack->setLineWrapMode(QPlainTextEdit::NoWrap);
    stack->setPlaceholderText(tr("调用栈（栈顶在前）"));
    split->addWidget(threads);
    split->addWidget(stack);
    split->setSizes({320, 420});
    layout->addWidget(split, 2);

    freshness = new QTimer(this);
    freshness->setSingleShot(true);
    freshness->setInterval(5000);
    connect(freshness, &QTimer::timeout, this, [this] {
        status->setText(sampled ? tr("数据已暂停更新 · 显示上次采样") : tr("尚未收到 JVM 采样"));
    });

    connect(threads, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem *item) {
        stack->setPlainText(item ? item->data(0, Qt::UserRole).toString() : QString{});
    });
    connect(search, &QLineEdit::textChanged, this, &RuntimeMonitorWidget::filterThreads);
    connect(capture, &QPushButton::clicked, this, [this] {
        pending = controller.requestThreadSnapshot();
        if (!pending) summary->setText(tr("快照请求未发送，请稍后重试"));
        updateCapture();
    });
    connect(&controller, &OfflineLaunchController::phaseChanged, this, &RuntimeMonitorWidget::phaseChanged);
    connect(&controller, &OfflineLaunchController::metricsUpdated, this, &RuntimeMonitorWidget::updateMetrics);
    connect(&controller, &OfflineLaunchController::threadSnapshotReady, this, &RuntimeMonitorWidget::showSnapshot);
}

void RuntimeMonitorWidget::updateCapture() {
    capture->setEnabled(controller.runtimeMonitorActive() && available && !pending);
    capture->setText(pending ? tr("抓取中…") : tr("抓取快照"));
}

void RuntimeMonitorWidget::phaseChanged() {
    using Phase = OfflineLaunchController::Phase;
    pending = false;
    freshness->stop();
    switch (controller.phase()) {
    case Phase::Idle:
        status->setText(sampled || threads->topLevelItemCount() ? tr("已结束 · 保留最后一次数据") : tr("游戏未运行"));
        break;
    case Phase::Stopping:
        status->setText(tr("正在停止游戏…"));
        break;
    case Phase::Running:
    case Phase::Building:
        if (controller.runtimeMonitorActive()) freshness->start();
        status->setText(controller.runtimeMonitorActive() ? tr("等待 JVM 采样…")
            : tr("当前运行方式不支持监控，请使用「JNI 独立宿主」"));
        break;
    default:
        sampled = false;
        available = true;
        for (auto *value : values) value->setText("—");
        history->clear();
        memory->clear();
        threads->clear();
        search->clear();
        stack->clear();
        summary->setText(tr("抓取后选择线程查看调用栈"));
        status->setText(tr("正在准备游戏…"));
    }
    updateCapture();
}

void RuntimeMonitorWidget::updateMetrics(const QJsonObject &data) {
    if (!controller.runtimeMonitorActive()) return;
    sampled = true;
    freshness->start();
    available = data["jvmti"].toBool();
    const auto number = [&](const char *key) { return data[key].toInteger(-1); };
    const auto count = [&](const char *key) {
        return number(key) < 0 ? QStringLiteral("—") : locale().toString(number(key));
    };
    const auto time = number("uptimeMs");
    const auto seconds = time / 1000;
    status->setText(tr("运行中 · %1:%2:%3").arg(seconds / 3600, 2, 10, QChar('0'))
        .arg(seconds / 60 % 60, 2, 10, QChar('0')).arg(seconds % 60, 2, 10, QChar('0')));
    values[0]->setText(bytes(number("heapUsed")));
    values[1]->setText(count("threads"));
    values[2]->setText(count("loadedClasses"));
    const auto elapsed = number("gcTimeMs") < 0 ? QStringLiteral("—") : count("gcTimeMs") + " ms";
    values[3]->setText(count("gcCount") + " / " + elapsed);
    memory->setText(tr("已提交 %1    ·    最大堆 %2    ·    非堆已用 %3")
        .arg(bytes(number("heapCommitted")), bytes(number("heapMax")), bytes(number("nonHeapUsed"))));
    history->append(time, number("heapUsed"), number("heapCommitted"));
    if (!available) summary->setText(tr("当前 JVM 不支持 JVMTI"));
    updateCapture();
}

void RuntimeMonitorWidget::showSnapshot(const QJsonObject &data) {
    pending = false;
    updateCapture();
    if (data.contains("error")) {
        summary->setText(tr("抓取失败：%1").arg(data["error"].toString()));
        return;
    }
    const auto previous = threads->currentItem() ? threads->currentItem()->text(0) : QString{};
    threads->clear();
    stack->clear();
    const auto list = data["threads"].toArray();
    for (const auto &value : list) {
        const auto thread = value.toObject();
        auto *item = new QTreeWidgetItem(threads, {thread["name"].toString(), thread["state"].toString()});
        item->setToolTip(0, item->text(0).toHtmlEscaped());
        QStringList lines;
        for (const auto &frame : thread["frames"].toArray()) lines.append(frame.toString());
        if (thread["depthLimitReached"].toBool()) lines.append(tr("… 已达到栈深度上限"));
        item->setData(0, Qt::UserRole, lines.empty() ? tr("没有可用的 Java 栈帧") : lines.join('\n'));
        if (item->text(0) == previous) threads->setCurrentItem(item);
    }
    summary->setText(tr("%1 · %2 个线程").arg(QTime::currentTime().toString("HH:mm:ss"))
        .arg(data["total"].toInt()) + (data["truncated"].toBool() ? tr("（仅显示前 %1 个）").arg(list.size()) : QString{}));
    filterThreads();
}

void RuntimeMonitorWidget::filterThreads() {
    const auto query = search->text().trimmed();
    QTreeWidgetItem *first = nullptr;
    for (int i = 0; i < threads->topLevelItemCount(); ++i) {
        auto *item = threads->topLevelItem(i);
        item->setHidden(!item->text(0).contains(query, Qt::CaseInsensitive)
                        && !item->text(1).contains(query, Qt::CaseInsensitive));
        if (!first && !item->isHidden()) first = item;
    }
    if (!threads->currentItem() || threads->currentItem()->isHidden()) threads->setCurrentItem(first);
    stack->setPlaceholderText(!first && threads->topLevelItemCount()
        ? tr("没有匹配的线程") : tr("调用栈（栈顶在前）"));
}
