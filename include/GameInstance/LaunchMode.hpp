#pragma once

#include <QObject>
#include <QString>
#include <optional>

namespace LaunchModes {
Q_NAMESPACE
enum class Backend { Process, Jni };
Q_ENUM_NS(Backend)

struct Choice {
    Backend backend;
    const char *key;
    const char *label;
};

// 配置用固定键，界面顺序不参与持久化。
inline constexpr Choice choices[] = {
    {Backend::Process, "process", QT_TRANSLATE_NOOP("LaunchModes", "独立 JVM")},
    {Backend::Jni, "jni", QT_TRANSLATE_NOOP("LaunchModes", "JNI 独立宿主")},
};

inline std::optional<Backend> parse(const QString &key) {
    for (const auto &choice : choices)
        if (key == QLatin1StringView(choice.key)) return choice.backend;
    return {};
}

// 旧实验配置把采集阶段写进了运行方式。仅恢复其进程选择，避免影响其他目录的开关。
inline QString migrateKey(const QString &key) {
    if (key == "native-jni" || key == "native-jni-build") return QStringLiteral("jni");
    if (key == "native-process" || key == "native-process-build") return QStringLiteral("process");
    return key;
}
}
