#include "JvmArgManager/JvmProbe.hpp"
#include "JvmArgManager/JvmArgs.hpp"
#include <QRegularExpression>

JvmProbe JvmProbe::parse(const QByteArray &output) {
    JvmProbe result;
    // HotSpot 8 使用 := 标记改动，新版在末尾追加来源。字符串值可能为空或含空格。
    static const QRegularExpression flag(
        R"(^\s*(\w+)\s+(\w+)\s+:?=\s*(.*?)\s*\{[^{}]*\}(?:\s*\{[^{}]*\})*\s*$)");
    static const QRegularExpression property(R"(^\s{4}([^\s=]+) = ?(.*)$)");
    QString last;
    for (const auto &line : QString::fromLocal8Bit(output).split('\n')) {
        if (auto m = flag.match(line); m.hasMatch()) {
            result.flags.insert(m.captured(2), {m.captured(1), m.captured(3)});
        } else if (auto m = property.match(line); m.hasMatch()) {
            last = m.captured(1);
            result.properties.insert(last, m.captured(2).trimmed());
        } else if (!last.isEmpty() && line.startsWith("        ")) {
            result.properties[last] += '\n' + line.trimmed();
        } else last.clear();
    }
    auto version = result.properties.value("java.version");
    if (version.startsWith("1.")) version.remove(0, 2);
    result.major = version.section(QRegularExpression("[^0-9]"), 0, 0).toInt();
    for (const auto &gc : jvmCollectors)
        if (result.flags.value(QString::fromLatin1(gc.option + 5)).value == "true")
            result.collector = QString::fromLatin1(gc.option);
    return result;
}
