#include "ReleasePackage_p.hpp"
#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QRegularExpression>
#include <QTemporaryFile>
#include <QUuid>
#include <QVersionNumber>
#include <QtEndian>
#include <archive.h>
#include <archive_entry.h>
#ifdef Q_OS_WIN
#include <windows.h>
#include <io.h>
#else
#include <cstdio>
#include <unistd.h>
#include <sys/stat.h>
#endif

namespace zml::updates {
namespace {
constexpr qint64 maxArchive = 256 * 1024 * 1024;
constexpr qint64 maxExecutable = 128 * 1024 * 1024;

bool platformMatches(QByteArrayView binary) {
    if (binary.size() < 64) return false;
#ifdef Q_OS_WIN
    if (!binary.startsWith("MZ")) return false;
    const auto offset = qFromLittleEndian<quint32>(binary.data() + 60);
    return offset >= 64 && offset <= binary.size() - 26 &&
        binary.sliced(offset, 4) == QByteArrayView("PE\0\0", 4) &&
        qFromLittleEndian<quint16>(binary.data() + offset + 4) == 0x8664 &&
        qFromLittleEndian<quint16>(binary.data() + offset + 24) == 0x20b;
#else
    const auto type = qFromLittleEndian<quint16>(binary.data() + 16);
    const auto machine = qFromLittleEndian<quint16>(binary.data() + 18);
    return binary.startsWith("\177ELF\2\1\1") && (type == 2 || type == 3) &&
        machine == (QSysInfo::buildCpuArchitecture() == "arm64" ? 183 : 62);
#endif
}

std::expected<QByteArray, QString> unpack(const QByteArray &bytes, const Release &release) {
    const auto invalid = std::unexpected(QObject::tr("更新包格式、版本或平台不符，未替换启动器。"));
    std::unique_ptr<archive, decltype(&archive_read_free)> zip(archive_read_new(), archive_read_free);
    if (!zip || archive_read_support_format_zip(zip.get()) != ARCHIVE_OK ||
        archive_read_open_memory(zip.get(), bytes.constData(), bytes.size()) != ARCHIVE_OK) return invalid;
    const auto prefix = release.fileName.chopped(4).toLatin1() + '/';
#ifdef Q_OS_WIN
    const auto program = prefix + "zml.exe";
#else
    const auto program = prefix + "zml";
#endif
    QByteArray executable, version;
    int count = 0;
    archive_entry *entry;
    int result;
    while ((result = archive_read_next_header(zip.get(), &entry)) == ARCHIVE_OK) {
        const QByteArray name(archive_entry_pathname_utf8(entry));
        if (++count > 16384 || !name.startsWith(prefix) || name.contains('\\') ||
            name.split('/').contains("..") || archive_entry_hardlink(entry) || archive_entry_symlink(entry) ||
            archive_entry_is_encrypted(entry)) return invalid;
        if (archive_entry_filetype(entry) == AE_IFDIR) continue;
        if (archive_entry_filetype(entry) != AE_IFREG) return invalid;
        // 只读取两个固定名称到内存，不按归档路径向磁盘解压任何条目。
        if (name != program && name != prefix + "zml-version.txt") {
            if (archive_read_data_skip(zip.get()) != ARCHIVE_OK) return invalid;
            continue;
        }
        auto &out = name == program ? executable : version;
        const auto length = archive_entry_size(entry);
        if (!out.isEmpty() || length <= 0 || length > (name == program ? maxExecutable : 64)) return invalid;
        out.resize(length);
        qint64 received = 0;
        while (received < length) {
            const auto read = archive_read_data(zip.get(), out.data() + received, length - received);
            if (read <= 0) return invalid;
            received += read;
        }
        char extra;
        if (archive_read_data(zip.get(), &extra, 1) != 0) return invalid;
    }
    if (result != ARCHIVE_EOF || version.trimmed() != release.version.toLatin1() ||
        !platformMatches(executable)) return invalid;
    return executable;
}

QByteArray fileHash(const QString &path) {
    QFile file(path);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!file.open(QIODevice::ReadOnly) || !hash.addData(&file) || file.error() != QFileDevice::NoError)
        return {};
    return hash.result();
}

QByteArray currentHash(const QString &target) {
    const QFileInfo info(target);
    if (!info.isAbsolute() || !info.isFile() || info.isSymLink() || !info.isExecutable() ||
        !info.isWritable() || !QFileInfo(info.absolutePath()).isWritable()) return {};
#ifndef Q_OS_WIN
    if (info.ownerId() != geteuid() || info.permission(QFile::WriteOther) ||
        QFileInfo(info.absolutePath()).permission(QFile::WriteOther)) return {};
#ifndef ZML_UPDATE_TESTS
    // 如果另一启动器进程已换过文件，旧进程不应再覆盖它。
    struct stat running{}, installed{};
    if (stat("/proc/self/exe", &running) || stat(QFile::encodeName(target).constData(), &installed) ||
        running.st_dev != installed.st_dev || running.st_ino != installed.st_ino) return {};
#endif
#endif
    return fileHash(target);
}
}

