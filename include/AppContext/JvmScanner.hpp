#pragma once

#include "AppContext/AppContext.hpp"
#include <QStringList>
#include <QSysInfo>
#include <optional>

class JvmScanner {
public:
    static QStringList defaultSearchPaths();
    // 检查各目录本身及其直接子目录，不递归、不运行 Java。
    // 只返回包含可执行 bin/java 和有效 release 版本信息的安装，按真实路径去重。
    static QList<jvmInfo> scan(const QStringList &searchPaths = defaultSearchPaths());

    // 解析 Java 版本字符串的主版本号（如 "1.8.0_402" -> 8，"21.0.2" -> 21）。无效返回 0。
    [[nodiscard]] static int parseMajorVersion(const QString &version);
    // 读取 release 文件中的 OS_ARCH 并规范化（x86_64 / aarch64 / x86 / ...）。
    [[nodiscard]] static QString readOsArch(const QDir &javaHome);
    // 按所需最低 Java 主版本与目标架构择优选择最匹配的可用 Java：
    // 优先精确匹配 requiredMajor，其次选择 >= requiredMajor 中最接近的主版本，同主版本选更高补丁版。
    [[nodiscard]] static std::optional<jvmInfo>
    selectBest(const QList<jvmInfo> &candidates, int requiredMajor,
               const QString &targetArch = QSysInfo::currentCpuArchitecture());
};
