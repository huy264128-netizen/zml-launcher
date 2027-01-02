#include "AppContext/JvmScanner.hpp"

#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSet>
#include <algorithm>
#include <limits>

namespace {
QString pathIdentity(const QString &path) {
    const QFileInfo info(path);
    QString result = info.canonicalFilePath();
    if (result.isEmpty())
        result = info.absoluteFilePath();
    result = QDir::cleanPath(result);
#ifdef Q_OS_WIN
    result = result.toCaseFolded();
#endif
    return result;
}

QString releaseValue(const QByteArray &contents, const QByteArray &key) {
    for (const auto &line : contents.split('\n')) {
        const auto trimmed = line.trimmed();
        if (!trimmed.startsWith(key + '='))
            continue;
        auto value = trimmed.mid(key.size() + 1).trimmed();
        if (value.size() >= 2 && value.startsWith('"') && value.endsWith('"'))
            value = value.mid(1, value.size() - 2);
        return QString::fromUtf8(value);
    }
    return {};
}

}

QString JvmScanner::canonicalArch(QString arch) {
    arch = arch.trimmed().toLower();
    if (arch == "amd64" || arch == "x64")
        return QStringLiteral("x86_64");
    if (arch == "arm64")
        return QStringLiteral("aarch64");
    if (arch == "i386" || arch == "i486" || arch == "i586" || arch == "i686")
        return QStringLiteral("x86");
    return arch;
}

namespace {
QList<int> versionParts(const QString &version) {
    QList<int> parts;
    static const QRegularExpression number(QStringLiteral("(\\d+)"));
    auto it = number.globalMatch(version);
    while (it.hasNext())
        parts.append(it.next().captured(1).toInt());
    return parts;
}

bool versionGreater(const QString &lhs, const QString &rhs) {
    const auto a = versionParts(lhs);
    const auto b = versionParts(rhs);
    const auto n = std::max(a.size(), b.size());
    for (qsizetype i = 0; i < n; ++i) {
        const int av = i < a.size() ? a[i] : 0;
        const int bv = i < b.size() ? b[i] : 0;
        if (av != bv)
            return av > bv;
    }
    return false;
}
}

QStringList JvmScanner::defaultSearchPaths() {
#ifdef Q_OS_WIN
    QStringList paths;
    for (const auto &variable : {"ProgramFiles", "ProgramW6432", "ProgramFiles(x86)"}) {
        const auto base = qEnvironmentVariable(variable);
        if (base.isEmpty())
            continue;
        for (const auto &vendor : {"Java", "Eclipse Adoptium", "Microsoft",
                                   "Amazon Corretto", "Zulu", "BellSoft", "Semeru", "GraalVM"})
            paths.append(QDir(base).filePath(QString::fromLatin1(vendor)));
    }
    paths.removeDuplicates();
    return paths;
#else
    return {QStringLiteral("/usr/lib/jvm"), QStringLiteral("/usr/lib64/jvm"),
            QStringLiteral("/usr/java"), QStringLiteral("/opt/java"), QStringLiteral("/opt/graalvm")};
#endif
}

std::optional<jvmInfo> JvmScanner::inspect(const QDir &candidate) {
    const auto canonical = candidate.canonicalPath();
    if (canonical.isEmpty()) return {};
    const QDir home(canonical);
#ifdef Q_OS_WIN
    const QFileInfo java(home.filePath(QStringLiteral("bin/java.exe")));
#else
    const QFileInfo java(home.filePath(QStringLiteral("bin/java")));
#endif
    if (!java.isFile() || !java.isExecutable()) return {};
    QFile release(home.filePath(QStringLiteral("release")));
    if (!release.open(QIODevice::ReadOnly)) return {};
    const auto contents = release.read(64 * 1024);
    const auto version = releaseValue(contents, "JAVA_VERSION");
    if (!parseMajorVersion(version)) return {};
    const auto vendor = releaseValue(contents, "IMPLEMENTOR");
    return jvmInfo{home, version, vendor.isEmpty() ? home.dirName() : vendor + ' ' + version};
}

QString JvmScanner::nativeImageBuilder(const QDir &home) {
#ifdef Q_OS_WIN
    const QStringList programs{"bin/native-image.exe", "lib/svm/bin/native-image.exe"};
    const QString agent = QStringLiteral("bin/native-image-agent.dll");
#else
    const QStringList programs{"bin/native-image"};
    const QString agent = QStringLiteral("lib/libnative-image-agent.so");
#endif
    if (!QFileInfo(home.filePath(agent)).isFile()) return {};
    for (const auto &program : programs) {
        const QFileInfo executable(home.filePath(program));
        if (executable.isFile() && executable.isExecutable()) return executable.absoluteFilePath();
    }
    return {};
}

