#include "ModLibrary/InstanceModManager.hpp"
#include "ModLibrary/ModMetadata.hpp"
#include <QCoreApplication>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>

namespace {
using Result = std::expected<void, QString>;

bool usableDirectory(const QString &path) {
  const QFileInfo info(path);
  return !info.isSymLink() && !info.isJunction() &&
         (!info.exists() || info.isDir());
}

bool validJarName(const QString &name) {
  return name.endsWith(".jar", Qt::CaseInsensitive) && !name.contains('/') &&
         !name.contains('\\') && !name.contains(':') &&
         !name.contains(QChar::Null);
}

bool loaderMismatch(const QString &actual, const QString &expected) {
  if (actual.isEmpty() || expected.isEmpty() || actual == expected)
    return false;
  return !(actual == "legacy_forge" && expected == "forge");
}
} // namespace

InstanceModManager::InstanceModManager(QDir instance, ModLibrary library,
                                       InstanceModIndex index, QString loader)
    : instance(std::move(instance)), library(std::move(library)),
      index(std::move(index)), loader(std::move(loader)) {}

std::expected<InstanceModLock::Ptr, QString>
InstanceModManager::acquire() const {
  if (!index.isFor(instance) || !instance.exists() ||
      !usableDirectory(instance.absolutePath()) ||
      !usableDirectory(instance.filePath("zml")) ||
      !usableDirectory(instanceModDirectory(instance, true).path()) ||
      !usableDirectory(instanceModDirectory(instance, false).path()))
    return std::unexpected(QCoreApplication::translate("ModLibrary", "实例或模组目录已改变，无法操作。"));
  if (lock && lock->covers(instance))
    return lock;
  return InstanceModLock::acquire(instance);
}

Result InstanceModManager::reserve(InstanceModLock::Ptr existing) {
  if (existing && !existing->covers(instance))
    return std::unexpected(QCoreApplication::translate("ModLibrary", "模组操作不属于当前实例。"));
  lock = std::move(existing);
  auto held = acquire();
  if (!held)
    return std::unexpected(held.error());
  lock = std::move(*held);
  return {};
}

Result InstanceModManager::refresh() {
  const auto held = acquire();
  if (!held)
    return std::unexpected(held.error());
  const auto pathFor = [this](const InstalledModRecord &record) {
    return instanceModDirectory(instance, record.enabled)
        .filePath(record.fileName);
  };
  QHash<QString, InstalledModRecord> previous;
  for (const auto &rec : index.records(ModScope::All))
    previous.insert(pathFor(rec), rec);
  index.rebuild();
  if (const auto message = index.error(); !message.isEmpty())
    return std::unexpected(message);
  // 只更新外部新增、移动或替换的 JAR，避免每次打开列表都全盘计算摘要。
  for (const auto &rec : index.records(ModScope::All)) {
    const auto path = pathFor(rec);
    if (previous.take(path) == rec && !library.index.hashes(path).isEmpty())
      continue;
    if (const auto hashes = ModHashIndex::hashFile(path))
      library.index.recordMod(path, *hashes);
    else
      library.index.forget(path);
  }
  for (auto it = previous.cbegin(); it != previous.cend(); ++it)
    library.index.forget(it.key());
  return {};
}

InstanceModManager::Update
InstanceModManager::apply(Action action, const QList<InstalledModInfo> &rows,
                          const QStringList &paths) const {
  Update result;
  auto worker = *this;
  if (auto held = worker.reserve(lock); !held) {
    result.errors.append(held.error());
  } else if (auto scan = worker.refresh(); !scan) {
    result.errors.append(scan.error());
  } else if (action != Action::Scan) {
    const auto saved = index.batch([&](InstanceModIndex staged) {
      worker.index = std::move(staged);
      const auto report = [&](const QString &name, const Result &change) {
        if (change)
          ++result.completed;
        else
          result.errors.append(name + " · " + change.error());
      };
      if (action == Action::Import) {
        for (const auto &path : paths)
          report(QFileInfo(path).fileName(), worker.importLocal(path));
        return;
      }
      for (const auto &row : rows) {
        const auto &rec = row.record;
        if (action == Action::Uninstall) {
          report(rec.fileName, worker.uninstall(rec));
        } else {
          const bool enabled = action == Action::Toggle
                                   ? !rec.enabled
                                   : action == Action::Enable;
          if (enabled != rec.enabled)
            report(rec.fileName, worker.setEnabled(rec, enabled));
        }
      }
    });
    if (!saved)
      result.errors.append(QCoreApplication::translate("ModLibrary", "文件已更改，但未能保存模组列表。%1").arg(saved.error()));
  }
  result.items = list();
  return result;
}

