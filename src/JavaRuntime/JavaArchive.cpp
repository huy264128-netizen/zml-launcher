#include "JavaPackage_p.hpp"
#include "AppContext/JvmScanner.hpp"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDirListing>
#include <QFileInfo>
#include <QMap>
#include <QRegularExpression>
#include <QSet>
#include <archive.h>
#include <archive_entry.h>
#include <array>

namespace zml::java {
namespace {
constexpr qint64 maxUnpacked = 512 * 1024 * 1024;
constexpr int maxEntries = 10000;
constexpr int blockSize = 128 * 1024;

bool safePath(const QString &name) {
    if (name.isEmpty() || name.size() > 512 || name.count('/') > 24 ||
        name.contains(QChar::ReplacementCharacter))
        return false;
    static const QRegularExpression unsafe(QStringLiteral(R"([\\:*?"<>|\x00-\x1f\x7f])"));
    static const QRegularExpression device(QStringLiteral(R"(\A(CON|PRN|AUX|NUL|COM[0-9¹²³]|LPT[0-9¹²³])(\.|$))"),
                                           QRegularExpression::CaseInsensitiveOption);
    if (name.contains(unsafe)) return false;
    for (const auto &part : name.split('/')) {
        if (part.isEmpty() || part.size() > 200 || part.endsWith('.') || part.endsWith(' ') ||
            device.match(part).hasMatch() || part.compare(receiptName, Qt::CaseInsensitive) == 0)
            return false;
    }
    return true;
}

Result<void> extract(archive *reader, const QDir &home, const Cancellation &cancelled) {
    QSet<QString> seen, files;
    QMap<QString, QString> links;
    QString prefix;
    qint64 remaining = maxUnpacked;
    archive_entry *entry = nullptr;
    int status = ARCHIVE_OK;
    std::array<char, blockSize> buffer;
    while ((status = archive_read_next_header(reader, &entry)) == ARCHIVE_OK) {
        if (*cancelled) return std::unexpected(QCoreApplication::translate("JavaRuntime", "Java 解压已取消。"));
        auto path = QString::fromUtf8(archive_entry_pathname_utf8(entry));
        const auto type = archive_entry_filetype(entry);
        if (type == AE_IFDIR && path.endsWith('/')) path.chop(1);
        if (!safePath(path) || archive_entry_hardlink(entry) || archive_entry_is_encrypted(entry) > 0 ||
            seen.size() >= maxEntries || seen.contains(path.toCaseFolded()))
            return std::unexpected(QCoreApplication::translate("JavaRuntime", "Java 压缩包中有无效、重复或过多的目录项。"));
        seen.insert(path.toCaseFolded());
        // Temurin 的 ZIP 和 tar.gz 都带一个顶层目录。只剥离这一级，拒绝混装多个目录。
        const auto top = path.section('/', 0, 0);
        if (prefix.isEmpty()) prefix = top;
        if (top != prefix || (path == top && type != AE_IFDIR))
            return std::unexpected(QCoreApplication::translate("JavaRuntime", "Java 压缩包的顶层目录不一致。"));
        if (path == prefix) continue;
        const auto relative = path.mid(prefix.size() + 1);
        const auto output = home.filePath(relative);
        if (type == AE_IFDIR) {
            if (!home.mkpath(relative)) return std::unexpected(QCoreApplication::translate("JavaRuntime", "无法创建 Java 子目录。"));
            continue;
        }
        if (!QDir().mkpath(QFileInfo(output).absolutePath()))
            return std::unexpected(QCoreApplication::translate("JavaRuntime", "无法创建 Java 文件的父目录。"));
        if (type == AE_IFLNK) {
            // 部分发行版用相对链接共享许可证。最后只从已解出的普通文件复制内容，不创建系统链接。
            const auto target = QString::fromUtf8(archive_entry_symlink_utf8(entry));
            if (target.isEmpty() || target.size() > 512 || target.startsWith('/') ||
                target.contains('\\') || target.contains(':'))
                return std::unexpected(QCoreApplication::translate("JavaRuntime", "Java 压缩包包含外部链接。"));
            links.insert(relative, QDir::cleanPath(relative.left(relative.lastIndexOf('/') + 1) + target));
            continue;
        }
        const auto size = archive_entry_size(entry);
        if (type != AE_IFREG || !archive_entry_size_is_set(entry) || size < 0 || size > remaining)
            return std::unexpected(QCoreApplication::translate("JavaRuntime", "Java 压缩包包含特殊文件或解压大小超出限制。"));
        QFile file(output);
        if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly))
            return std::unexpected(QCoreApplication::translate("JavaRuntime", "无法创建 Java 文件。"));
        qint64 written = 0;
        while (true) {
            if (*cancelled) return std::unexpected(QCoreApplication::translate("JavaRuntime", "Java 解压已取消。"));
            const auto n = archive_read_data(reader, buffer.data(), buffer.size());
            if (n == 0) break;
            if (n < 0 || n > size - written || file.write(buffer.data(), n) != n)
                return std::unexpected(QCoreApplication::translate("JavaRuntime", "无法读取或写入 Java 文件，请检查磁盘空间。"));
            written += n;
        }
        if (written != size || !file.flush())
            return std::unexpected(QCoreApplication::translate("JavaRuntime", "Java 压缩包文件大小不一致或写入失败。"));
#ifndef Q_OS_WIN
        QFileDevice::Permissions permissions = QFile::ReadOwner | QFile::WriteOwner;
        if (archive_entry_perm(entry) & 0111) permissions |= QFile::ExeOwner;
        if (!file.setPermissions(permissions))
            return std::unexpected(QCoreApplication::translate("JavaRuntime", "无法设置 Java 文件权限。"));
#endif
        remaining -= written;
        files.insert(relative);
    }
    if (status != ARCHIVE_EOF || files.isEmpty() || archive_read_close(reader) != ARCHIVE_OK)
        return std::unexpected(QCoreApplication::translate("JavaRuntime", "Java 压缩包不完整，无法解压。"));
    for (auto it = links.cbegin(); it != links.cend(); ++it) {
        if (*cancelled || !files.contains(it.value()))
            return std::unexpected(QCoreApplication::translate("JavaRuntime", "Java 压缩包包含无效链接。"));
        const auto source = home.filePath(it.value());
        remaining -= QFileInfo(source).size();
        if (remaining < 0 || !QFile::copy(source, home.filePath(it.key())))
            return std::unexpected(QCoreApplication::translate("JavaRuntime", "无法复制 Java 包内的链接文件。"));
    }
    return {};
}
} // namespace

