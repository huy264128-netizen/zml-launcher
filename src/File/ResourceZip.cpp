#include "File/ResourceZip.hpp"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSet>
#include <archive.h>
#include <archive_entry.h>
#include <memory>

namespace ResourceZip {
bool validName(const QString &name) {
  static const QRegularExpression invalid(
      R"rx([\x00-\x1f<>:"/\\|?*]|[. ]\z|\A(?:con|prn|aux|nul|com[1-9]|lpt[1-9])(?:\.|\z))rx",
      QRegularExpression::CaseInsensitiveOption);
  return !name.isEmpty() && name.toUtf8().size() <= 255 &&
         !name.contains(QChar::ReplacementCharacter) && !name.contains(invalid);
}

bool validPath(const QString &relative) {
  if (relative.isEmpty() || relative.size() > 1024)
    return false;
  for (const auto &part : relative.split('/'))
    if (!validName(part))
      return false;
  return true;
}

Result<void> visit(const QString &path, const Select &select, int *entryCount) {
  constexpr qint64 limit = 4LL * 1024 * 1024 * 1024;
  const auto invalid = std::unexpected(QCoreApplication::translate("File",
      "ZIP 损坏、包含链接或不安全的路径、条目重复，或超出解压限制。"));
  const QFileInfo input(path);
  if (!input.isFile() || input.isSymLink() || input.isJunction() ||
      input.size() <= 0 || input.size() > limit)
    return invalid;
  std::unique_ptr<archive, decltype(&archive_read_free)> reader(
      archive_read_new(), archive_read_free);
  auto *zip = reader.get();
  if (!zip || archive_read_support_format_zip(zip) != ARCHIVE_OK)
    return invalid;
#ifdef Q_OS_WIN
  const int opened =
      archive_read_open_filename_w(zip, path.toStdWString().c_str(), 65536);
#else
  const int opened = archive_read_open_filename(
      zip, QFile::encodeName(path).constData(), 65536);
#endif
  if (opened != ARCHIVE_OK)
    return invalid;
  qint64 declared = 0, extracted = 0;
  QSet<QString> paths;
  archive_entry *entry = nullptr;
  int code = 0, count = 0;
  while ((code = archive_read_next_header(zip, &entry)) == ARCHIVE_OK) {
    if (++count > 50000 || archive_entry_symlink(entry) ||
        archive_entry_hardlink(entry) || archive_entry_is_encrypted(entry))
      return invalid;
    auto name = QString::fromUtf8(archive_entry_pathname_utf8(entry));
    const bool directory = archive_entry_filetype(entry) == AE_IFDIR;
    if (directory && name.endsWith('/'))
      name.chop(1);
    const auto key =
        name.normalized(QString::NormalizationForm_C).toCaseFolded();
    if (!validPath(name) || paths.contains(key))
      return invalid;
    paths.insert(key);
    if (directory)
      continue;
    const auto size = archive_entry_size(entry);
    if (archive_entry_filetype(entry) != AE_IFREG || size < 0 ||
        size > limit - declared)
      return invalid;
    declared += size;
    auto output = select(name);
    if (!output)
      return std::unexpected(output.error());
    QFile file;
    if (!output->path.isEmpty()) {
      file.setFileName(output->path);
      if (!QDir().mkpath(QFileInfo(file).absolutePath()) ||
          !file.open(QIODevice::WriteOnly | QIODevice::NewOnly))
        return std::unexpected(QCoreApplication::translate("File", "无法创建临时 ZIP 文件：%1").arg(name));
    } else if (!output->bytes && !output->verify) {
      continue;
    }
    char buffer[65536];
    for (;;) {
      const auto n = archive_read_data(zip, buffer, sizeof buffer);
      if (n == 0)
        break;
      if (n < 0 || (extracted += n) > limit)
        return invalid;
      if (output->bytes) {
        if (output->bytes->size() + n > qMin<qsizetype>(output->byteLimit, 16 * 1024 * 1024))
          return invalid;
        output->bytes->append(buffer, n);
      }
      if (file.isOpen() && file.write(buffer, n) != n)
        return std::unexpected(file.errorString());
    }
    if (file.isOpen() && !file.flush())
      return std::unexpected(file.errorString());
  }
  if (code != ARCHIVE_EOF || !count)
    return invalid;
  if (entryCount)
    *entryCount = count;
  return {};
}
} // namespace ResourceZip
