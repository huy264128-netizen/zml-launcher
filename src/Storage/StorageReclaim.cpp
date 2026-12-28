#include "StorageAudit_p.hpp"
#include "ModLibrary/InstanceMods.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QLocale>
#include <QLockFile>
#include <QSysInfo>
#include <QUuid>
#include <filesystem>
#include <optional>
#include <vector>
#ifdef Q_OS_WIN
#include <windows.h>
#include <cstring>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace zml::storage::detail {
namespace {
// 所有写操作先核实父目录，Linux 还以经 fstat 核对的目录描述符定位两端。
// 尤其不能对路径调用递归删除，或让跨卷的移动回退到复制再删除。
class Directory {
public:
  Directory(const QString &path, const FileIdentity &expected) : path(path) {
    checkDirectory(path);
#ifdef Q_OS_WIN
    require(directoryIdentity(QFileInfo(path).filesystemFilePath()) == expected,
            QCoreApplication::translate("Storage", "目录已改变：%1").arg(path));
#else
    handle = ::open(QFile::encodeName(path).constData(), O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC | O_RDONLY);
    struct stat info{};
    if (handle < 0 || ::fstat(handle, &info) != 0 || FileIdentity{info.st_dev, info.st_ino, 0} != expected) {
      if (handle >= 0)
        ::close(handle);
      throw Failure{QCoreApplication::translate("Storage", "无法安全打开目录：%1").arg(path)};
    }
#endif
  }
  Directory(const Directory &) = delete;
  Directory &operator=(const Directory &) = delete;
  ~Directory() {
#ifndef Q_OS_WIN
    ::close(handle);
#endif
  }

  QString child(const QString &name) const {
#ifdef Q_OS_WIN
    return path + '/' + name;
#else
    return "/proc/self/fd/" + QString::number(handle) + '/' + name;
#endif
  }

  bool create(const QString &name) const {
#ifdef Q_OS_WIN
    return QDir(path).mkdir(name);
#else
    return ::mkdirat(handle, QFile::encodeName(name).constData(), 0700) == 0;
#endif
  }

  bool move(const QString &name, const Directory &to) const {
#ifdef Q_OS_WIN
    return moveFileNoReplace(QFileInfo(child(name)).filesystemFilePath(),
                             QFileInfo(to.child(name)).filesystemFilePath())
        .has_value();
#else
    const auto encoded = QFile::encodeName(name);
    return ::renameat2(handle, encoded.constData(), to.handle, encoded.constData(), RENAME_NOREPLACE) == 0;
#endif
  }

