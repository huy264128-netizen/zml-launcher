#include "ModLibrary/ModLibrary.hpp"
#include "File/HardLink.hpp"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLockFile>
#include <QRegularExpression>
#include <QTemporaryDir>

namespace {
template <class T> using Result = std::expected<T, QString>;

bool validFileName(const QString &name) {
  static const QRegularExpression invalid(
      QStringLiteral(
          R"rx([\x00-\x1f<>:"/\\|?*]|[. ]\z|\A(?:con|prn|aux|nul|com[1-9]|lpt[1-9])(?:\.|\z))rx"),
      QRegularExpression::CaseInsensitiveOption);
  return !name.isEmpty() && !name.contains(invalid);
}

QString originalName(const QString &key) {
  static const QRegularExpression pattern(
      QStringLiteral(R"(\A[a-zA-Z0-9_.-]+?--[0-9a-f]{64}--(.+)\z)"));
  const QString name = pattern.match(key).captured(1);
  return validFileName(name) ? name : QString{};
}

Result<QString> makeKey(const ModRef &ref, const ModFile &file) {
  static const QRegularExpression source(
      QStringLiteral(R"(\A[a-zA-Z0-9_.-]+\z)"));
  if (!source.match(ref.sourceId).hasMatch() || !validFileName(file.fileName))
    return std::unexpected(QCoreApplication::translate("ModLibrary", "模组来源或文件名无效。"));
  const QUrl url = file.urls.value(0);
  // 用户导入的资源 ZIP 以内容定位，不构造下载地址，也不把原始路径写入键。
  static const QRegularExpression sha256(QStringLiteral(R"(\A[0-9a-f]{64}\z)"));
  const bool localZip = ref.sourceId == "local" && file.urls.isEmpty() &&
                        file.fileName.endsWith(".zip", Qt::CaseInsensitive) &&
                        sha256.match(ref.releaseId).hasMatch() &&
                        ref.releaseId == file.hashes.value("sha256");
  if (!localZip && (!url.isValid() || url.host().isEmpty()))
    return std::unexpected(QCoreApplication::translate("ModLibrary", "未提供模组主文件的下载链接。"));

  // 以首个地址为主地址。有发布 ID 时忽略会过期的查询签名。
  // 没有发布 ID 时，查询参数可能是区分两个下载文件的唯一线索。
  const QJsonArray identity{
      ref.sourceId,
      ref.projectId,
      ref.releaseId,
      url.host(),
      url.port(),
      url.path(QUrl::FullyEncoded),
      ref.releaseId.isEmpty() ? url.query(QUrl::FullyEncoded) : QString{},
      file.fileName};
  const auto bytes = QJsonDocument(identity).toJson(QJsonDocument::Compact);
  const auto digest =
      QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
  const QString key =
      ref.sourceId + "--" + QString::fromLatin1(digest) + "--" + file.fileName;
  if (key.toUtf8().size() > 255)
    return std::unexpected(QCoreApplication::translate("ModLibrary", "共享资源库中的模组文件名过长。"));
  if (originalName(key) != file.fileName)
    return std::unexpected(QCoreApplication::translate("ModLibrary", "无法根据文件名确定共享资源库中的模组。"));
  return key;
}

Result<void> lockLibrary(const QDir &library, QLockFile &lock) {
  const QFileInfo info(library.path());
  if (info.isSymLink() || info.isJunction() || !library.mkpath("."))
    return std::unexpected(
        QCoreApplication::translate("ModLibrary", "共享资源库位置无效：%1").arg(library.path()));
  lock.setStaleLockTime(0);
  if (!lock.tryLock(30000))
    return std::unexpected(
        QCoreApplication::translate("ModLibrary", "无法锁定共享资源库，可能有其他任务正在使用：%1").arg(library.path()));
  return {};
}

Result<void> linkFile(const QString &source, const QString &destination) {
  const auto result =
      createHardLink(QFileInfo(source).filesystemFilePath(),
                     QFileInfo(destination).filesystemFilePath());
  if (!result)
    return std::unexpected(
        QCoreApplication::translate("ModLibrary", "无法为 %1 创建硬链接：%2")
            .arg(destination,
                 QString::fromStdString(result.error().message())));
  return {};
}

