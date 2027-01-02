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
    // 只检查指定的 Java 目录，不会意外选中某个子目录中的运行时。
    static std::optional<jvmInfo> inspect(const QDir &home);
    // 必须由同一安装提供 Native Image 编译器和采集 Agent，不查找 PATH。
    static QString nativeImageBuilder(const QDir &home);
    static void merge(QList<jvmInfo> &runtimes, const QList<jvmInfo> &found);

    // 解析 Java 版本字符串的主版本号（如 "1.8.0_402" -> 8，"21.0.2" -> 21）。无效返回 0。
    [[nodiscard]] static int parseMajorVersion(const QString &version);
    [[nodiscard]] static QString canonicalArch(QString arch);
    // 读取 release 文件中的 OS_ARCH 并规范化（x86_64 / aarch64 / x86 / ...）。
    [[nodiscard]] static QString readOsArch(const QDir &javaHome);
    // 按要求和架构筛选，优先最小的兼容主版本，同主版本选更高补丁版。
    [[nodiscard]] static std::optional<jvmInfo>
    selectBest(const QList<jvmInfo> &candidates, const JavaRequirement &requirement,
               const QString &targetArch = QSysInfo::currentCpuArchitecture());
};

// 在调用线程保存候选快照。仅在镜像需要构建时，才在准备线程检查工具链。
class GraalVMSearch {
public:
    GraalVMSearch(const AppContext &context, const QString &instanceJava);
    [[nodiscard]] std::optional<jvmInfo> find(const JavaRequirement &requirement) const;
private:
    QStringList preferred;
    QList<jvmInfo> candidates;
    QString architecture;
    bool scan;
};
