#pragma once

#include <QLocale>
#include <QString>
#include <QtGlobal>
#include <array>
#include <limits>

namespace zml::runtime_monitor {

struct MemoryAxisScale {
    qint64 stepBytes = 1024;
    qint64 maxBytes = 4096;
    int divisions = 4;
};

inline qint64 niceByteStep(qint64 rawStep) {
    rawStep = qMax<qint64>(1, rawStep);
    constexpr std::array<qint64, 20> kMultipliers{
        1, 2, 4, 5, 8, 10, 16, 20, 25, 32,
        40, 50, 64, 80, 100, 128, 160, 200, 256, 512
    };
    constexpr qint64 kMax = std::numeric_limits<qint64>::max();
    qint64 unit = 1;
    while (unit <= kMax / 1024 && rawStep > 512 * unit) {
        unit *= 1024;
    }
    for (qint64 m : kMultipliers) {
        if (m <= kMax / unit && m * unit >= rawStep) {
            return m * unit;
        }
    }
    return unit <= kMax / 1024 ? unit * 1024 : kMax;
}

inline MemoryAxisScale computeMemoryAxisScale(qint64 maxUsed, qint64 maxCommitted, int divisions = 4) {
    divisions = divisions <= 2 ? 2 : 4;
    constexpr qint64 kMax = std::numeric_limits<qint64>::max();
    qint64 usedWithHeadroom = 0;
    if (maxUsed > 0) {
        const qint64 extra = qMax<qint64>(1, maxUsed / 10);
        usedWithHeadroom = maxUsed <= kMax - extra ? maxUsed + extra : kMax;
    }
    const qint64 committed = qMax<qint64>(0, maxCommitted);
    const qint64 target = qMax<qint64>(4096, qMax(committed, usedWithHeadroom));
    const qint64 rawStep = target / divisions + (target % divisions != 0 ? 1 : 0);
    const qint64 step = niceByteStep(rawStep);
    const qint64 maxBytes = step <= kMax / divisions ? step * divisions : kMax;
    return MemoryAxisScale{step, maxBytes, divisions};
}

inline QString formatToolTip(const QString &text) {
    // Qt 富文本会分别换行 CR 和 LF。只对提示框合并 CRLF，保留原文中的空格和空行。
    return QStringLiteral("<span style=\"white-space: pre-wrap\">%1</span>")
        .arg(text.toHtmlEscaped().replace("\r\n", "\n"));
}

inline QString formatMemory(qint64 bytes, const QLocale &locale) {
    if (bytes < 0) return QStringLiteral("—");
    // 小于 1 KiB 时 Qt 会使用区域语言的完整单位名，图表和读数统一使用 B。
    if (bytes < 1024) return locale.toString(bytes) + QStringLiteral(" B");
    return locale.formattedDataSize(bytes, 1);
}

inline QString formatAxisBytes(qint64 bytes, const QLocale &locale = QLocale()) {
    if (bytes <= 0) {
        return QStringLiteral("0");
    }
    constexpr std::array<const char *, 6> kUnits{"B", "KiB", "MiB", "GiB", "TiB", "PiB"};
    int unitIndex = 0;
    double value = static_cast<double>(bytes);
    qint64 unitSize = 1;
    while (unitIndex + 1 < static_cast<int>(kUnits.size()) && value >= 1024.0) {
        value /= 1024.0;
        unitSize *= 1024;
        ++unitIndex;
    }
    const auto number = bytes % unitSize == 0 ? locale.toString(bytes / unitSize) : locale.toString(value, 'f', 1);
    return QStringLiteral("%1 %2").arg(number, QLatin1StringView(kUnits[unitIndex]));
}

inline int chooseTimeTickStepSeconds(qreal plotWidth, qreal labelWidth, int windowSeconds = 60) {
    const qreal minSlot = qMax<qreal>(1.0, labelWidth + 18.0);
    for (int step : {10, 15, 20, 30}) {
        if (windowSeconds % step == 0 && plotWidth >= minSlot * (windowSeconds / step)) {
            return step;
        }
    }
    return 30;
}

} // namespace zml::runtime_monitor