QList<InstalledModInfo> InstanceModManager::list(ModScope scope) const {
  QList<InstalledModInfo> result;
  const auto records = index.records(ModScope::All);
  QHash<QString, QStringList> active;
  QSet<QString> enabledNames, disabledNames;
  for (const auto &rec : records) {
    (rec.enabled ? enabledNames : disabledNames).insert(rec.fileName);
    if (rec.enabled)
      for (const auto &id : rec.modIds)
        active[id].append(rec.fileName);
  }

  for (const auto &rec : records) {
    if (scope != ModScope::All && rec.enabled != (scope == ModScope::Enabled))
      continue;
    InstalledModInfo item;
    item.record = rec;
    item.absolutePath =
        instanceModDirectory(instance, rec.enabled).filePath(rec.fileName);
    auto entry = verify(rec);
    if (!entry) {
      item.warnings.append(entry.error());
    } else if (!entry->isEmpty()) {
      item.storage = ModStorage::LibraryLinked;
      item.record.libraryEntry = *entry;
      if (const auto count =
              hardLinkCount(QFileInfo(item.absolutePath).filesystemFilePath());
          count && *count)
        item.references = *count - 1;
    } else {
      item.storage = ModStorage::Local;
    }
    if ((rec.enabled ? disabledNames : enabledNames).contains(rec.fileName))
      item.warnings.append(QCoreApplication::translate("ModLibrary", "启用和禁用目录中存在同名文件。"));
    if (rec.modIds.isEmpty())
      item.warnings.append(QCoreApplication::translate("ModLibrary", "未找到可识别的模组说明文件，无法确认兼容性。"));
    if (loaderMismatch(rec.loader, loader))
      item.warnings.append(
          QCoreApplication::translate("ModLibrary", "模组声明的加载器 %1 与实例的 %2 不同。")
              .arg(rec.loader, loader));
    for (const auto &id : rec.modIds) {
      auto conflicts = active.value(id);
      if (rec.enabled)
        conflicts.removeAll(rec.fileName);
      if (!conflicts.isEmpty())
        item.warnings.append(QCoreApplication::translate("ModLibrary", "模组 ID 重复：%1（%2）")
                                 .arg(id, conflicts.join(", ")));
    }
    result.append(std::move(item));
  }
  return result;
}

std::expected<QString, QString>
InstanceModManager::verify(const InstalledModRecord &record) const {
  if (!index.isFor(instance) || !validJarName(record.fileName) ||
      !usableDirectory(instance.absolutePath()) ||
      !usableDirectory(instance.filePath("zml")))
    return std::unexpected(QCoreApplication::translate("ModLibrary", "无效的实例或模组路径。"));
  const QFileInfo file(instanceModDirectory(instance, record.enabled),
                       record.fileName);
  const auto identity = regularFileIdentity(file.filesystemFilePath());
  if (!identity || !record.identity || *identity != *record.identity ||
      file.size() != record.fileSize ||
      file.lastModified().toMSecsSinceEpoch() != record.lastModifiedMs)
    return std::unexpected(
        QCoreApplication::translate("ModLibrary", "文件已改变，请刷新后重试：%1").arg(record.fileName));
  return library.linkedEntry(file.absoluteFilePath(), record.libraryEntry);
}

Result InstanceModManager::setEnabled(InstalledModRecord record, bool enabled,
                                      const ModFile *expectedFile) const {
  const auto held = acquire();
  if (!held)
    return std::unexpected(held.error());
  auto entry = verify(record);
  if (!entry)
    return std::unexpected(entry.error());
  if (record.enabled == enabled)
    return {};
  const auto from = instanceModDirectory(instance, record.enabled);
  const auto to = instanceModDirectory(instance, enabled);
  if (expectedFile) {
    const auto checked =
        ModLibrary::checkFile(from.filePath(record.fileName), *expectedFile);
    if (!checked)
      return std::unexpected(checked.error());
  }
  if (to.exists(record.fileName))
    return std::unexpected(
        QCoreApplication::translate("ModLibrary", "目标已存在同名文件：%1").arg(record.fileName));
  if (auto moved = library.moveMod(record.fileName, from, to, *entry); !moved)
    return moved;
  record.libraryEntry = *entry;
  record.enabled = enabled;
  return index.upsert(std::move(record), true);
}