Result<std::uintmax_t> references(const QString &path) {
  const auto count = hardLinkCount(QFileInfo(path).filesystemFilePath());
  if (!count || *count == 0)
    return std::unexpected(
        QCoreApplication::translate("ModLibrary", "无法读取文件的硬链接数：%1").arg(path));
  return *count - 1;
}

Result<bool> removeUnused(const QString &path) {
  const auto refs = references(path);
  if (!refs)
    return std::unexpected(refs.error());
  if (*refs != 0)
    return false;
  if (!QFile::remove(path))
    return std::unexpected(
        QCoreApplication::translate("ModLibrary", "无法移除已不再使用的模组文件：%1").arg(path));
  return true;
}

bool validTarget(const QDir &target, const QDir &library) {
  const QFileInfo info(target.absolutePath());
  return !info.isSymLink() && !info.isJunction() && target != library;
}
} // namespace

Result<ModHashIndex::Hashes> ModLibrary::checkFile(const QString &path,
                                                   const ModFile &file) {
  const QFileInfo info(path);
  if (!info.isFile() || info.isSymLink() || info.isJunction() ||
      info.size() <= 0 || (file.size >= 0 && info.size() != file.size))
    return std::unexpected(
        QCoreApplication::translate("ModLibrary", "模组文件无效或大小不符：%1").arg(path));

  const auto hashes = ModHashIndex::hashFile(path);
  if (!hashes)
    return std::unexpected(
        QCoreApplication::translate("ModLibrary", "无法计算 %1 的文件校验值：%2").arg(path, hashes.error()));
  bool checked = false;
  for (auto it = file.hashes.cbegin(); it != file.hashes.cend(); ++it) {
    const auto digest = hashes->constFind(it.key().toLower());
    if (digest == hashes->cend())
      continue;
    if (*digest != it.value().toLower())
      return std::unexpected(
          QCoreApplication::translate("ModLibrary", "模组文件未通过校验：%1").arg(path));
    checked = true;
  }
  if (!checked && !file.hashes.isEmpty())
    return std::unexpected(QCoreApplication::translate("ModLibrary", "不支持此模组文件使用的校验方式。"));
  return hashes;
}

