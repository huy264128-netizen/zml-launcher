#include "LauncherSpacing_p.hpp"
#include "Gui/RuntimeMonitorWidget.hpp"
#include "Gui/ThemeColors.hpp"
#include "GameRunner/OfflineLaunchController.hpp"
#include "RuntimeMonitorScale_p.hpp"
#include "../Render/CardBackdrop_p.hpp"

#include <QCoreApplication>
#include <QDateTime>
#include <QFontDatabase>
#include <QGridLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QLinearGradient>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSplitter>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>
#include <optional>

namespace {
QString threadStateLabel(const QString &state) {
    if (state == "RUNNABLE") return RuntimeMonitorWidget::tr("可运行");
    if (state == "BLOCKED") return RuntimeMonitorWidget::tr("等待获取锁");
    if (state == "WAITING") return RuntimeMonitorWidget::tr("等待中");
    if (state == "TIMED_WAITING") return RuntimeMonitorWidget::tr("限时等待");
    if (state == "TERMINATED") return RuntimeMonitorWidget::tr("已结束");
    return RuntimeMonitorWidget::tr("状态未知");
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

// 横轴使用 JVM 的运行时间（固定 60 秒窗口），采样停顿时不补造数据。
class HeapHistory final : public QWidget {
  Q_DECLARE_TR_FUNCTIONS(HeapHistory)
    static constexpr qint64 kWindowMs = 60000;
    static constexpr qint64 kMaxGapMs = 3000;
    struct Sample { qint64 time, used, committed; };
    QList<Sample> samples;
    std::optional<QPointF> hoverPos;

    static QColor mixColor(QColor a, QColor b, float ratio) {
        return QColor::fromRgbF(std::lerp(a.redF(), b.redF(), ratio),
                                std::lerp(a.greenF(), b.greenF(), ratio),
                                std::lerp(a.blueF(), b.blueF(), ratio));
    }

    static qreal snap(qreal v) {
        return std::floor(v) + 0.5;
    }

public:
    HeapHistory() {
        setObjectName(QStringLiteral("runtimeHeapHistory"));
        setMinimumHeight(118);
        setMaximumHeight(178);
        setMouseTracking(true);
        setAccessibleName(tr("最近 60 秒的堆内存使用量"));
    }

    void clear() {
        samples.clear();
        hoverPos.reset();
        update();
    }

    void append(qint64 time, qint64 used, qint64 committed) {
        if (time < 0 || used < 0) return;
        if (!samples.isEmpty() && time < samples.last().time) return;
        samples.append(Sample{time, used, committed});
        while (samples.size() > 61 || time - samples.first().time > kWindowMs)
            samples.removeFirst();
        update();
    }

protected:
    void mouseMoveEvent(QMouseEvent *event) override {
        hoverPos = event->position();
        if (!samples.isEmpty()) update();
    }

    void leaveEvent(QEvent *) override {
        if (hoverPos.has_value()) {
            hoverPos.reset();
            update();
        }
    }

    void paintEvent(QPaintEvent *) override {
        using namespace zml::runtime_monitor;

        QPainter p(this);
        const QColor baseColor = palette().color(QPalette::Base);
        const QColor inkColor = palette().color(QPalette::Text);
        const auto *theme = ThemeColors::current();
        const QColor usedColor = theme ? theme->graphUsed : palette().color(QPalette::Highlight);
        const bool dark = baseColor.lightness() < inkColor.lightness();

        const QColor borderColor = theme ? theme->graphBorder : mixColor(baseColor, inkColor, dark ? 0.24f : 0.16f);
        const QColor gridColor = theme ? theme->graphGrid : mixColor(baseColor, inkColor, dark ? 0.16f : 0.10f);
        const QColor axisColor = theme ? theme->graphAxis : mixColor(baseColor, inkColor, dark ? 0.34f : 0.26f);
        const QColor labelColor = theme ? theme->graphLabel : mixColor(baseColor, inkColor, 0.67f);
        const QColor committedColor = theme ? theme->graphCommitted : mixColor(baseColor, inkColor, dark ? 0.52f : 0.45f);
        const QColor crosshairColor = theme ? theme->graphCrosshair : mixColor(baseColor, inkColor, dark ? 0.45f : 0.38f);

        // 圆角外框背景
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(QPen(borderColor, 1.0));
        p.setBrush(zml::render::cardTint(baseColor));
        p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 7.0, 7.0);

        // 标尺字体
        QFont axisFont = font();
        if (axisFont.pointSizeF() > 0.0) {
            axisFont.setPointSizeF(qMax<qreal>(8.0, axisFont.pointSizeF() - 1.5));
        } else if (axisFont.pixelSize() > 0) {
            axisFont.setPixelSize(qMax(10, axisFont.pixelSize() - 2));
        }
        p.setFont(axisFont);
        const QFontMetricsF axisFm(axisFont);

        constexpr qreal kTopPad = 6.0;
        constexpr qreal kHeaderGap = 8.0;
        constexpr qreal kTickLen = 4.0;
        constexpr qreal kLabelGap = 3.0;
        constexpr qreal kBottomPad = 6.0;
        constexpr qreal kLeftPad = 8.0;
        constexpr qreal kLeftLabelGap = 6.0;
        constexpr qreal kRightPad = 12.0;

        const qreal headerBottom = kTopPad + axisFm.height();
        const qreal plotTop = std::ceil(headerBottom + kHeaderGap);
        const qreal plotBottom = std::floor(height() - (kTickLen + kLabelGap + axisFm.height() + kBottomPad));
        const qreal plotRight = std::floor(width() - kRightPad);
        const qreal availableHeight = qMax<qreal>(1.0, plotBottom - plotTop);

        const int yDivisions = (availableHeight / 4.0 < axisFm.height() + 4.0) ? 2 : 4;

        qint64 maxUsed = 0;
        qint64 maxCommitted = 0;
        for (const auto &s : samples) {
            maxUsed = qMax(maxUsed, s.used);
            if (s.committed > 0) maxCommitted = qMax(maxCommitted, s.committed);
        }
        const MemoryAxisScale yScale = computeMemoryAxisScale(maxUsed, maxCommitted, yDivisions);

        // 纵轴标签宽度预留（无数据时按 "512 MiB" 占位，避免首帧到来时左右跳动）
        qreal maxLabelWidth = axisFm.horizontalAdvance(QStringLiteral("512 MiB"));
        QStringList yLabels;
        yLabels.reserve(yScale.divisions + 1);
        for (int i = 0; i <= yScale.divisions; ++i) {
            const QString text = samples.empty()
                ? (i == 0 ? QStringLiteral("0") : QString())
                : formatAxisBytes(yScale.stepBytes * i, locale());
            yLabels.append(text);
            if (!text.isEmpty()) {
                maxLabelWidth = qMax(maxLabelWidth, axisFm.horizontalAdvance(text));
            }
        }

        const qreal plotLeft = std::ceil(kLeftPad + maxLabelWidth + kLeftLabelGap + kTickLen);
        if (plotRight <= plotLeft + 10.0 || plotBottom <= plotTop + 10.0) return;

        const QRectF area(QPointF(plotLeft, plotTop), QPointF(plotRight, plotBottom));
        const qreal xLeftSnap = snap(area.left());
        const qreal xRightSnap = snap(area.right());
        const qreal yBottomSnap = snap(area.bottom());

        // 关闭抗锯齿绘制半像素对齐的网格、坐标轴、刻度线和标签
        p.setRenderHint(QPainter::Antialiasing, false);

        QPen gridPen(gridColor, 1.0, Qt::DashLine);
        p.setPen(gridPen);
        for (int i = 1; i <= yScale.divisions; ++i) {
            const qreal y = snap(area.bottom() - area.height() * i / yScale.divisions);
            p.drawLine(QPointF(xLeftSnap, y), QPointF(xRightSnap, y));
        }

        const qreal timeLabelWidth = axisFm.horizontalAdvance(QStringLiteral("-60s"));
        const int xStepSec = chooseTimeTickStepSeconds(area.width(), timeLabelWidth, static_cast<int>(kWindowMs / 1000));
        for (int sec = xStepSec; sec < 60; sec += xStepSec) {
            const qreal x = snap(area.right() - area.width() * sec / 60.0);
            p.drawLine(QPointF(x, snap(area.top())), QPointF(x, yBottomSnap));
        }

        // 主坐标轴线
        p.setPen(QPen(axisColor, 1.0, Qt::SolidLine));
        p.drawLine(QPointF(xLeftSnap, snap(area.top())), QPointF(xLeftSnap, yBottomSnap));
        p.drawLine(QPointF(xLeftSnap, yBottomSnap), QPointF(xRightSnap, yBottomSnap));

        // 纵轴刻度线与标签
        for (int i = 0; i <= yScale.divisions; ++i) {
            const qreal y = snap(area.bottom() - area.height() * i / yScale.divisions);
            p.setPen(QPen(axisColor, 1.0, Qt::SolidLine));
            p.drawLine(QPointF(xLeftSnap - kTickLen, y), QPointF(xLeftSnap, y));
            if (!yLabels[i].isEmpty()) {
                p.setPen(labelColor);
                const QRectF labelRect(kLeftPad, y - axisFm.height() / 2.0,
                                       area.left() - kTickLen - kLeftLabelGap - kLeftPad, axisFm.height());
                p.drawText(labelRect, Qt::AlignRight | Qt::AlignVCenter, yLabels[i]);
            }
        }

        // 横轴刻度线与标签（-60s 左对齐、中间居中、0s 右对齐）
        const qreal xLabelTop = area.bottom() + kTickLen + kLabelGap;
        for (int sec = 0; sec <= 60; sec += xStepSec) {
            const qreal x = snap(area.right() - area.width() * sec / 60.0);
            p.setPen(QPen(axisColor, 1.0, Qt::SolidLine));
            p.drawLine(QPointF(x, yBottomSnap), QPointF(x, yBottomSnap + kTickLen));

            const QString text = sec == 0 ? QStringLiteral("0s") : QStringLiteral("-%1s").arg(sec);
            const qreal tw = axisFm.horizontalAdvance(text) + 4.0;
            QRectF labelRect;
            Qt::Alignment align = Qt::AlignHCenter | Qt::AlignTop;
            if (sec == 60) {
                labelRect = QRectF(area.left(), xLabelTop, tw, axisFm.height());
                align = Qt::AlignLeft | Qt::AlignTop;
            } else if (sec == 0) {
                labelRect = QRectF(area.right() - tw, xLabelTop, tw, axisFm.height());
                align = Qt::AlignRight | Qt::AlignTop;
            } else {
                labelRect = QRectF(x - tw / 2.0, xLabelTop, tw, axisFm.height());
            }
            p.setPen(labelColor);
            p.drawText(labelRect, align, text);
        }

        // 顶部图例（右侧）
        const QString usedLegend = tr("已用");
        const QString committedLegend = tr("已分配");
        constexpr qreal kSwatchW = 14.0;
        constexpr qreal kSwatchGap = 4.0;
        constexpr qreal kLegendGap = 12.0;
        const qreal headerCenterY = kTopPad + axisFm.height() / 2.0;
        const qreal committedLegendW = kSwatchW + kSwatchGap + axisFm.horizontalAdvance(committedLegend);
        const qreal usedLegendW = kSwatchW + kSwatchGap + axisFm.horizontalAdvance(usedLegend);
        const qreal legendTotalW = usedLegendW + kLegendGap + committedLegendW;
        qreal lx = plotRight - legendTotalW;

        p.setPen(QPen(usedColor, 2.0, Qt::SolidLine));
        p.drawLine(QPointF(lx, snap(headerCenterY)), QPointF(lx + kSwatchW, snap(headerCenterY)));
        p.setPen(labelColor);
        p.drawText(QRectF(lx + kSwatchW + kSwatchGap, kTopPad, axisFm.horizontalAdvance(usedLegend) + 2.0, axisFm.height()),
                   Qt::AlignLeft | Qt::AlignVCenter, usedLegend);
        lx += usedLegendW + kLegendGap;

        p.setPen(QPen(committedColor, 1.5, Qt::DashLine));
        p.drawLine(QPointF(lx, snap(headerCenterY)), QPointF(lx + kSwatchW, snap(headerCenterY)));
        p.setPen(labelColor);
        p.drawText(QRectF(lx + kSwatchW + kSwatchGap, kTopPad, axisFm.horizontalAdvance(committedLegend) + 2.0, axisFm.height()),
                   Qt::AlignLeft | Qt::AlignVCenter, committedLegend);

        const qreal titleMaxW = qMax<qreal>(0.0, plotRight - legendTotalW - 10.0 - plotLeft);
        const auto drawHeaderTitle = [&](const QString &title, const QColor &color) {
            if (titleMaxW <= 0.0) return;
            p.setPen(color);
            const QString elided = axisFm.elidedText(title, Qt::ElideRight, titleMaxW);
            p.drawText(QRectF(plotLeft, kTopPad, titleMaxW, axisFm.height()),
                       Qt::AlignLeft | Qt::AlignVCenter, elided);
        };

        if (samples.empty()) {
            drawHeaderTitle(tr("堆内存 · 最近 60 秒"), labelColor);
            p.setFont(font());
            p.setPen(labelColor);
            p.drawText(area, Qt::AlignCenter, tr("等待堆内存数据"));
            return;
        }

        const qint64 end = samples.last().time;
        const auto mapX = [&](qint64 t) {
            const qint64 age = std::clamp<qint64>(end - t, 0, kWindowMs);
            return area.right() - area.width() * static_cast<qreal>(age) / static_cast<qreal>(kWindowMs);
        };
        const auto mapY = [&](qint64 v) {
            const qreal ratio = yScale.maxBytes > 0
                ? std::clamp<qreal>(static_cast<qreal>(v) / static_cast<qreal>(yScale.maxBytes), 0.0, 1.0)
                : 0.0;
            return area.bottom() - area.height() * ratio;
        };

        // 绘图区域内开启抗锯齿绘制参考线、渐变面积与折线
        p.save();
        p.setClipRect(area.adjusted(-1.0, -4.0, 4.0, 1.0));
        p.setRenderHint(QPainter::Antialiasing, true);

        // 1. 已提交堆虚线参考线
        p.setPen(QPen(committedColor, 1.25, Qt::DashLine));
        p.setBrush(Qt::NoBrush);
        QPointF prevCommitted;
        qint64 lastCommittedTime = -1;
        for (const auto &s : samples) {
            if (s.committed < 0) {
                lastCommittedTime = -1;
                continue;
            }
            const QPointF pt(mapX(s.time), mapY(s.committed));
            if (lastCommittedTime >= 0 && s.time - lastCommittedTime <= kMaxGapMs) {
                p.drawLine(prevCommitted, pt);
            } else {
                p.drawPoint(pt);
            }
            prevCommitted = pt;
            lastCommittedTime = s.time;
        }

        // 2. 已用堆分段渐变填充与折线
        QLinearGradient fillGrad(0.0, area.top(), 0.0, area.bottom());
        QColor topFill = usedColor;
        topFill.setAlphaF(0.15);
        QColor bottomFill = usedColor;
        bottomFill.setAlphaF(0.0);
        fillGrad.setColorAt(0.0, topFill);
        fillGrad.setColorAt(1.0, bottomFill);

        QVector<QPointF> segment;
        const auto flushSegment = [&] {
            if (segment.size() >= 2) {
                QPainterPath areaPath;
                areaPath.moveTo(segment.first().x(), area.bottom());
                for (const auto &pt : segment) areaPath.lineTo(pt);
                areaPath.lineTo(segment.last().x(), area.bottom());
                areaPath.closeSubpath();
                p.fillPath(areaPath, fillGrad);

                QPainterPath linePath;
                linePath.moveTo(segment.first());
                for (qsizetype k = 1; k < segment.size(); ++k) linePath.lineTo(segment[k]);
                p.setPen(QPen(usedColor, 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                p.setBrush(Qt::NoBrush);
                p.drawPath(linePath);
            } else if (segment.size() == 1) {
                p.setPen(QPen(usedColor, 2.0, Qt::SolidLine, Qt::RoundCap));
                p.drawPoint(segment.first());
            }
            segment.clear();
        };

        qint64 lastUsedTime = -1;
        for (const auto &s : samples) {
            if (lastUsedTime >= 0 && s.time - lastUsedTime > kMaxGapMs) {
                flushSegment();
            }
            segment.append(QPointF(mapX(s.time), mapY(s.used)));
            lastUsedTime = s.time;
        }
        const QPointF latestPoint = segment.last();
        flushSegment();

        // 最新采样点实心圆点
        p.setPen(Qt::NoPen);
        p.setBrush(usedColor);
        p.drawEllipse(latestPoint, 3.0, 3.0);

        // 3. 交互式悬停十字标尺
        const Sample *hovered = nullptr;
        QPointF hoveredPt;
        if (hoverPos.has_value() && area.adjusted(-4.0, -4.0, 4.0, 4.0).contains(*hoverPos)) {
            qreal bestDist = 28.0;
            for (const auto &s : samples) {
                const qreal x = mapX(s.time);
                const qreal dist = std::abs(x - hoverPos->x());
                if (dist <= bestDist) {
                    bestDist = dist;
                    hovered = &s;
                    hoveredPt = QPointF(x, mapY(s.used));
                }
            }
        }

        if (hovered) {
            p.setRenderHint(QPainter::Antialiasing, false);
            p.setPen(QPen(crosshairColor, 1.0, Qt::DashLine));
            const qreal hx = snap(hoveredPt.x());
            const qreal hy = snap(hoveredPt.y());
            p.drawLine(QPointF(hx, snap(area.top())), QPointF(hx, yBottomSnap));
            p.drawLine(QPointF(xLeftSnap, hy), QPointF(hx, hy));

            p.setRenderHint(QPainter::Antialiasing, true);
            p.setPen(QPen(baseColor, 1.5));
            p.setBrush(usedColor);
            p.drawEllipse(hoveredPt, 4.0, 4.0);
        }
        p.restore();

        // 顶部左侧标题/悬停读数
        if (hovered) {
            const qint64 ageSec = std::lround(std::clamp<qint64>(end - hovered->time, 0, kWindowMs) / 1000.0);
            const QString timeStr = ageSec == 0 ? QStringLiteral("0s") : QStringLiteral("-%1s").arg(ageSec);
            QString readout = tr("%1 · 已用 %2").arg(timeStr, formatMemory(hovered->used, locale()));
            if (hovered->committed >= 0) {
                readout += tr(" · 已分配 %1").arg(formatMemory(hovered->committed, locale()));
            }
            drawHeaderTitle(readout, inkColor);
        } else {
            drawHeaderTitle(tr("堆内存 · 最近 60 秒"), labelColor);
        }
    }
};

RuntimeMonitorWidget::RuntimeMonitorWidget(OfflineLaunchController &source, QWidget *parent)
    : QWidget(parent), controller(source) {
    setObjectName("homeRuntimeMonitor");
    // 给换行的指标标题、图表和线程操作留出空间。
    setMinimumHeight(410);
    auto *layout = new QVBoxLayout(this);
    layout->setSpacing(LauncherSpacing::gap);
    auto *head = new QHBoxLayout;
    head->addWidget(label(tr("Java 虚拟机监控"), true));
    status = label(tr("在「启动设置」选择「ZML Host」并关闭 GraalVM，启动游戏后即可查看。"));
    status->setObjectName("runtimeStatus");
    status->setWordWrap(true);
    head->addStretch();
    head->addWidget(status);
    layout->addLayout(head);

    auto *stats = new QGridLayout;
    const QStringList titles{tr("已用堆内存"), tr("活动线程"), tr("已加载类"), tr("垃圾回收次数 / 总耗时")};
    for (int i = 0; i < titles.size(); ++i) {
        auto *caption = label(titles[i]);
        caption->setWordWrap(true);
        stats->addWidget(caption, 0, i);
        values[i] = label("—", true);
        if (i == 3) values[i]->setWordWrap(true);
        stats->addWidget(values[i], 1, i);
        stats->setColumnStretch(i, i == 3 ? 3 : 2);
    }
    values[0]->setObjectName("runtimeHeapUsed");
    layout->addLayout(stats);
    history = new HeapHistory;
    layout->addWidget(history, 1);
    memory = label({});
    memory->setWordWrap(true);
    memory->hide();
    layout->addWidget(memory);

    auto *bar = new QHBoxLayout;
    bar->addWidget(label(tr("线程快照"), true));
    summary = label(tr("选择线程查看调用栈"));
    summary->setWordWrap(true);
    search = new QLineEdit;
    search->setPlaceholderText(tr("筛选线程名或状态"));
    search->setAccessibleName(search->placeholderText());
    search->setToolTip(search->placeholderText());
    search->setClearButtonEnabled(true);
    search->setObjectName("runtimeThreadSearch");
    bar->addWidget(search, 1);
    capture = new QPushButton(tr("获取线程快照"));
    capture->setToolTip(tr("记录此刻各线程的状态和调用栈，方便排查卡顿。游戏可能短暂停顿。"));
    capture->setObjectName("runtimeCapture");
    capture->setEnabled(false);
    bar->addWidget(capture);
    layout->addLayout(bar);
    layout->addWidget(summary);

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
    split->setSizes({380, 360});
    layout->addWidget(split, 2);

    freshness = new QTimer(this);
    freshness->setSingleShot(true);
    freshness->setInterval(5000);
    connect(freshness, &QTimer::timeout, this, [this] {
        status->setText(sampled ? tr("监控已暂停，当前显示上次数据") : tr("暂未收到 Java 运行数据"));
    });

    connect(threads, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem *item) {
        stack->setPlainText(item ? item->data(0, Qt::UserRole).toString() : QString{});
    });
    connect(search, &QLineEdit::textChanged, this, &RuntimeMonitorWidget::filterThreads);
    connect(capture, &QPushButton::clicked, this, [this] {
        pending = controller.requestThreadSnapshot();
        if (!pending) summary->setText(tr("未能获取线程快照，请稍后重试"));
        updateCapture();
    });
    connect(&controller, &OfflineLaunchController::phaseChanged, this, &RuntimeMonitorWidget::phaseChanged);
    connect(&controller, &OfflineLaunchController::metricsUpdated, this, &RuntimeMonitorWidget::updateMetrics);
    connect(&controller, &OfflineLaunchController::threadSnapshotReady, this, &RuntimeMonitorWidget::showSnapshot);
}

void RuntimeMonitorWidget::updateCapture() {
    capture->setEnabled(controller.runtimeMonitorActive() && available && !pending);
    capture->setText(pending ? tr("正在获取…") : tr("获取线程快照"));
}

void RuntimeMonitorWidget::phaseChanged() {
    using Phase = OfflineLaunchController::Phase;
    pending = false;
    freshness->stop();
    switch (controller.phase()) {
    case Phase::Idle:
        status->setText(sampled || threads->topLevelItemCount() ? tr("游戏已退出") : tr("游戏未运行"));
        break;
    case Phase::Stopping:
        status->setText(tr("正在停止游戏…"));
        break;
    case Phase::Running:
    case Phase::Building:
        if (controller.runtimeMonitorActive()) freshness->start();
        status->setText(controller.runtimeMonitorActive() ? tr("等待 Java 运行数据…")
            : tr("要查看 Java 运行数据，请关闭 GraalVM，改用「ZML Host」重新启动游戏。"));
        break;
    default:
        sampled = false;
        available = true;
        for (auto *value : values) value->setText("—");
        history->clear();
        memory->hide();
        threads->clear();
        search->clear();
        stack->clear();
        summary->setText(tr("选择线程查看调用栈"));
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
    const auto bytes = [&](const char *key) { return zml::runtime_monitor::formatMemory(number(key), locale()); };
    values[0]->setText(bytes("heapUsed"));
    values[1]->setText(count("threads"));
    values[2]->setText(count("loadedClasses"));
    const auto elapsed = number("gcTimeMs") < 0 ? QStringLiteral("—") : count("gcTimeMs") + " ms";
    values[3]->setText(count("gcCount") + " / " + elapsed);
    memory->setText(tr("已分配堆内存 %1    ·    堆内存上限 %2    ·    已用非堆内存 %3")
        .arg(bytes("heapCommitted"), bytes("heapMax"), bytes("nonHeapUsed")));
    memory->show();
    history->append(time, number("heapUsed"), number("heapCommitted"));
    if (!available) summary->setText(tr("当前 Java 不支持获取线程快照（缺少 JVMTI）"));
    updateCapture();
}

void RuntimeMonitorWidget::showSnapshot(const QJsonObject &data) {
    pending = false;
    updateCapture();
    if (data.contains("error")) {
        summary->setText(tr("获取线程快照失败。%1").arg(data["error"].toString()));
        return;
    }
    const auto previous = threads->currentItem() ? threads->currentItem()->text(0) : QString{};
    threads->clear();
    stack->clear();
    const auto list = data["threads"].toArray();
    for (const auto &value : list) {
        const auto thread = value.toObject();
        const auto state = thread["state"].toString();
        auto *item = new QTreeWidgetItem(threads, {thread["name"].toString(), threadStateLabel(state)});
        item->setToolTip(0, zml::runtime_monitor::formatToolTip(item->text(0)));
        item->setData(1, Qt::UserRole, state);
        item->setToolTip(1, state.toHtmlEscaped());
        QStringList lines;
        for (const auto &frame : thread["frames"].toArray()) lines.append(frame.toString());
        if (thread["depthLimitReached"].toBool()) lines.append(tr("… 调用栈过长，后续内容已省略"));
        item->setData(0, Qt::UserRole, lines.empty() ? tr("此线程没有可显示的 Java 调用记录") : lines.join('\n'));
        if (item->text(0) == previous) threads->setCurrentItem(item);
    }
    auto text = tr("%1 · %2 个线程").arg(QTime::currentTime().toString("HH:mm:ss"), locale().toString(data["total"].toInteger()));
    if (data["truncated"].toBool()) text += tr("（仅显示前 %1 个）").arg(locale().toString(list.size()));
    summary->setText(text);
    filterThreads();
}

void RuntimeMonitorWidget::filterThreads() {
    const auto query = search->text().trimmed();
    QTreeWidgetItem *first = nullptr;
    for (int i = 0; i < threads->topLevelItemCount(); ++i) {
        auto *item = threads->topLevelItem(i);
        item->setHidden(!item->text(0).contains(query, Qt::CaseInsensitive)
                        && !item->text(1).contains(query, Qt::CaseInsensitive)
                        && !item->data(1, Qt::UserRole).toString().contains(query, Qt::CaseInsensitive));
        if (!first && !item->isHidden()) first = item;
    }
    if (!threads->currentItem() || threads->currentItem()->isHidden()) threads->setCurrentItem(first);
    stack->setPlaceholderText(!first && threads->topLevelItemCount()
        ? tr("没有匹配的线程") : tr("调用栈（栈顶在前）"));
}