std::expected<std::optional<Release>, QString> parseLatest(const QByteArray &data) {
    const auto object = QJsonDocument::fromJson(data).object();
    const auto tag = object.value("tag_name").toString();
    const auto base = "https://github.com/" + LauncherUpdater::repository() + "/releases/";
    static const QRegularExpression stable(QStringLiteral(
        "\\Av?((?:0|[1-9][0-9]{0,8})(?:\\.(?:0|[1-9][0-9]{0,8})){2})\\z"));
    const auto match = stable.match(tag);
    if (!match.hasMatch() || object.value("draft").toBool(true) || object.value("prerelease").toBool(true) ||
        object.value("html_url").toString() != base + "tag/" + tag)
        return std::unexpected(QObject::tr("无法确认发行来源或稳定版版本号，已停止更新。"));
    Release release;
    release.version = match.captured(1);
    if (QVersionNumber::fromString(release.version) <= QVersionNumber::fromString(LauncherUpdater::installedVersion()))
        return std::nullopt;
    release.fileName = LauncherUpdater::packageName();
    if (release.fileName.isEmpty()) return std::unexpected(QObject::tr("当前系统或架构暂无自动更新包。"));
    const auto link = base + "download/" + tag + '/' + release.fileName;
    static const QRegularExpression digest(QStringLiteral("\\Asha256:([a-fA-F0-9]{64})\\z"));
    for (const auto &item : object.value("assets").toArray()) {
        const auto asset = item.toObject();
        if (asset.value("name").toString() != release.fileName) continue;
        const auto sha = digest.match(asset.value("digest").toString());
        release.size = asset.value("size").toInteger();
        if (!release.sha256.isEmpty() || !sha.hasMatch() || release.size <= 0 || release.size > maxArchive ||
            asset.value("state").toString() != "uploaded" || asset.value("browser_download_url").toString() != link)
            return std::unexpected(QObject::tr("发行包的来源、大小或 SHA-256 信息无效，已停止更新。"));
        release.url = QUrl(link);
        release.sha256 = QByteArray::fromHex(sha.captured(1).toLatin1());
    }
    if (release.sha256.isEmpty())
        return std::unexpected(QObject::tr("稳定版 %1 尚未发布此平台的 %2。").arg(release.version, release.fileName));
    release.notes = object.value("body").toString().trimmed().left(32 * 1024);
    return release;
}

std::expected<Prepared, QString> prepare(const Release &release, const QString &archivePath, const QString &target) {
    QFile file(archivePath);
    const QFileInfo info(file);
    if (release.size <= 0 || release.size > maxArchive || !info.isFile() || info.isSymLink() ||
        !file.open(QIODevice::ReadOnly) || file.size() != release.size)
        return std::unexpected(QObject::tr("更新包缺失或大小不符，已停止更新。"));
    // 同一份不可变字节用于校验和解包，避免校验后重开路径读到不同内容。
    const auto bytes = file.read(release.size + 1);
    if (bytes.size() != release.size || file.error() != QFileDevice::NoError ||
        QCryptographicHash::hash(bytes, QCryptographicHash::Sha256) != release.sha256)
        return std::unexpected(QObject::tr("更新包 SHA-256 校验失败，未替换启动器。"));
    auto program = unpack(bytes, release);
    if (!program) return std::unexpected(program.error());
    const auto original = currentHash(target);
    if (original.isEmpty())
        return std::unexpected(QObject::tr("当前程序已变化或没有安全写入权限，请通过原安装方式更新。"));
    return Prepared{std::move(*program), original};
}

std::expected<QString, QString> install(const QString &target, const Prepared &prepared) {
    QLockFile lock(target + ".update.lock");
    if (!lock.tryLock(0)) return std::unexpected(QObject::tr("无法锁定启动器，请关闭其他更新进程并检查目录权限。"));
    const auto changed = std::unexpected(QObject::tr("当前程序已变化，请重启后重新检查更新。"));
    if (prepared.originalHash.isEmpty() || prepared.originalHash != currentHash(target)) return changed;
    const auto failed = std::unexpected(QObject::tr("无法安全写入新版，已保留原程序。请检查空间和写入权限。"));
    QTemporaryFile next(QFileInfo(target).dir().filePath(".zml-next-XXXXXX"));
    if (!next.open() || next.write(prepared.executable) != prepared.executable.size() || !next.flush()) return failed;
#ifdef Q_OS_WIN
    if (_commit(next.handle())) return failed;
#else
    const auto access = QFile::permissions(target) & (QFile::ReadGroup | QFile::ExeGroup | QFile::ReadOther | QFile::ExeOther);
    if (!next.setPermissions(access | QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner) ||
        fsync(next.handle())) return failed;
#endif
    const auto nextPath = next.fileName();
    next.close();
    if (nextPath.isEmpty() || next.error() != QFileDevice::NoError || QFileInfo(nextPath).isSymLink() ||
        fileHash(nextPath) != QCryptographicHash::hash(prepared.executable, QCryptographicHash::Sha256)) return failed;
    if (prepared.originalHash != currentHash(target)) return changed;
    const auto backup = target + ".previous-" + QUuid::createUuid().toString(QUuid::Id128);
#ifdef Q_OS_WIN
    const auto move = [](const QString &from, const QString &to) {
        return MoveFileExW(reinterpret_cast<LPCWSTR>(from.utf16()), reinterpret_cast<LPCWSTR>(to.utf16()),
                           MOVEFILE_WRITE_THROUGH);
    };
    if (!move(target, backup))
        return std::unexpected(QObject::tr("无法备份运行中的启动器，请检查文件占用和目录权限。"));
    // Windows 下 QTemporaryFile::close() 保留原生句柄。由临时文件自身执行
    // rename，先真正关闭句柄，再原子移动到刚腾出的路径。
    if (!next.rename(target)) {
        if (move(backup, target))
            return std::unexpected(QObject::tr("无法移入新版，已恢复旧程序。请检查文件占用和目录权限。"));
        return std::unexpected(QObject::tr("新版写入失败，请将备份改回原文件名。\n%1").arg(backup));
    }
#else
    if (!QFile::copy(target, backup) || fileHash(backup) != prepared.originalHash ||
        std::rename(QFile::encodeName(nextPath).constData(), QFile::encodeName(target).constData()) != 0)
        return failed;
#endif
    next.setAutoRemove(false);
    return backup;
}
}
