#include "StorageAudit_p.hpp"

#include <QCoreApplication>
#include <QFile>
#include <QRegularExpression>
#include <filesystem>
#include <limits>
#ifdef Q_OS_WIN
#include <io.h>
#include <windows.h>
#include <cstring>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>
#endif

namespace zml::storage::detail {
bool safeName(const QString &name) {
  static const QRegularExpression invalid(
      QStringLiteral(
          R"rx([\x00-\x1f<>:"/\\|?*\x{202a}-\x{202e}\x{2066}-\x{2069}]|[. ]\z|\A(?:con|prn|aux|nul|com[1-9]|lpt[1-9])(?:\.|\z))rx"),
      QRegularExpression::CaseInsensitiveOption);
  return !name.isEmpty() && !name.contains(invalid) && !name.contains(QChar::ReplacementCharacter);
}

bool safeRelative(const QString &path) {
  const auto parts = path.split('/');
  return !path.isEmpty() && parts.size() <= 128 && std::ranges::all_of(parts, safeName);
}

bool validHash(const QString &hash) {
  static const QRegularExpression digest(QStringLiteral(R"(\A[0-9a-f]{64}\z)"));
  return hash.contains(digest);
}

bool libraryKey(const QString &name) {
  // 与 ModLibrary::makeKey 保持一致。中间是来源标识的摘要，不能拿它校验文件内容。
  static const QRegularExpression pattern(QStringLiteral(R"(\A[a-zA-Z0-9_.-]+?--[0-9a-f]{64}--(.+)\z)"));
  const auto original = pattern.match(name).captured(1);
  return name.toUtf8().size() <= 255 && safeName(name) && safeName(original) &&
         (original.endsWith(".jar", Qt::CaseInsensitive) || original.endsWith(".zip", Qt::CaseInsensitive));
}

bool beneath(const QString &path, const QString &parent) {
  return path.startsWith(parent) && path.size() > parent.size() && path[parent.size()] == '/';
}

void checkDirectory(const QString &path) {
  require(QDir::isAbsolutePath(path) && QDir::cleanPath(path) == path && !QDir(path).isRoot() &&
              !path.contains(QChar::Null) && !path.startsWith(":/") && !path.startsWith("//"),
          QCoreApplication::translate("Storage", "目录必须是明确的本机绝对路径：%1").arg(path));
  QDir current(path);
  while (!current.isRoot()) {
    require(directoryIdentity(current.filesystemAbsolutePath()).has_value(),
            QCoreApplication::translate("Storage", "目录不存在、不可读或包含链接：%1").arg(current.absolutePath()));
    current = QFileInfo(current.absolutePath()).dir();
  }
}

void verifyParents(const Catalog &catalog, const QString &path) {
  auto parent = QFileInfo(path).absolutePath();
  checkDirectory(parent);
  while (catalog.contains(parent)) {
    const auto &expected = *catalog.constFind(parent);
    require(expected.directory && inspect(parent) == expected, QCoreApplication::translate("Storage", "父目录已被替换：%1").arg(parent));
    parent = QFileInfo(parent).absolutePath();
  }
}

