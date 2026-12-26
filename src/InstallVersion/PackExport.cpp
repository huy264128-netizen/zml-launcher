#include "File/ResourceZip.hpp"
#include "ModLibrary/InstanceMods.hpp"
#include "PackExport_p.hpp"
#include <QCoreApplication>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QTemporaryFile>
#include <algorithm>
#include <archive.h>
#include <archive_entry.h>

namespace pe = zml::packexport;

struct PackExport::Plan {
  QDir game;
  pe::Snapshot snapshot;
  QList<File> files;
  QList<Issue> unresolved;
};

pe::Result<PackExport> PackExport::preview(const QDir &game, Lookup lookup, std::stop_token cancel) {
  auto plan = std::make_shared<Plan>();
  plan->game = QDir(game.absolutePath());
  {
    auto lease = InstanceModLock::acquire(plan->game);
    if (!lease)
      return std::unexpected(lease.error());
    auto snapshot = pe::scan(plan->game, cancel);
    if (!snapshot)
      return std::unexpected(snapshot.error());
    plan->snapshot = std::move(*snapshot);
  }
  plan->unresolved = plan->snapshot.unresolved;
  auto files = pe::resolve(plan->snapshot, lookup, plan->unresolved, cancel);
  if (!files)
    return std::unexpected(files.error());
  if (cancel.stop_requested())
    return pe::cancelled();
  plan->files = std::move(*files);
  std::ranges::sort(plan->files, {}, &File::path);
  std::ranges::sort(plan->unresolved, {}, &Issue::path);
  return PackExport(std::move(plan));
}

const QJsonObject &PackExport::dependencies() const { return plan->snapshot.dependencies; }
const QList<PackExport::File> &PackExport::files() const { return plan->files; }
const QList<PackExport::Issue> &PackExport::unresolved() const { return plan->unresolved; }
const QList<PackExport::Issue> &PackExport::excluded() const { return plan->snapshot.excluded; }
const QList<PackExport::Override> &PackExport::candidates() const { return plan->snapshot.candidates; }

QString PackExport::manualChecklist() const {
  if (unresolved().isEmpty())
    return {};
  QStringList lines{QCoreApplication::translate("InstallVersion", "此 .mrpack 不完整。请按原项目许可核对并手动补装以下项目：")};
  for (const auto &issue : unresolved())
    lines.append(issue.path + " — " + issue.reason);
  return lines.join('\n');
}

pe::Result<QJsonObject> PackExport::manifest(const QString &name, const QString &versionId) const {
  static const QRegularExpression invalid(R"([\p{C}])");
  static const QRegularExpression identifier(R"(\A[A-Za-z0-9][A-Za-z0-9._+-]{0,127}\z)");
  if (name.trimmed().isEmpty() || name.trimmed() != name || name.toUtf8().size() > 200 ||
      name.contains(invalid) || !ResourceZip::validName(name))
    return std::unexpected(QCoreApplication::translate("InstallVersion", "请输入可用作文件名的整合包名称（最多 200 个 UTF-8 字节）。"));
  if (!versionId.contains(identifier) || versionId.endsWith('.'))
    return std::unexpected(QCoreApplication::translate("InstallVersion", "请填写包版本号，如 1.0.0。允许字母、数字及 . _ + -。"));

  QJsonArray entries;
  for (const auto &file : files())
    entries.append(file.entry);
  QJsonObject index{{"formatVersion", 1}, {"game", "minecraft"}, {"versionId", versionId},
                    {"name", name},       {"files", entries},    {"dependencies", dependencies()}};
  if (!unresolved().isEmpty()) {
    index.insert("name", QCoreApplication::translate("InstallVersion", "[不完整] ") + name);
    index.insert("summary",
                 QCoreApplication::translate("InstallVersion", "不完整的整合包。有 %1 项需要手动核对或补装，请联系导出者获取清单。")
                     .arg(unresolved().size()));
  }
  if (QJsonDocument(index).toJson().size() > 16 * 1024 * 1024)
    return std::unexpected(QCoreApplication::translate("InstallVersion", "整合包清单超过导入器的 16 MiB 限制。"));
  return index;
}

