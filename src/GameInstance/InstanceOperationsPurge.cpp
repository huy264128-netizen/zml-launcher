#include "InstanceOperations_p.hpp"
#include <QCoreApplication>
#include <QFile>
#include <QSaveFile>
#include <algorithm>
#include <limits>
#ifdef Q_OS_LINUX
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace zml::instances::detail {
#ifdef ZML_INSTANCE_OPERATIONS_TESTS
thread_local std::function<void()> beforePurge;
#endif
namespace {
#ifdef Q_OS_LINUX
quint64 mountId(const QString &path) {
    struct statx info{};
    require(::statx(AT_FDCWD, QFile::encodeName(path).constData(), AT_SYMLINK_NOFOLLOW | AT_NO_AUTOMOUNT,
                    STATX_MNT_ID, &info) == 0 && (info.stx_mask & STATX_MNT_ID),
            QCoreApplication::translate("GameInstance", "无法核对挂载点，已停止永久删除：%1").arg(path));
    return info.stx_mnt_id;
}

struct DirectoryHandle {
    int fd;
    ~DirectoryHandle() { if (fd >= 0) ::close(fd); }
};

void checkId(int fd, const FileIdentity &id) {
    struct stat info{};
    require(fd >= 0 && ::fstat(fd, &info) == 0 && S_ISDIR(info.st_mode) &&
                info.st_dev == id[0] && info.st_ino == id[1],
            QCoreApplication::translate("GameInstance", "待删除文件的父目录已更换。"));
}

// 从已核对的游戏根逐层打开父目录。即使另一个进程换入符号链接，也不会沿链接清理外部数据。
void unlinkChecked(const Plan &plan, const Deletion &item) {
    const auto relative = plan.root.relativeFilePath(item.path);
    const auto parts = relative.split('/');
    const auto flags = O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW;
    auto parent = plan.root.path();
    DirectoryHandle handle{::open(QFile::encodeName(parent).constData(), flags)};
    checkId(handle.fd, plan.stamps.value(parent).identity);
    for (qsizetype i = 0; i + 1 < parts.size(); ++i) {
        const auto next = ::openat(handle.fd, QFile::encodeName(parts.at(i)).constData(), flags);
        ::close(handle.fd);
        handle.fd = next;
        parent += '/' + parts.at(i);
        checkId(handle.fd, plan.stamps.value(parent).identity);
    }
    const auto name = QFile::encodeName(parts.constLast());
    struct stat info{};
    require(::fstatat(handle.fd, name.constData(), &info, AT_SYMLINK_NOFOLLOW) == 0 &&
                (item.directory ? S_ISDIR(info.st_mode) : S_ISREG(info.st_mode)) &&
                info.st_dev == item.identity[0] && info.st_ino == item.identity[1] &&
                ::unlinkat(handle.fd, name.constData(), item.directory ? AT_REMOVEDIR : 0) == 0,
            QCoreApplication::translate("GameInstance", "删除失败或文件已更换：%1").arg(item.path));
}
#else
void unlinkChecked(const Plan &plan, const Deletion &item) {
    auto parent = QFileInfo(item.path).dir();
    while (true) {
        require(directoryId(parent) == plan.stamps.value(parent.path()).identity,
                QCoreApplication::translate("GameInstance", "待删除文件的父目录已更换。"));
        if (parent.path() == plan.root.path()) break;
        require(parent.cdUp(), QCoreApplication::translate("GameInstance", "待删除路径无效。"));
    }
    const QFileInfo info(item.path);
    const auto file = info.filesystemFilePath();
    require(item.directory ? directoryIdentity(file) == item.identity && QDir().rmdir(item.path)
                           : regularFileIdentity(file) == item.identity && QFile::remove(item.path),
            QCoreApplication::translate("GameInstance", "删除失败或文件已更换：%1").arg(item.path));
}
#endif

void saveState(const QString &path, const QByteArray &bytes) {
    QSaveFile file(path);
    require(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit(),
            QCoreApplication::translate("GameInstance", "无法保存永久删除状态。"));
}
} // namespace

void Plan::preparePurge() {
    const bool direct = change.operation == Operation::Delete;
    const auto metadata = direct ? QString{} : trash.filePath(entryFile);
    QList<QDir> directories{direct ? game : trash};
    if (direct && change.hadHistory) directories.append(history);
    QList<Deletion> folders;
#ifdef Q_OS_LINUX
    const auto mount = mountId(root.path());
#endif
    // 明确列出即将删除的每个目录项，包括隐藏项。禁止递归删除一个未经检查的路径。
    for (qsizetype i = 0; i < directories.size(); ++i) {
        const auto dir = directories.at(i);
        const auto identity = directoryId(dir);
        watchDirectory(dir);
        require(QFileInfo(dir.path()).isWritable(), QCoreApplication::translate("GameInstance", "目录不可写：%1").arg(dir.path()));
#ifdef Q_OS_LINUX
        require(mountId(dir.path()) == mount, QCoreApplication::translate("GameInstance", "待删除目录内有挂载点，禁止永久删除。"));
#endif
        if (direct || i != 0) folders.append({dir.path(), identity, 0, 0, true});
        std::error_code ec;
        std::filesystem::directory_iterator it(QFileInfo(dir.path()).filesystemFilePath(), ec), end;
        for (; !ec && it != end; it.increment(ec)) {
            checkpoint(cancel);
            const QFileInfo item(it->path());
            const auto path = item.absoluteFilePath();
            require(!link(item) && item.filesystemFilePath() == it->path() &&
                        item.absolutePath() == dir.absolutePath(),
                    QCoreApplication::translate("GameInstance", "待删除目录中存在链接或不可用的名称：%1").arg(path));
            if (path == metadata) continue;
            if (item.isDir()) {
                directories.append(QDir(path));
                continue;
            }
            const auto file = regularFileIdentity(item.filesystemFilePath());
            require(file && item.size() >= 0 && item.size() <= std::numeric_limits<qint64>::max() - change.bytes,
                    QCoreApplication::translate("GameInstance", "存在特殊文件或文件大小异常：%1").arg(path));
#ifdef Q_OS_WIN
            require(item.isWritable(), QCoreApplication::translate("GameInstance", "待删除文件只读：%1").arg(path));
#endif
            change.bytes += item.size();
            ++change.files;
            removals.append({path, *file, item.size(), item.lastModified().toMSecsSinceEpoch(), false});
        }
        require(!ec, QCoreApplication::translate("GameInstance", "无法完整读取目录，永久删除已停止：%1").arg(dir.path()));
    }
    // Windows 和 Linux 都不能依赖文件系统枚举顺序。先移除普通数据，身份凭据留到最后。
    std::ranges::sort(removals, {}, &Deletion::path);
    const auto identity = game.filePath(identityPath);
    const auto marker = std::ranges::find(removals, identity, &Deletion::path);
    if (marker != removals.end()) std::rotate(marker, marker + 1, removals.end());
    else require((direct && change.instanceId.isEmpty()) || removals.isEmpty(),
                 QCoreApplication::translate("GameInstance", "缺少实例身份记录，不能继续永久删除。"));
    std::ranges::sort(folders, std::greater{}, &Deletion::path);
    removals.append(folders);
}

// 两个目录已移入本次事务。只改写预览中记录的路径，保留原文件和父目录身份。
void Plan::relocateRemovals() {
    const auto source = game.path(), snapshots = history.path();
    for (auto &item : removals) {
        if (item.path == source || item.path.startsWith(source + '/')) {
            item.path.replace(0, source.size(), destination.path());
        } else {
            require(change.hadHistory && (item.path == snapshots || item.path.startsWith(snapshots + '/')),
                    QCoreApplication::translate("GameInstance", "待删除路径无效。"));
            item.path.replace(0, snapshots.size(), nextHistory.path());
        }
        if (item.directory) stamps.insert(item.path, {item.identity, "dir"});
    }
}

void Plan::removeFiles(bool *started) const {
    for (const auto &item : removals) {
        if (!item.directory) {
            const QFileInfo info(item.path);
            require(info.size() == item.size && info.lastModified().toMSecsSinceEpoch() == item.modified,
                    QCoreApplication::translate("GameInstance", "清理过程中有文件变化：%1").arg(item.path));
        }
        unlinkChecked(*this, item);
        if (started) *started = true;
    }
}

void Plan::executePurge() const {
    checkDirectories();
    const auto metadata = trash.filePath(entryFile);
    const auto identity = game.filePath(identityPath);
    checkFile(metadata);
    auto state = entry;
    state.purging = true;
    const auto active = encode(encodeEntry(state));
    checkpoint(cancel);
    // 以下为不可逆阶段。先记录状态，发生异常时绝不把已删除一部分的实例当成可恢复条目。
    if (!entry.purging) saveState(metadata, active);
    bool removed = false;
    try {
        const auto marker = regularFileIdentity(QFileInfo(metadata).filesystemFilePath());
        require(marker.has_value(), QCoreApplication::translate("GameInstance", "无法核对回收站记录。"));
#ifdef ZML_INSTANCE_OPERATIONS_TESTS
        if (beforePurge) beforePurge();
#endif
        if (stamps.contains(identity)) checkFile(identity);
        require(!occupied(QFileInfo(game.filePath("zml/cloud-sync.lock"))),
                QCoreApplication::translate("GameInstance", "回收站中的实例正在同步，请检查后重试。"));
        removeFiles(&removed);
        require(trash.entryList(allEntries) == QStringList{entryFile} && readSmall(metadata) == active,
                QCoreApplication::translate("GameInstance", "回收站出现未预览的内容。"));
        unlinkChecked(*this, {metadata, *marker, 0, 0, false});
        try {
            unlinkChecked(*this, {trash.path(), stamps.value(trash.path()).identity, 0, 0, true});
        } catch (const Failure &) {
            if (directoryId(trash) == stamps.value(trash.path()).identity && !occupied(QFileInfo(metadata)))
                life::writeNew(metadata, active);
            throw;
        }
    } catch (const Failure &error) {
        if (!removed && !entry.purging && directoryId(trash) == stamps.value(trash.path()).identity &&
            readSmall(metadata) == active) {
            saveState(metadata, encode(encodeEntry(entry)));
            throw;
        }
        throw Failure{error.message + QCoreApplication::translate("GameInstance", "\n永久删除尚未完成。请检查回收站并重试，不能再还原此条目。")};
    }
}
} // namespace zml::instances::detail