Result InstanceModManager::uninstall(const InstalledModRecord &record) const {
  const auto held = acquire();
  if (!held)
    return std::unexpected(held.error());
  auto entry = verify(record);
  if (!entry)
    return std::unexpected(entry.error());
  const auto target = instanceModDirectory(instance, record.enabled);
  const auto path = target.filePath(record.fileName);
  if (!entry->isEmpty()) {
    if (auto removed = library.uninstall(*entry, target); !removed) {
      // 可能仅最后一步库回收失败；不能再按路径删除其他文件。
      if (!QFileInfo::exists(path))
        (void)index.removeByFileName(record.fileName, record.enabled);
      return removed;
    }
  } else {
    if (!QFile::remove(path))
      return std::unexpected(QCoreApplication::translate("ModLibrary", "无法删除本地文件：%1").arg(path));
    library.index.forget(path);
  }
  return index.removeByFileName(record.fileName, record.enabled);
}

QStringList InstanceModManager::importWarnings(const QStringList &paths) const {
  QHash<QString, QString> active;
  for (const auto &rec : index.records())
    for (const auto &id : rec.modIds)
      active.insert(id, rec.fileName);
  QStringList warnings;
  for (const auto &path : paths) {
    const QFileInfo file(path);
    if (!file.isFile() || file.isSymLink() || file.isJunction())
      continue;
    const auto meta = readModMetadata(path);
    if (!meta) {
      warnings.append(
          QCoreApplication::translate("ModLibrary", "%1 · 未找到可识别的模组说明文件，无法确认兼容性。").arg(file.fileName()));
      continue;
    }
    if (loaderMismatch(meta->loader, loader))
      warnings.append(QCoreApplication::translate("ModLibrary", "%1 · 声明的加载器 %2 与实例的 %3 不同。")
                          .arg(file.fileName(), meta->loader, loader));
    for (const auto &id : meta->modIds) {
      if (active.contains(id))
        warnings.append(QCoreApplication::translate("ModLibrary", "%1 与 %2 的模组 ID 相同（%3）。")
                            .arg(file.fileName(), active.value(id), id));
      active.insert(id, file.fileName());
    }
  }
  return warnings;
}

Result InstanceModManager::importLocal(const QString &sourcePath) const {
  const auto held = acquire();
  if (!held)
    return std::unexpected(held.error());
  const QFileInfo source(sourcePath);
  const auto name = source.fileName();
  if (!validJarName(name) || source.isSymLink() || source.isJunction() ||
      !source.isFile() || source.size() <= 0)
    return std::unexpected(QCoreApplication::translate("ModLibrary", "请选择有效的本地 JAR 文件。"));
  const auto target = instanceModDirectory(instance, true);
  if (target.exists(name) || instanceModDirectory(instance, false).exists(name))
    return std::unexpected(
        QCoreApplication::translate("ModLibrary", "已存在同名模组，请先检查启用和禁用列表。"));
  if (!target.mkpath("."))
    return std::unexpected(QCoreApplication::translate("ModLibrary", "无法创建模组目录。"));

  // 先复制到实例内的临时目录，检查并发布同一份副本。不能硬链接用户的原文件。
  QTemporaryDir stage(target.filePath(".import-XXXXXX"));
  const auto temp = stage.filePath("payload");
  if (!stage.isValid() || !QFile::copy(source.absoluteFilePath(), temp))
    return std::unexpected(QCoreApplication::translate("ModLibrary", "无法暂存本地模组。"));
  const auto meta = readModMetadata(temp, true);
  if (!meta)
    return std::unexpected(
        QCoreApplication::translate("ModLibrary", "无法读取 JAR：%1").arg(meta.error()));
  const auto hashes = ModHashIndex::hashFile(temp);
  if (!hashes)
    return std::unexpected(hashes.error());

  const QFileInfo staged(temp);
  for (const auto &existing : index.records(ModScope::All)) {
    if (existing.fileSize != staged.size())
      continue;
    const auto path = instanceModDirectory(instance, existing.enabled)
                          .filePath(existing.fileName);
    if (auto other = ModHashIndex::hashFile(path); other && *hashes == *other)
      return std::unexpected(
          QCoreApplication::translate("ModLibrary", "已有相同内容的模组：%1").arg(existing.fileName));
  }
  const QFileInfo dest(target, name);
  if (auto published = moveFileNoReplace(staged.filesystemFilePath(),
                                         dest.filesystemFilePath());
      !published)
    return std::unexpected(
        QCoreApplication::translate("ModLibrary", "无法导入 %1：%2")
            .arg(name, QString::fromStdString(published.error().message())));
  library.index.recordMod(dest.absoluteFilePath(), *hashes);
  InstalledModRecord record;
  record.fileName = name;
  record.fileSize = dest.size();
  record.lastModifiedMs = dest.lastModified().toMSecsSinceEpoch();
  record.modIds = meta->modIds;
  record.loader = meta->loader;
  record.displayName = meta->displayName;
  record.version = meta->version;
  return index.upsert(std::move(record));
}