std::expected<ModLibrary::InstallResult, QString>
ModLibrary::install(const ModRef &ref, const ModFile &file,
                    const QDir &targetDirectory, const QString &downloadedPath,
                    bool reuseByHash) const {
  const auto key = makeKey(ref, file);
  if (!key)
    return std::unexpected(key.error());
  QLockFile lock(library.filePath(".lock"));
  if (auto locked = lockLibrary(library, lock); !locked)
    return std::unexpected(locked.error());
  if (!validTarget(targetDirectory, library))
    return std::unexpected(QCoreApplication::translate("ModLibrary", "模组的目标文件夹无效。"));

  const QString stored = library.filePath(*key);
  const QString target = targetDirectory.absoluteFilePath(file.fileName);
  const QFileInfo existing(target);
  const QFileInfo entry(stored);
  if (entry.isSymLink() || entry.isJunction())
    return std::unexpected(
        QCoreApplication::translate("ModLibrary", "共享资源库中的模组记录无效：%1").arg(stored));
  const bool cached = entry.exists();
  const bool occupied =
      existing.exists() || existing.isSymLink() || existing.isJunction();
  if (occupied) {
    auto same = isSameFile(QFileInfo(stored).filesystemFilePath(),
                           existing.filesystemFilePath());
    if (!same || !*same) {
      if (reuseByHash && !file.hashes.isEmpty() && checkFile(target, file))
        return InstallResult{{}, Status::AlreadyPresent, file.fileName};
      return std::unexpected(
          QCoreApplication::translate("ModLibrary", "模组目标位置已存在同名文件：%1").arg(target));
    }
  }
  if (!occupied && reuseByHash && !file.hashes.isEmpty()) {
    for (const auto &digest : file.hashes)
      for (const auto &path : index.find(digest).modFiles) {
        const QFileInfo local(path);
        if (local.absolutePath() == targetDirectory.absolutePath() &&
            local.suffix().compare("jar", Qt::CaseInsensitive) == 0 &&
            checkFile(path, file))
          return InstallResult{{}, Status::AlreadyPresent, local.fileName()};
      }
  }
  QString inputPath = downloadedPath;
  if (!cached && inputPath.isEmpty() && reuseByHash) {
    for (const auto &digest : file.hashes) {
      for (const auto &path : index.find(digest).libraryFiles) {
        if (auto checked = checkFile(path, file)) {
          const QFileInfo candidate(path);
          if (originalName(candidate.fileName()) == file.fileName) {
            if (!targetDirectory.mkpath("."))
              return std::unexpected(
                  QCoreApplication::translate("ModLibrary", "无法创建模组文件夹。"));
            if (auto linked = linkFile(path, target); !linked)
              return std::unexpected(linked.error());
            index.record(path, target, *checked);
            return InstallResult{candidate.fileName(), Status::Linked};
          }
          inputPath = path;
          break;
        }
      }
      if (!inputPath.isEmpty())
        break;
    }
  }
  if (!cached && inputPath.isEmpty())
    return InstallResult{*key, Status::NeedsDownload};
  if (!targetDirectory.mkpath("."))
    return std::unexpected(
        QCoreApplication::translate("ModLibrary", "无法创建模组文件夹。"));

  ModHashIndex::Hashes hashes;
  if (cached) {
    auto check = checkFile(stored, file);
    if (!check)
      return std::unexpected(check.error());
    hashes = *check;
    if (occupied) {
      index.record(stored, target, hashes);
      return InstallResult{*key, Status::AlreadyLinked};
    }
  } else {
    // 在库内校验独立副本，避免下载器重用暂存文件时改写已发布的实例。
    QTemporaryDir stage(library.filePath(".import-XXXXXX"));
    const QFileInfo input(inputPath);
    const QString staged = stage.filePath("payload");
    if (!stage.isValid() || !input.isFile() || input.isSymLink() ||
        !QFile::copy(inputPath, staged))
      return std::unexpected(QCoreApplication::translate("ModLibrary", "无法临时保存下载的模组文件。"));
    auto check = checkFile(staged, file);
    if (!check)
      return std::unexpected(check.error());
    hashes = *check;
    if (auto published = linkFile(staged, stored); !published)
      return std::unexpected(published.error());
  }

  if (auto linked = linkFile(stored, target); !linked) {
    if (!cached) {
      if (auto cleanup = removeUnused(stored); !cleanup)
        return std::unexpected(linked.error() + " " + cleanup.error());
      else if (*cleanup)
        index.forget(stored);
    }
    return std::unexpected(linked.error());
  }
  index.record(stored, target, hashes);
  return InstallResult{*key, Status::Linked};
}

std::expected<void, QString>
ModLibrary::uninstall(const QString &entryName,
                      const QDir &targetDirectory) const {
  const auto name = originalName(entryName);
  QLockFile lock(library.filePath(".lock"));
  if (auto locked = lockLibrary(library, lock); !locked)
    return std::unexpected(locked.error());
  if (name.isEmpty() || !validTarget(targetDirectory, library))
    return std::unexpected(
        QCoreApplication::translate("ModLibrary", "模组记录或目标文件夹无效。"));
  const QString stored = library.filePath(entryName);
  const QString target = targetDirectory.absoluteFilePath(name);
  const auto same = isSameFile(QFileInfo(stored).filesystemFilePath(),
                               QFileInfo(target).filesystemFilePath());
  if (!same || !*same)
    return std::unexpected(
        QCoreApplication::translate("ModLibrary", "此模组文件未链接到对应的共享资源：%1")
            .arg(target));
  if (!QFile::remove(target))
    return std::unexpected(QCoreApplication::translate("ModLibrary", "无法移除本实例的模组链接：%1").arg(target));
  index.forget(target);
  if (auto cleanup = removeUnused(stored); !cleanup)
    return std::unexpected(cleanup.error());
  else if (*cleanup)
    index.forget(stored);
  return {};
}