QList<jvmInfo> JvmScanner::scan(const QStringList &searchPaths) {
    QList<jvmInfo> result;
    QSet<QString> visited;
    const auto visit = [&](const QDir &candidate) {
        const auto key = pathIdentity(candidate.absolutePath());
        if (visited.contains(key)) return;
        visited.insert(key);
        if (auto runtime = inspect(candidate)) result.append(std::move(*runtime));
    };

    for (const auto &path : searchPaths) {
        // 空目录不能意外解释为当前工作目录。
        if (path.isEmpty())
            continue;
        const QDir root(path);
        if (!root.exists())
            continue;
        visit(root);
        const auto children = root.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot,
                                                  QDir::Name);
        for (const auto &child : children)
            visit(QDir(child.absoluteFilePath()));
    }
    return result;
}

int JvmScanner::parseMajorVersion(const QString &version) {
    static const QRegularExpression pattern(QStringLiteral("^(?:1\\.)?(\\d+)"));
    const auto match = pattern.match(version.trimmed());
    return match.hasMatch() ? match.captured(1).toInt() : 0;
}

QString JvmScanner::readOsArch(const QDir &javaHome) {
    QFile release(javaHome.filePath(QStringLiteral("release")));
    if (!release.open(QIODevice::ReadOnly))
        return {};
    const auto contents = release.read(64 * 1024);
    const auto raw = releaseValue(contents, "OS_ARCH");
    return raw.isEmpty() ? QString{} : canonicalArch(raw);
}

std::optional<jvmInfo> JvmScanner::selectBest(const QList<jvmInfo> &candidates,
                                              const JavaRequirement &requirement,
                                              const QString &targetArch) {
    const QString expectedArch = canonicalArch(targetArch);
    std::optional<jvmInfo> best;
    int bestMajor = std::numeric_limits<int>::max();
    QString bestVersion;

    for (const auto &entry : candidates) {
        if (!entry.path.isAbsolute()) continue;
        const auto runtime = inspect(entry.path);
        if (!runtime) continue;
        const QString &version = runtime->version;
        const int major = parseMajorVersion(version);
        if (major < requirement.first() || !requirement.accepts(major))
            continue;
        const QString arch = readOsArch(runtime->path);
        if (!expectedArch.isEmpty() && !arch.isEmpty() && arch != expectedArch)
            continue;

        if (!best || major < bestMajor ||
            (major == bestMajor && versionGreater(version, bestVersion))) {
            best = runtime;
            bestMajor = major;
            bestVersion = version;
        }
    }
    return best;
}

void JvmScanner::merge(QList<jvmInfo> &jvmList, const QList<jvmInfo> &runtimes) {
    for (const auto &found : runtimes) {
        const auto identity = pathIdentity(found.path.absolutePath());
        auto existing = std::find_if(jvmList.begin(), jvmList.end(), [&](const jvmInfo &entry) {
            return pathIdentity(entry.path.absolutePath()) == identity;
        });
        if (existing == jvmList.end())
            jvmList.append(found);
        else
            *existing = found;
    }
}

void AppContext::scanJvm() {
    JvmScanner::merge(jvmList, JvmScanner::scan());
}

std::optional<jvmInfo> AppContext::findCompatibleJvm(const JavaRequirement &requirement) const {
    if (!settings.preferredJava.isEmpty()) {
        const jvmInfo preferred{QDir(settings.preferredJava), {}, {}};
        if (auto result = JvmScanner::selectBest({preferred}, requirement, cpuArch))
            return result;
    }
    return JvmScanner::selectBest(jvmList, requirement, cpuArch);
}

GraalVMSearch::GraalVMSearch(const AppContext &context, const QString &instanceJava)
    : preferred{instanceJava, context.settings.preferredJava, qEnvironmentVariable("GRAALVM_HOME"),
                qEnvironmentVariable("JAVA_HOME")},
      candidates(context.jvmList), architecture(context.cpuArch), scan(context.settings.scanJavaOnStartup) {}

std::optional<jvmInfo> GraalVMSearch::find(const JavaRequirement &requirement) const {
    const auto compatible = [&](QList<jvmInfo> choices) {
        choices.removeIf([](const jvmInfo &entry) {
            return !entry.path.isAbsolute() || JvmScanner::nativeImageBuilder(entry.path).isEmpty();
        });
        return JvmScanner::selectBest(choices, requirement, architecture);
    };
    for (const auto &path : preferred) {
        if (!QDir::isAbsolutePath(path)) continue;
        QDir home(path);
        if (const QFileInfo info(path); info.isFile()) {
            home = QFileInfo(info.canonicalFilePath()).dir();
            if (home.dirName().compare("bin", Qt::CaseInsensitive) != 0 || !home.cdUp()) continue;
        }
        if (auto runtime = compatible({jvmInfo{home, {}, {}}})) return runtime;
    }
    if (auto runtime = compatible(candidates)) return runtime;
    if (scan) return compatible(JvmScanner::scan());
    return {};
}