namespace {
using Contents = QMap<QString, QByteArray>;

la_ssize_t writeBlock(archive *, void *target, const void *data, size_t size) {
  const auto written = static_cast<QFile *>(target)->write(static_cast<const char *>(data), qint64(size));
  return written == qint64(size) ? written : -1;
}

pe::Result<void> writeZip(QFile &output, const Contents &contents, std::stop_token cancel) {
  std::unique_ptr<archive, decltype(&archive_write_free)> writer(archive_write_new(), archive_write_free);
  auto *zip = writer.get();
  if (!zip || archive_write_set_format_zip(zip) != ARCHIVE_OK ||
      archive_write_set_options(zip, "zip:hdrcharset=UTF-8") != ARCHIVE_OK ||
      archive_write_set_bytes_in_last_block(zip, 1) != ARCHIVE_OK ||
      archive_write_open(zip, &output, nullptr, writeBlock, nullptr) != ARCHIVE_OK)
    return std::unexpected(QCoreApplication::translate("InstallVersion", "无法创建 .mrpack ZIP 归档。"));
  for (auto it = contents.cbegin(); it != contents.cend(); ++it) {
    if (cancel.stop_requested())
      return pe::cancelled();
    std::unique_ptr<archive_entry, decltype(&archive_entry_free)> header(archive_entry_new(),
                                                                         archive_entry_free);
    if (!header)
      return std::unexpected(QCoreApplication::translate("InstallVersion", "无法创建 ZIP 文件条目。"));
    const auto path = it.key().toUtf8();
    const auto &bytes = it.value();
    archive_entry_set_pathname_utf8(header.get(), path.constData());
    archive_entry_set_size(header.get(), bytes.size());
    archive_entry_set_filetype(header.get(), AE_IFREG);
    archive_entry_set_perm(header.get(), 0644);
    if (archive_write_header(zip, header.get()) != ARCHIVE_OK ||
        archive_write_data(zip, bytes.constData(), bytes.size()) != bytes.size() ||
        archive_write_finish_entry(zip) != ARCHIVE_OK)
      return std::unexpected(QCoreApplication::translate("InstallVersion", "无法写入条目：%1").arg(it.key()));
  }
  if (archive_write_close(zip) != ARCHIVE_OK || !output.flush())
    return std::unexpected(QCoreApplication::translate("InstallVersion", "无法完成 ZIP 归档，请确认磁盘空间。"));
  return {};
}

pe::Result<FileIdentity> outputDirectory(const QFileInfo &destination, const QDir &game) {
  const auto folder = destination.absolutePath();
  const auto name = destination.fileName();
  const auto root = QFileInfo(QFileInfo(game.absolutePath()).dir().absolutePath()).dir().absolutePath();
  const QFileInfo parent(folder);
  const auto identity = directoryIdentity(parent.filesystemFilePath());
  if (!destination.isAbsolute() || QDir::cleanPath(destination.filePath()) != destination.filePath() ||
      !ResourceZip::validName(name) || name.size() <= 7 || !name.endsWith(".mrpack", Qt::CaseInsensitive) ||
      !identity || parent.canonicalFilePath() != folder || parent.isSymLink() || parent.isJunction())
    return std::unexpected(QCoreApplication::translate("InstallVersion", "请选择现有目录中的 .mrpack 新文件，不能使用链接或相对路径。"));
  if (folder.compare(root, Qt::CaseInsensitive) == 0 || folder.startsWith(root + '/', Qt::CaseInsensitive))
    return std::unexpected(QCoreApplication::translate("InstallVersion", "请将整合包保存到游戏根目录以外。"));
  if (destination.exists() || destination.isSymLink() || destination.isJunction())
    return std::unexpected(QCoreApplication::translate("InstallVersion", "目标已存在，未覆盖。请更换文件名。"));
  return *identity;
}
} // namespace