Result<QString> ModLibrary::linkedEntry(const QString &path,
                                        const QString &claimed) const {
  const QFileInfo target(path);
  const QFileInfo storage(library.path());
  if (!validTarget(target.dir(), library) || !target.isFile() ||
      target.isSymLink() || target.isJunction() || storage.isSymLink() ||
      storage.isJunction())
    return std::unexpected(
        QCoreApplication::translate("ModLibrary", "模组或共享资源库路径不可用：%1").arg(path));
  const auto matches = [&](const QString &key) {
    return originalName(key) == target.fileName() &&
           isSameFile(target.filesystemFilePath(),
                      QFileInfo(library.filePath(key)).filesystemFilePath()) ==
               true;
  };
  if (!claimed.isEmpty()) {
    if (matches(claimed))
      return claimed;
    return std::unexpected(
        QCoreApplication::translate("ModLibrary", "共享资源库链接已改变，已停止操作：%1").arg(path));
  }

  const auto count = hardLinkCount(target.filesystemFilePath());
  if (!count)
    return std::unexpected(QCoreApplication::translate("ModLibrary", "无法读取链接数：%1").arg(path));
  if (*count > 1) {
    // mods.json 被删除或由外部工具导入时，仍可按文件身份恢复关联。
    const auto digest = index.hashes(path).value("sha256");
    if (!digest.isEmpty()) {
      for (const auto &candidate : index.find(digest).libraryFiles) {
        const auto key = QFileInfo(candidate).fileName();
        if (matches(key))
          return key;
      }
    }
    for (const auto &key :
         library.entryList(QDir::Files | QDir::Hidden | QDir::NoSymLinks))
      if (matches(key))
        return key;
  }
  return QString{};
}

Result<void> ModLibrary::moveMod(const QString &fileName, const QDir &from,
                                 const QDir &to,
                                 const QString &entryName) const {
  if (!validFileName(fileName) || !validTarget(from, library) ||
      !validTarget(to, library))
    return std::unexpected(QCoreApplication::translate("ModLibrary", "无效的模组文件名或目录。"));
  const auto source = from.absoluteFilePath(fileName);
  const auto dest = to.absoluteFilePath(fileName);
  if (const auto link = linkedEntry(source, entryName); !link)
    return std::unexpected(link.error());
  if (!to.mkpath("."))
    return std::unexpected(QCoreApplication::translate("ModLibrary", "无法创建目录：%1").arg(to.path()));
  const auto hashes = index.hashes(source);
  const auto moved = moveFileNoReplace(QFileInfo(source).filesystemFilePath(),
                                       QFileInfo(dest).filesystemFilePath());
  if (!moved)
    return std::unexpected(
        QCoreApplication::translate("ModLibrary", "无法移动 %1：%2")
            .arg(fileName, QString::fromStdString(moved.error().message())));
  index.forget(source);
  if (!hashes.isEmpty())
    index.recordMod(dest, hashes);
  else if (const auto actual = ModHashIndex::hashFile(dest))
    index.recordMod(dest, *actual);
  return {};
}

std::expected<std::uintmax_t, QString>
ModLibrary::referenceCount(const QString &entryName) const {
  if (originalName(entryName).isEmpty())
    return std::unexpected(QCoreApplication::translate("ModLibrary", "模组文件名无效。"));
  QLockFile lock(library.filePath(".lock"));
  if (auto locked = lockLibrary(library, lock); !locked)
    return std::unexpected(locked.error());
  return references(library.filePath(entryName));
}

std::expected<qsizetype, QString> ModLibrary::collectUnused() const {
  QLockFile lock(library.filePath(".lock"));
  if (auto locked = lockLibrary(library, lock); !locked)
    return std::unexpected(locked.error());
  qsizetype removed = 0;
  for (const auto &name :
       library.entryList(QDir::Files | QDir::Hidden | QDir::NoSymLinks)) {
    if (originalName(name).isEmpty())
      continue;
    const auto result = removeUnused(library.filePath(name));
    if (!result)
      return std::unexpected(result.error());
    if (*result) {
      index.forget(library.filePath(name));
      ++removed;
    }
  }
  return removed;
}
