#pragma once
#include "JvmArgManager/JvmArgParser.hpp"
#include <QRegularExpression>
#include <limits>

namespace JvmEditor {
inline constexpr qint64 mib = 1024 * 1024;
inline bool collectorOption(const QString &token) {
    for (const auto &entry : jvmCollectors)
        if (token == QLatin1StringView(entry.option)) return true;
    return false;
}
inline QString keyFor(const JvmArg &arg) {
    return collectorOption(arg.argContent.first()) ? QStringLiteral("gc") : arg.identity;
}
inline QString flagKey(const QString &name) {
    if (collectorOption("-XX:+" + name)) return "gc";
    return parseJvmArgList({"-XX:" + name + "="}).first().identity;
}
inline QString valueOf(const QString &token) {
    if (token.startsWith("-XX:+")) return "true";
    if (token.startsWith("-XX:-")) return "false";
    if (token.startsWith("-Xm") || token.startsWith("-Xss")) return token.mid(4);
    return token.section('=', 1);
}
inline qint64 sizeBytes(const QString &token) {
    static const QRegularExpression size(QStringLiteral("^([0-9]+)([kKmMgGtT]?)$"));
    const auto match = size.match(valueOf(token));
    const auto value = match.captured(1).toLongLong();
    const auto unit = match.captured(2).toLower();
    const qint64 factor = unit == "t" ? mib * mib : unit == "g" ? 1024 * mib :
                          unit == "m" ? mib : unit == "k" || token.startsWith("-XX:ThreadStackSize=") ? 1024 : 1;
    return value > 0 && value <= std::numeric_limits<qint64>::max() / factor ? value * factor : 0;
}
}