pe::Result<void> PackExport::write(const Selection &selection, const QString &absolutePath,
                                   std::stop_token cancel) const {
  if (cancel.stop_requested())
    return pe::cancelled();
  if (!unresolved().isEmpty() && !selection.allowIncomplete)
    return std::unexpected(QCoreApplication::translate("InstallVersion", "部分文件无法自动打包。请先处理，或确认导出不完整的整合包。"));
  const auto index = manifest(selection.name, selection.versionId);
  if (!index)
    return std::unexpected(index.error());
  // 只取已筛选、已预览的内存快照。用户传入的路径永远不参与磁盘文件打开。
  Contents contents{{"modrinth.index.json", QJsonDocument(*index).toJson()}};
  for (const auto &item : candidates())
    if (selection.overrides.contains(item.path))
      contents.insert("overrides/" + item.path, item.utf8);
  if (contents.size() != 1 + selection.overrides.size())
    return std::unexpected(QCoreApplication::translate("InstallVersion", "选中的配置未通过本次预览，请重新选择。"));

  const QFileInfo target(absolutePath);
  const auto parent = outputDirectory(target, plan->game);
  if (!parent)
    return std::unexpected(parent.error());
  auto lease = InstanceModLock::acquire(plan->game);
  if (!lease)
    return std::unexpected(lease.error());

  QTemporaryFile temp(target.dir().filePath(".zml-mrpack-XXXXXX"));
  if (!temp.open())
    return std::unexpected(QCoreApplication::translate("InstallVersion", "无法创建导出暂存文件，请检查目标目录权限。"));
  const QFileInfo staged(temp.fileName());
  const auto identity = regularFileIdentity(staged.filesystemFilePath());
  if (!identity)
    return std::unexpected(QCoreApplication::translate("InstallVersion", "无法确认导出暂存文件。"));
  if (auto saved = writeZip(temp, contents, cancel); !saved)
    return saved;
  temp.close();

  // 回读每一个 ZIP 条目，确保实际输出等于预览，且没有额外文件。
  Contents checked;
  auto verified = ResourceZip::visit(staged.absoluteFilePath(),
                                     [&](const QString &path) -> ResourceZip::Result<ResourceZip::Output> {
                                       if (cancel.stop_requested())
                                         return pe::cancelled();
                                       if (!contents.contains(path))
                                         return std::unexpected(QCoreApplication::translate("InstallVersion", "归档出现预览以外的条目。"));
                                       return ResourceZip::Output{{}, &checked[path]};
                                     });
  if (!verified)
    return verified;
  if (checked != contents)
    return std::unexpected(QCoreApplication::translate("InstallVersion", "写入的文件与预览内容不一致。"));

  const auto current = pe::scan(plan->game, cancel);
  if (!current)
    return std::unexpected(current.error());
  if (*current != plan->snapshot)
    return std::unexpected(QCoreApplication::translate("InstallVersion", "实例内容、版本或来源记录发生了变化，请重新预览。"));
  if (outputDirectory(QFileInfo(absolutePath), plan->game) != parent ||
      regularFileIdentity(staged.filesystemFilePath()) != identity ||
      hardLinkCount(staged.filesystemFilePath()) != 1)
    return std::unexpected(QCoreApplication::translate("InstallVersion", "目标位置或暂存文件已改变，请重新选择输出位置。"));
  if (cancel.stop_requested())
    return pe::cancelled();
  // 同目录原子发布，目标即使在最后一次检查后出现也不会被覆盖。
  if (!moveFileNoReplace(staged.filesystemFilePath(), target.filesystemFilePath()))
    return std::unexpected(QCoreApplication::translate("InstallVersion", "无法保存整合包，请检查文件是否被占用，以及是否有目录写入权限。"));
  temp.setAutoRemove(false);
  return {};
}