  bool remove(const QString &name, const FileIdentity &expected, bool directory) const {
#ifdef Q_OS_WIN
    const auto file = QFileInfo(child(name)).filesystemFilePath();
    const auto handle =
        CreateFileW(file.c_str(), DELETE | FILE_READ_ATTRIBUTES, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                    FILE_FLAG_OPEN_REPARSE_POINT | (directory ? FILE_FLAG_BACKUP_SEMANTICS : 0), nullptr);
    if (handle == INVALID_HANDLE_VALUE)
      return false;
    FILE_ID_INFO id{};
    BY_HANDLE_FILE_INFORMATION meta{};
    FILE_DISPOSITION_INFO disposition{TRUE};
    const bool removed =
        GetFileInformationByHandle(handle, &meta) &&
        !(meta.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
        bool(meta.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == directory &&
        (directory || meta.nNumberOfLinks == 1) &&
        GetFileInformationByHandleEx(handle, FileIdInfo, &id, sizeof(id)) &&
        id.VolumeSerialNumber == expected[0] &&
        std::memcmp(&expected[1], id.FileId.Identifier, sizeof(id.FileId.Identifier)) == 0 &&
        SetFileInformationByHandle(handle, FileDispositionInfo, &disposition, sizeof(disposition));
    CloseHandle(handle);
    return removed;
#else
    const auto encoded = QFile::encodeName(name);
    struct stat info{};
    return ::fstatat(handle, encoded.constData(), &info, AT_SYMLINK_NOFOLLOW) == 0 &&
           FileIdentity{info.st_dev, info.st_ino, 0} == expected &&
           (directory ? S_ISDIR(info.st_mode) : (S_ISREG(info.st_mode) && info.st_nlink == 1)) &&
           ::unlinkat(handle, encoded.constData(), directory ? AT_REMOVEDIR : 0) == 0;
#endif
  }

private:
  QString path;
#ifndef Q_OS_WIN
  int handle = -1;
#endif
};

// Linux 上 QLockFile 析构只按路径删除。若第三方将锁移走并复用原路径，
// 释放时会误删替代文件。独占创建，持有 flock 和原文件描述符，按身份释放。
// 保留 QLockFile 的 PID、进程名、主机及系统标识，供启动器其他模块判占用。
class ReservationFile {
public:
  ReservationFile(const QFileInfo &target, const FileIdentity &parentId)
      : parent(target.absolutePath(), parentId), name(target.fileName()), lock(parent.child(name)) {}

  FileIdentity acquire(const QString &path) {
    const auto failed = QCoreApplication::translate("Storage", "无法锁定目录，请先关闭正在使用该目录的程序：%1").arg(path);
#ifdef Q_OS_WIN
    lock.setStaleLockTime(0);
    require(lock.tryLock(0), failed);
#else
    require(lock.open(QIODevice::WriteOnly | QIODevice::NewOnly,
                      QFileDevice::ReadOwner | QFileDevice::WriteOwner),
            failed);
    struct stat stat{};
    require(::fstat(lock.handle(), &stat) == 0 && S_ISREG(stat.st_mode), failed);
    owned = FileIdentity{stat.st_dev, stat.st_ino, 0};
    require(::flock(lock.handle(), LOCK_EX | LOCK_NB) == 0, failed);
    const auto record = QByteArray::number(QCoreApplication::applicationPid()) + '\n' +
                        QFileInfo(QCoreApplication::applicationFilePath()).fileName().toUtf8() + '\n' +
                        QSysInfo::machineHostName().toUtf8() + '\n' + QSysInfo::machineUniqueId() + '\n' +
                        QSysInfo::bootUniqueId() + '\n';
    require(lock.write(record) == record.size() && lock.flush(), failed);
#endif
    const auto stamp = inspect(path);
    require(!stamp.directory && stamp.links == 1, failed);
#ifndef Q_OS_WIN
    require(stamp.id == *owned, failed);
#endif
    return stamp.id;
  }

  ~ReservationFile() {
#ifndef Q_OS_WIN
    if (owned)
      parent.remove(name, *owned, false);
#endif
  }

private:
  Directory parent;
  QString name;
#ifdef Q_OS_WIN
  QLockFile lock;
#else
  QFile lock;
  std::optional<FileIdentity> owned;
#endif
};

struct Reservations {
  Request::Lease external;
  QList<InstanceModLock::Ptr> instances;
  std::vector<std::unique_ptr<ReservationFile>> files;
  Exclusions ours;

  Reservations(const Plan &plan, const Cancel &cancel) {
    if (plan.request.reserve) {
      auto token = plan.request.reserve(plan.request.roots);
      if (!token)
        throw Failure{QCoreApplication::translate("Storage", "其他任务正在使用此位置：%1").arg(token.error())};
      external = std::move(*token);
      require(bool(external), QCoreApplication::translate("Storage", "无法阻止其他任务写入，请稍后重试。"));
    }
    auto games = plan.games.values();
    games.sort();
    for (const auto &game : std::as_const(games)) {
      checkCancel(cancel);
      auto lock = InstanceModLock::acquire(QDir(game));
      if (!lock)
        throw Failure{lock.error()};
      instances << std::move(*lock);
    }
    auto paths = plan.locks.values();
    paths.sort();
    for (const auto &path : std::as_const(paths)) {
      checkCancel(cancel);
      verifyParents(plan.entries, path);
      const QFileInfo file(path);
      const auto parent = file.absolutePath();
      require(!file.exists() && !file.isSymLink() && !file.isJunction() && plan.entries.contains(parent),
              QCoreApplication::translate("Storage", "有其他任务正在运行，或锁路径已变化：%1").arg(path));
      auto lock = std::make_unique<ReservationFile>(file, plan.entries.value(parent).id);
      ours.insert(path, lock->acquire(path));
      files.emplace_back(std::move(lock));
    }
  }
};

struct Transfer {
  QString original;
  QString isolated;
  bool moved = false;
};

class Transaction {
public:
  Transaction(const Plan &plan, const QSet<Kind> &selection, Exclusions locks, const Cancel &cancel)
      : plan(plan), ignored(std::move(locks)), cancel(cancel) {
    for (auto it = plan.candidates.cbegin(); it != plan.candidates.cend(); ++it) {
      if (!selection.contains(it->kind))
        continue;
      for (const auto &file : it->files)
        moves.append({file, {}});
      emptyAfter << it->emptyAfter;
    }
  }

  Estimate execute(const Estimate &estimate) {
    const auto result = run([&] {
      isolate();
      revalidate();
      checkCancel(cancel);
      // 从这里开始不再接受取消。不可逆部分只处理已移入私有目录的预览文件。
      for (auto &move : moves) {
        const QFileInfo target(move.isolated);
        const auto &stamp = *plan.entries.constFind(move.original);
        Directory dir(target.absolutePath(), ignored.value(target.absolutePath()));
        require(inspect(move.isolated) == stamp && dir.remove(target.fileName(), stamp.id, false),
                QCoreApplication::translate("Storage", "无法删除已移到清理临时目录的文件：%1").arg(move.isolated));
        move.moved = false;
        ++removed;
      }
      return estimate;
    });
    if (!result) {
      auto message = result.error();
      if (removed)
        message += QCoreApplication::translate("Storage", " 已永久删除 %1 个文件，无法恢复。")
                       .arg(QLocale().toString(removed));
      const auto errors = restore();
      if (!errors.isEmpty())
        message += QCoreApplication::translate("Storage", " 无法将以下文件放回原处，请保留并检查：%1")
                       .arg(QDir::toNativeSeparators(errors.join(", ")));
      else if (removed < moves.size())
        message += QCoreApplication::translate("Storage", " 其余文件已保留。");
      throw Failure{message};
    }
    auto errors = removeEmptyStages();
    for (const auto &path : std::as_const(emptyAfter)) {
      if (!removeDirectory(path, plan.entries.value(path).id))
        errors << path;
    }
    require(errors.isEmpty(),
            QCoreApplication::translate("Storage", "已删除 %1 个文件，但无法移除以下空目录：%2")
                .arg(QLocale().toString(removed), QDir::toNativeSeparators(errors.join(", "))));
    return *result;
  }

private:
  const Plan &plan;
  Exclusions ignored;
  const Cancel &cancel;
  QList<Transfer> moves;
  QStringList emptyAfter;
  QMap<QString, QString> stages;
  qsizetype removed = 0;

  void isolate() {
    for (auto &move : moves) {
      checkCancel(cancel);
      verifyParents(plan.entries, move.original);
      const QFileInfo source(move.original);
      const auto parent = source.absolutePath();
      const auto &stamp = *plan.entries.constFind(move.original);
      Directory dir(parent, plan.entries.value(parent).id);
      if (!stages.contains(parent)) {
        const auto name = ".zml-storage-" + QUuid::createUuid().toString(QUuid::Id128);
        const auto stage = parent + '/' + name;
        require(dir.create(name), QCoreApplication::translate("Storage", "无法创建清理所需的临时目录：%1").arg(stage));
        stages.insert(parent, stage);
        const auto created = inspect(stage);
        require(created.directory, QCoreApplication::translate("Storage", "清理所用的临时目录已被替换。"));
        ignored.insert(stage, created.id);
      }
      const auto stage = stages.value(parent);
      Directory destination(stage, ignored.value(stage));
      move.isolated = stage + '/' + source.fileName();
      require(stamp.links == 1 && inspect(move.original) == stamp && dir.move(source.fileName(), destination),
              QCoreApplication::translate("Storage", "文件已变化，或无法移到清理用的临时目录：%1").arg(move.original));
      move.moved = true;
      require(inspect(move.isolated) == stamp, QCoreApplication::translate("Storage", "移入清理用的临时目录后，文件与扫描记录不符。"));
    }
  }

  void verifyStages() const {
    // 根目录扫描跳过本次隔离区，因此在提交前单独核实其中没有任何新增条目。
    namespace fs = std::filesystem;
    QSet<QString> expected;
    for (const auto &move : moves)
      expected.insert(move.isolated);
    for (const auto &stage : stages) {
      checkCancel(cancel);
      const auto error = QCoreApplication::translate("Storage", "清理用的临时目录内容或权限已变化：%1").arg(stage);
      require(inspect(stage).id == ignored.value(stage), error);
#ifndef Q_OS_WIN
      require(::access(QFile::encodeName(stage).constData(), W_OK | X_OK) == 0, error);
#endif
      std::error_code ec;
      for (fs::directory_iterator it(QDir(stage).filesystemAbsolutePath(), ec), end; !ec && it != end;
           it.increment(ec)) {
        checkCancel(cancel);
        require(expected.remove(QFileInfo(it->path()).absoluteFilePath()), error);
      }
      require(!ec, error);
    }
    require(expected.isEmpty(), QCoreApplication::translate("Storage", "等待删除的文件已被移动、删除或改名。"));
  }

  void revalidate() {
    // 先读可能很大的隔离对象，再核实保留策略、目录和会话，缩短最后一次检查到提交的间隔。
    for (const auto &move : std::as_const(moves)) {
      const auto stage = QFileInfo(move.isolated).absolutePath();
      verifyParents(plan.entries, move.original);
      require(inspect(stage).id == ignored.value(stage) &&
                  readFile(move.isolated, plan.entries.value(move.original), cancel) ==
                      plan.hashes.value(move.original),
              QCoreApplication::translate("Storage", "等待删除的文件已变化：%1").arg(move.original));
    }
    verifyReferences(plan);
    QStringList warnings;
    const auto actual = inventory(plan.request, ignored, cancel, warnings);
    require(warnings.isEmpty() && actual.size() + moves.size() == plan.entries.size(),
            QCoreApplication::translate("Storage", "准备清理时，目录、文件使用情况或锁定状态已变化。"));
    for (auto it = actual.begin(); it != actual.end(); ++it) {
      checkCancel(cancel);
      const auto expected = plan.entries.constFind(it.key());
      require(expected != plan.entries.cend() && expected.value() == it.value(),
              QCoreApplication::translate("Storage", "准备清理时发现文件或目录已变化：%1").arg(it.key()));
      if (it.key().endsWith("/session.lock", Qt::CaseInsensitive) &&
          it.key().contains("/saves/", Qt::CaseInsensitive))
        checkSession(it.key());
      if (plan.hashes.contains(it.key())) {
        verifyParents(plan.entries, it.key());
        require(readFile(it.key(), it.value(), cancel) == plan.hashes.value(it.key()),
                QCoreApplication::translate("Storage", "准备清理时，记录文件使用情况的清单已变化：%1").arg(it.key()));
      }
    }
    verifyStages();
    for (const auto &move : std::as_const(moves)) {
      verifyParents(plan.entries, move.original);
      require(!actual.contains(move.original) && inspect(move.isolated) == plan.entries.value(move.original),
              QCoreApplication::translate("Storage", "等待删除的文件或其原始路径已变化：%1").arg(move.original));
    }
    for (auto it = ignored.cbegin(); it != ignored.cend(); ++it) {
      const auto stamp = inspect(it.key());
      require(stamp.id == it.value() && (stamp.directory || stamp.links == 1),
              QCoreApplication::translate("Storage", "删除前发现锁文件或清理用的临时目录已变化。"));
    }
  }

  bool removeDirectory(const QString &path, FileIdentity id) const {
    return run([&] {
             const QFileInfo info(path);
             const auto parent = info.absolutePath();
             verifyParents(plan.entries, path);
             Directory dir(parent, plan.entries.value(parent).id);
             return dir.remove(info.fileName(), id, true);
           })
        .value_or(false);
  }

  QStringList removeEmptyStages() {
    QStringList failed;
    for (const auto &stage : std::as_const(stages))
      if (!removeDirectory(stage, ignored.value(stage)))
        failed << stage;
    return failed;
  }

  QStringList restore() {
    QStringList failed;
    for (auto it = moves.crbegin(); it != moves.crend(); ++it) {
      if (!it->moved)
        continue;
      const bool ok = run([&] {
                        verifyParents(plan.entries, it->original);
                        const QFileInfo file(it->original);
                        const auto parent = file.absolutePath();
                        const auto stage = QFileInfo(it->isolated).absolutePath();
                        Directory source(stage, ignored.value(stage));
                        Directory destination(parent, plan.entries.value(parent).id);
                        return inspect(it->isolated).id == plan.entries.value(it->original).id &&
                               source.move(file.fileName(), destination);
                      }).value_or(false);
      if (!ok)
        failed << it->isolated;
    }
    return failed + removeEmptyStages();
  }
};
} // namespace

Estimate collect(const Plan &plan, const QSet<Kind> &selection, const Cancel &cancel) {
  checkCancel(cancel);
  for (const auto kind : selection)
    require(kind == Kind::ManagedVersion || kind == Kind::ModLibrary || kind == Kind::SnapshotObject ||
                kind == Kind::Download,
            QCoreApplication::translate("Storage", "云端历史记录和无法识别的文件不能清理。"));
  const auto estimate = plan.report.estimate(selection);
  require(estimate.items > 0 && plan.report.warnings.isEmpty(), QCoreApplication::translate("Storage", "所选类别中没有可以安全删除的文件。"));
  Reservations locks(plan, cancel);
  const auto current = scan(plan.request, locks.ours, cancel);
  if (!current->report.warnings.isEmpty())
    throw Failure{current->report.warnings.first()};
  require(current->entries == plan.entries && current->hashes == plan.hashes &&
              current->games == plan.games && current->locks == plan.locks && current->refs == plan.refs &&
              current->candidates == plan.candidates,
          QCoreApplication::translate("Storage", "扫描后文件、使用情况或目录发生了变化。请重新扫描并确认。"));
  Transaction transaction(plan, selection, locks.ours, cancel);
  return transaction.execute(estimate);
}
} // namespace zml::storage::detail

namespace zml::storage {
Result<Estimate> reclaim(const Preview &preview, const QSet<Kind> &selection, Confirmation confirmation,
                         Cancel cancel) {
  return detail::run([&] {
    detail::require(confirmation == Confirmation::DeletePermanently && bool(preview.plan),
                    QCoreApplication::translate("Storage", "尚未确认永久删除，所有文件均已保留。"));
    return detail::collect(*preview.plan, selection, cancel);
  });
}
} // namespace zml::storage