Stamp inspect(const QString &path) {
  const auto error = [&] { return QCoreApplication::translate("Storage", "无法确认文件或目录是否发生变化，也无法读取其占用空间：%1").arg(path); };
#ifdef Q_OS_WIN
  const auto native = QFileInfo(path).filesystemFilePath();
  const HANDLE handle = CreateFileW(
      native.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
      OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
  if (handle == INVALID_HANDLE_VALUE)
    throw Failure{error()};
  FILE_STANDARD_INFO file{};
  FILE_BASIC_INFO basic{};
  FILE_ID_INFO id{};
  const bool valid = GetFileType(handle) == FILE_TYPE_DISK &&
                     GetFileInformationByHandleEx(handle, FileStandardInfo, &file, sizeof(file)) &&
                     GetFileInformationByHandleEx(handle, FileBasicInfo, &basic, sizeof(basic)) &&
                     GetFileInformationByHandleEx(handle, FileIdInfo, &id, sizeof(id)) &&
                     !(basic.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && !file.DeletePending;
  CloseHandle(handle);
  if (!valid || file.EndOfFile.QuadPart < 0 || file.AllocationSize.QuadPart < 0 || !file.NumberOfLinks)
    throw Failure{error()};
  FileIdentity identity{id.VolumeSerialNumber, 0, 0};
  std::memcpy(&identity[1], id.FileId.Identifier, sizeof(id.FileId.Identifier));
  if (file.Directory)
    return {identity, true};
  return {identity,
          false,
          file.EndOfFile.QuadPart,
          file.AllocationSize.QuadPart,
          file.NumberOfLinks,
          basic.LastWriteTime.QuadPart};
#else
  const auto native = QFile::encodeName(path);
#ifdef STATX_MNT_ID
  // 设备号相同的绑定挂载也可能把受管路径指向根外用户数据。
  struct statx data{};
  constexpr auto fields =
      STATX_TYPE | STATX_INO | STATX_NLINK | STATX_SIZE | STATX_BLOCKS | STATX_MTIME | STATX_MNT_ID;
  if (::statx(AT_FDCWD, native.constData(), AT_NO_AUTOMOUNT | AT_SYMLINK_NOFOLLOW, fields, &data) == 0 &&
      (data.stx_mask & fields) == fields) {
    if ((!S_ISDIR(data.stx_mode) && !S_ISREG(data.stx_mode)) || !data.stx_nlink ||
        data.stx_size > std::numeric_limits<qint64>::max() ||
        data.stx_blocks > std::numeric_limits<qint64>::max() / 512)
      throw Failure{error()};
    const FileIdentity id{makedev(data.stx_dev_major, data.stx_dev_minor), data.stx_ino, 0};
    if (S_ISDIR(data.stx_mode))
      return {.id = id, .directory = true, .mountId = data.stx_mnt_id};
    const auto mtime = quint64(data.stx_mtime.tv_sec) * 1000000000ULL + data.stx_mtime.tv_nsec;
    return {id,
            false,
            qint64(data.stx_size),
            qint64(data.stx_blocks * 512),
            qint64(data.stx_nlink),
            qint64(mtime),
            data.stx_mnt_id};
  }
#endif
  // 旧内核或文件系统不提供挂载 ID 时仍可计量，但不会授权清理。
  struct stat info{};
  if (::lstat(native.constData(), &info) != 0 || (!S_ISDIR(info.st_mode) && !S_ISREG(info.st_mode)) ||
      info.st_size < 0 || info.st_blocks < 0 || info.st_blocks > std::numeric_limits<qint64>::max() / 512 ||
      !info.st_nlink)
    throw Failure{error()};
  const FileIdentity identity{info.st_dev, info.st_ino, 0};
  if (S_ISDIR(info.st_mode))
    return {identity, true};
  // 把时间作为变化标记。内容复核另用 SHA-256，不能单凭时间判断。
  const auto mtime = quint64(info.st_mtim.tv_sec) * 1000000000ULL + info.st_mtim.tv_nsec;
  return {identity, false, info.st_size, info.st_blocks * 512, qint64(info.st_nlink), qint64(mtime)};
#endif
}

namespace {
void openChecked(QFile &file, const Stamp &expected) {
  const auto path = file.fileName();
  const auto error = QCoreApplication::translate("Storage", "文件已改变或不可安全读取：%1").arg(path);
  require(!expected.directory && inspect(path) == expected, error);
#ifdef Q_OS_WIN
  require(file.open(QIODevice::ReadOnly), error);
  const auto handle = reinterpret_cast<HANDLE>(_get_osfhandle(file.handle()));
  FILE_ID_INFO id{};
  require(GetFileInformationByHandleEx(handle, FileIdInfo, &id, sizeof(id)) &&
              id.VolumeSerialNumber == expected.id[0] &&
              std::memcmp(&expected.id[1], id.FileId.Identifier, sizeof(id.FileId.Identifier)) == 0,
          error);
#else
  const auto fd = ::open(QFile::encodeName(path).constData(), O_NOFOLLOW | O_RDONLY | O_CLOEXEC | O_NONBLOCK);
  if (fd < 0)
    throw Failure{error};
  if (!file.open(fd, QIODevice::ReadOnly, QFileDevice::AutoCloseHandle)) {
    ::close(fd);
    throw Failure{error};
  }
  struct stat actual{};
  require(::fstat(fd, &actual) == 0 && S_ISREG(actual.st_mode) &&
              FileIdentity{actual.st_dev, actual.st_ino, 0} == expected.id,
          error);
#endif
  require(file.size() == expected.size && inspect(path) == expected, error);
}
} // namespace

QByteArray readFile(const QString &path, const Stamp &stamp, const Cancel &cancel, qsizetype limit,
                    QCryptographicHash::Algorithm algorithm) {
  checkCancel(cancel);
  require(limit == 0 || stamp.size <= limit, QCoreApplication::translate("Storage", "清单过大，无法安全核对：%1").arg(path));
  QFile file(path);
  openChecked(file, stamp);
  QByteArray result;
  QCryptographicHash hash(algorithm);
  qint64 read = 0;
  while (read < stamp.size) {
    checkCancel(cancel);
    const auto block = file.read(qMin<qint64>(512 * 1024, stamp.size - read));
    require(!block.isEmpty(), QCoreApplication::translate("Storage", "读取文件失败：%1").arg(path));
    read += block.size();
    if (limit)
      result += block;
    else
      hash.addData(block);
  }
  require(file.error() == QFileDevice::NoError && file.size() == stamp.size && inspect(path) == stamp,
          QCoreApplication::translate("Storage", "读取期间文件已改变：%1").arg(path));
  return limit ? result : hash.result().toHex();
}

void checkSession(const QString &path) {
  QFile file(path);
  openChecked(file, inspect(path));
#ifdef Q_OS_WIN
  OVERLAPPED offset{};
  const auto handle = reinterpret_cast<HANDLE>(_get_osfhandle(file.handle()));
  const bool free = LockFileEx(handle, LOCKFILE_FAIL_IMMEDIATELY | LOCKFILE_EXCLUSIVE_LOCK, 0, 1, 0, &offset);
  if (free)
    UnlockFileEx(handle, 0, 1, 0, &offset);
#else
  struct flock request{};
  request.l_type = F_WRLCK;
  request.l_whence = SEEK_SET;
  const bool free = ::fcntl(file.handle(), F_OFD_GETLK, &request) == 0 && request.l_type == F_UNLCK &&
                    ::flock(file.handle(), LOCK_EX | LOCK_NB) == 0;
#endif
  require(free, QCoreApplication::translate("Storage", "检测到占用中的世界，请先退出游戏：%1").arg(path));
}

Catalog inventory(const Request &request, const Exclusions &ours, const Cancel &cancel,
                  QStringList &warnings) {
  namespace fs = std::filesystem;
  Catalog entries;
  std::set<FileIdentity> visited;
  auto paths = request.roots + request.installerWorkspaces.keys();
  for (const auto &base : std::as_const(paths)) {
    checkDirectory(base);
    const auto device = inspect(base);
#ifdef Q_OS_LINUX
    if (!device.mountId)
      warnings << QCoreApplication::translate("Storage", "无法确认这些文件是否在同一磁盘分区，只显示扫描结果：%1").arg(base);
#endif
    require(visited.insert(device.id).second, QCoreApplication::translate("Storage", "游戏目录或临时目录重复：%1").arg(base));
    entries.insert(base, device);
    QStringList pending{base};
    while (!pending.isEmpty()) {
      checkCancel(cancel);
      const auto directory = pending.takeLast();
      require(inspect(directory) == entries.value(directory),
              QCoreApplication::translate("Storage", "目录在扫描期间改变：%1").arg(directory));
      const bool atGameRoot = directory == base && request.roots.contains(base);
      std::error_code ec;
      for (fs::directory_iterator it(QDir(directory).filesystemAbsolutePath(), ec), end; !ec && it != end;
           it.increment(ec)) {
        checkCancel(cancel);
        // 游戏根下的 Java 运行时不参与存储统计或回收，也不检查其中的许可证链接。
        if (atGameRoot && it->path().filename() == "runtime")
          continue;
        require(entries.size() < 1000000, QCoreApplication::translate("Storage", "目录项过多，已停止扫描。"));
        const auto path = QFileInfo(it->path()).absoluteFilePath();
        try {
          require(safeName(QFileInfo(path).fileName()) &&
                      QFileInfo(path).filesystemFilePath() == it->path() &&
                      QFileInfo(path).absolutePath() == directory && path.count('/') - base.count('/') <= 128,
                  QCoreApplication::translate("Storage", "未识别的路径或目录过深：%1").arg(path));
          const auto stat = inspect(path);
          require(stat.id[0] == device.id[0] && stat.mountId == device.mountId,
                  QCoreApplication::translate("Storage", "目录内存在独立挂载点或无法确认挂载边界：%1").arg(path));
          if (ours.contains(path)) {
            require(ours.value(path) == stat.id, QCoreApplication::translate("Storage", "本次清理使用的锁文件或临时目录已被替换：%1").arg(path));
            continue;
          }
          if (stat.directory) {
            if (QFileInfo(path).fileName().startsWith(".zml-storage-") && warnings.size() < 50)
              warnings << QCoreApplication::translate("Storage", "上次清理未完成。请先检查以下临时目录中保留的原文件：%1").arg(path);
            require(visited.insert(stat.id).second, QCoreApplication::translate("Storage", "目录别名或循环：%1").arg(path));
            pending << path;
          }
          entries.insert(path, stat);
        } catch (const Failure &failure) {
          if (warnings.size() < 50)
            warnings << failure.message;
        }
      }
      if (ec && warnings.size() < 50)
        warnings << QCoreApplication::translate("Storage", "无法完整列出目录：%1").arg(directory);
    }
  }
  for (auto it = ours.cbegin(); it != ours.cend(); ++it)
    require(inspect(it.key()).id == it.value(), QCoreApplication::translate("Storage", "锁文件或临时目录已更改。"));
  return entries;
}
} // namespace zml::storage::detail