Result<QByteArray> verifyHome(const QDir &home, const Target &target, const QString &version,
                              const std::atomic_bool &cancelled) {
    // 复用安装时重新散列整个目录，检查丢失、替换和新增文件。收据只记录摘要，不能指定读取路径。
    QMap<QString, QByteArray> digests;
    QStringList directories{home.absolutePath()};
    qint64 remaining = maxUnpacked;
    int count = 0;
    while (!directories.isEmpty()) {
        const QDirListing entries(directories.takeLast(), QDirListing::IteratorFlag::IncludeHidden);
        for (const auto &entry : entries) {
            const auto info = entry.fileInfo();
            if (cancelled || info.isSymLink() || info.isJunction() || ++count > maxEntries * 2)
                return std::unexpected(QCoreApplication::translate("JavaRuntime", "Java 安装目录包含无效目录项或已取消检查。"));
            if (info.isDir()) {
                directories.append(info.absoluteFilePath());
                continue;
            }
            const auto relative = home.relativeFilePath(info.absoluteFilePath());
            if (relative == receiptName) continue;
            QFile input(info.filePath());
            if (!info.isFile() || info.size() > remaining || !input.open(QIODevice::ReadOnly))
                return std::unexpected(QCoreApplication::translate("JavaRuntime", "无法读取 Java 安装文件。"));
            QCryptographicHash hash(QCryptographicHash::Sha256);
            while (!input.atEnd()) {
                const auto block = input.read(blockSize);
                remaining -= block.size();
                if (cancelled || remaining < 0 || block.isEmpty() || input.error() != QFile::NoError)
                    return std::unexpected(QCoreApplication::translate("JavaRuntime", "Java 文件校验失败或已取消。"));
                hash.addData(block);
            }
            digests.insert(relative, hash.result());
        }
    }
    const bool windows = target.os == "windows";
    const auto executable = windows ? QStringLiteral("bin/java.exe") : QStringLiteral("bin/java");
    QFile release(home.filePath("release"));
    if (!digests.contains("release") || !release.open(QIODevice::ReadOnly) || release.size() > 64 * 1024)
        return std::unexpected(QCoreApplication::translate("JavaRuntime", "无法读取 Java 的 release 信息。"));
    const auto contents = QString::fromUtf8(release.read(64 * 1024));
    // 保持与 Version::prepareLaunch 的带引号字段格式一致，拒绝重复、含糊的必填字段。
    const auto field = [&](const QString &name) {
        const QRegularExpression expression(QStringLiteral(R"re((?:^|\n)%1="([^"\r\n]+)"\r?(?=\n|$))re").arg(name));
        auto matches = expression.globalMatch(contents);
        const auto value = matches.hasNext() ? matches.next().captured(1) : QString{};
        return matches.hasNext() ? QString{} : value;
    };
    const auto runtime = JvmScanner::inspect(home);
    const auto arch = JvmScanner::canonicalArch(target.arch);
    if (!runtime || !digests.contains(executable) || QFileInfo(home.filePath(executable)).size() <= 0 ||
        runtime->version != version || field("JAVA_VERSION") != version ||
        JvmScanner::readOsArch(home) != arch || JvmScanner::canonicalArch(field("OS_ARCH")) != arch)
        return std::unexpected(QCoreApplication::translate("JavaRuntime", "下载的 Java 缺少可执行文件，或版本、架构与清单不符。"));
    const auto os = field("OS_NAME");
    const auto jvm = windows ? QStringLiteral("bin/server/jvm.dll")
        : target.major != 8 ? QStringLiteral("lib/server/libjvm.so")
        : target.arch == "x64" ? QStringLiteral("lib/amd64/server/libjvm.so")
                               : QStringLiteral("lib/aarch64/server/libjvm.so");
    const auto classes = target.major == 8 ? QStringLiteral("lib/rt.jar") : QStringLiteral("lib/modules");
    if (os.compare(windows ? "Windows" : "Linux", Qt::CaseInsensitive) != 0 ||
        !digests.contains(jvm) || !digests.contains(classes) || QFileInfo(home.filePath(jvm)).size() == 0 ||
        QFileInfo(home.filePath(classes)).size() == 0)
        return std::unexpected(QCoreApplication::translate("JavaRuntime", "Java 系统类型不匹配，或缺少 JVM 库、运行时类库。"));
    QCryptographicHash tree(QCryptographicHash::Sha256);
    for (auto it = digests.cbegin(); it != digests.cend(); ++it) {
        tree.addData(it.key().toUtf8());
        tree.addData(QByteArrayView("\0", 1));
        tree.addData(it.value());
    }
    return tree.result().toHex();
}

Result<Installation> unpack(const QDir &workspace, const Package &package, const Cancellation &cancelled) {
    const bool windows = package.target.os == "windows";
    const QFileInfo info(workspace.filePath(windows ? "runtime.zip" : "runtime.tar.gz"));
    QFile input(info.filePath());
    if (package.size <= 0 || package.size > packageLimit || !info.isFile() || info.isSymLink() ||
        info.size() != package.size || !input.open(QIODevice::ReadOnly))
        return std::unexpected(QCoreApplication::translate("JavaRuntime", "Java 安装包大小与清单不一致或无法读取。"));
    // 从同一份有上限的字节快照校验和解包，不重新打开下载路径。
    const auto bytes = input.read(package.size + 1);
    if (*cancelled || bytes.size() != package.size ||
        QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex() != package.sha256)
        return std::unexpected(QCoreApplication::translate("JavaRuntime", "Java 安装包 SHA-256 校验失败，未安装。"));
    std::unique_ptr<archive, decltype(&archive_read_free)> reader(archive_read_new(), archive_read_free);
    if (!reader) return std::unexpected(QCoreApplication::translate("JavaRuntime", "无法初始化 Java 解压器。"));
    if (windows) {
        archive_read_support_format_zip(reader.get());
    } else {
        archive_read_support_filter_gzip(reader.get());
        archive_read_support_format_tar(reader.get());
    }
    if (archive_read_open_memory(reader.get(), bytes.constData(), bytes.size()) != ARCHIVE_OK ||
        (!windows && archive_filter_code(reader.get(), 0) != ARCHIVE_FILTER_GZIP))
        return std::unexpected(QCoreApplication::translate("JavaRuntime", "Java 安装包格式错误。"));
    if (!workspace.mkdir("home")) return std::unexpected(QCoreApplication::translate("JavaRuntime", "无法创建 Java 暂存目录。"));
    const QDir home(workspace.filePath("home"));
    if (auto result = extract(reader.get(), home, cancelled); !result) return std::unexpected(result.error());
    const auto digest = verifyHome(home, package.target, package.javaVersion, *cancelled);
    if (!digest) return std::unexpected(digest.error());
    return Installation{home, *digest};
}
} // namespace zml::java
