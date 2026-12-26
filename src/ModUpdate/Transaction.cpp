#include "ModLibrary/ModMetadata.hpp"
#include "Transaction_p.hpp"
#include <QCoreApplication>
#include <QDateTime>
#include <QFile>
#include <QJsonDocument>
#include <QSaveFile>
#include <algorithm>

namespace ModUpdate {
namespace {
Result<void> writeFile(const QString &path, const QByteArray &bytes) {
  QSaveFile output(path);
  if (!QDir().mkpath(QFileInfo(path).absolutePath()) ||
      !output.open(QIODevice::WriteOnly) ||
      output.write(bytes) != bytes.size() || !output.commit())
    return std::unexpected(QCoreApplication::translate("ModUpdate", "无法保存更新记录的临时副本：%1").arg(output.errorString()));
  return {};
}

Result<void> changed(const QString &path) {
  return std::unexpected(
      QCoreApplication::translate("ModUpdate", "预览后文件或路径已改变，请重新检查：%1").arg(path));
}

QStringList jars(const QDir &directory) {
  auto files = directory.entryList(QDir::Files | QDir::Hidden | QDir::System,
                                   QDir::NoSort);
  files.removeIf([](const QString &name) {
    return !name.endsWith(".jar", Qt::CaseInsensitive);
  });
  files.sort();
  return files;
}
} // namespace

Result<void> Transaction::checkState(bool final) const {
  const auto &t = plan->target;
  if (cancelled(cancel))
    return std::unexpected(QCoreApplication::translate("ModUpdate", "已取消，未更改实例。"));
  if (auto valid = checkTarget(t); !valid)
    return valid;
  if (t.index.records(ModScope::All) != plan->records)
    return changed("zml/mods.json");
  if (plan->kind == Details::Kind::Mods &&
      !plan->guards.contains(manifestPath) &&
      occupied(t.instance.filePath(manifestPath)))
    return changed(manifestPath);
  InstanceModManager manager(t.instance, t.library(), t.index);
  QStringList enabled, disabled;
  for (const auto &rec : plan->records) {
    if (auto valid = manager.verify(rec); !valid)
      return std::unexpected(valid.error());
    (rec.enabled ? enabled : disabled).append(rec.fileName);
  }
  enabled.sort();
  disabled.sort();
  if (enabled != jars(instanceModDirectory(t.instance, true)) ||
      disabled != jars(instanceModDirectory(t.instance, false)))
    return changed("mods");
  for (auto it = plan->changes.cbegin(); it != plan->changes.cend(); ++it) {
    const auto path = it.key();
    const auto absolute = t.instance.filePath(path);
    if ((path != manifestPath && !packPath(path)) ||
        !safeParents(t.instance, path))
      return changed(path);
    if (it->before) {
      // 初次校验在 prepare 收集撤销摘要时完成，发布前再次验证。
      if (final && !fingerprint(absolute, &*it->before))
        return changed(path);
    } else if (occupied(absolute))
      return changed(path);
    if (final && it->after &&
        (!safeParents(incoming, path) ||
         !fingerprint(incoming.filePath(path), &it->after->file)))
      return changed(path);
  }
  if (final) {
    for (auto it = plan->guards.cbegin(); it != plan->guards.cend(); ++it)
      if (!safeParents(t.instance, it.key()) ||
          !fingerprint(t.instance.filePath(it.key()), &it.value()))
        return changed(it.key());
    const auto latest = readHistory(t);
    if (!latest || latest->id != previous.id ||
        latest->files != previous.files ||
        latest->runtime != previous.runtime ||
        latest->inventory != previous.inventory)
      return changed(receiptPath);
  }
  return {};
}

Result<void> Transaction::prepare() {
  const auto &t = plan->target;
  auto held = InstanceModLock::acquire(t.instance);
  if (!held)
    return std::unexpected(held.error());
  lock = std::move(*held);
  if (auto check = checkState(false); !check)
    return check;
  auto history = readHistory(t);
  if (!history)
    return std::unexpected(history.error());
  previous = std::move(*history);
  if (plan->kind == Details::Kind::Undo &&
      (previous.id != plan->undoId ||
       previous.inventory != inventoryId(plan->records) ||
       previous.runtime != runtimeId(t)))
    return changed(receiptPath);
  // 未确认、过期的预览不会产生恢复点。快照与发布共享租约。
  for (auto it = plan->guards.cbegin(); it != plan->guards.cend(); ++it)
    if (!safeParents(t.instance, it.key()) ||
        !fingerprint(t.instance.filePath(it.key()), &it.value()))
      return changed(it.key());
  for (auto it = plan->changes.cbegin(); it != plan->changes.cend(); ++it) {
    if (cancelled(cancel))
      return std::unexpected(QCoreApplication::translate("ModUpdate", "已取消，未更改实例。"));
    if (it->before) {
      auto file = fingerprint(t.instance.filePath(it.key()), &*it->before);
      if (!file)
        return std::unexpected(file.error());
      before.insert(it.key(), *file);
    }
  }
  if (beforeWrite) {
    if (auto saved = beforeWrite(t.instance, lock, cancel); !saved)
      return saved;
  }
  if (!t.instance.mkpath("zml"))
    return std::unexpected(QCoreApplication::translate("ModUpdate", "无法创建实例配置目录。"));
  workspace.emplace(t.instance.absoluteFilePath("zml/.mod-update-XXXXXX"));
  if (!workspace->isValid())
    return std::unexpected(QCoreApplication::translate("ModUpdate", "无法创建更新暂存目录。"));
  incoming = QDir(workspace->filePath("new"));
  backup = QDir(workspace->filePath("old"));
  if (!incoming.mkpath(".") || !backup.mkpath("."))
    return std::unexpected(QCoreApplication::translate("ModUpdate", "无法创建更新工作目录。"));
  for (auto it = plan->changes.cbegin(); it != plan->changes.cend(); ++it) {
    if (cancelled(cancel))
      return std::unexpected(QCoreApplication::translate("ModUpdate", "已取消，未更改实例。"));
    if (it->after) {
      if (auto result = stage(it.key(), *it->after, {}); !result)
        return result;
    }
  }
  return {};
}

Result<void> Transaction::accept(const QString &path,
                                 const QString &downloaded) {
  const auto &item = *plan->changes.constFind(path)->after;
  return stage(path, item, downloaded);
}

Result<void> Transaction::stage(const QString &path, const Payload &item,
                                const QString &download) {
  if (!safeParents(incoming, path))
    return changed(path);
  const auto dest = incoming.filePath(path);
  const auto directory = QFileInfo(dest).dir();
  if (!directory.mkpath("."))
    return std::unexpected(QCoreApplication::translate("ModUpdate", "无法为更新创建临时文件或目录：%1").arg(path));
  if (!item.contents.isEmpty()) {
    if (auto result = writeFile(dest, item.contents); !result)
      return result;
  } else if (!item.localPath.isEmpty()) {
    if (plan->kind == Details::Kind::Undo) {
      const auto old =
          plan->target.instance.filePath("zml/" + previous.id + "/old/" + path);
      if (item.localPath != old ||
          !safeParents(plan->target.instance,
                       "zml/" + previous.id + "/old/" + path) ||
          !createHardLink(QFileInfo(old).filesystemFilePath(),
                          QFileInfo(dest).filesystemFilePath()))
        return std::unexpected(QCoreApplication::translate("ModUpdate", "无法为更新保留原文件：%1").arg(path));
      if (!item.libraryEntry.isEmpty()) {
        if (!plan->target.library().linkedEntry(dest, item.libraryEntry))
          return changed(path);
        entries.insert(path, item.libraryEntry);
      }
    } else if (!QFile::copy(item.localPath, dest)) {
      return std::unexpected(QCoreApplication::translate("ModUpdate", "无法准备整合包中要覆盖本地文件的内容：%1").arg(path));
    }
  } else if (modJar(path)) {
    if (item.file.fileName != QFileInfo(dest).fileName())
      return changed(path);
    auto result = plan->target.library().install(item.ref, item.file, directory,
                                                 download, true);
    if (!result)
      return std::unexpected(result.error());
    if (result->status == ModLibrary::Status::NeedsDownload) {
      if (!download.isEmpty())
        return std::unexpected(QCoreApplication::translate("ModUpdate", "下载后找不到文件：%1").arg(path));
      missing.append(path);
      return {};
    }
    entries.insert(path, result->entryName);
  } else if (download.isEmpty()) {
    missing.append(path);
    return {};
  } else if (!QFile::copy(download, dest)) {
    return std::unexpected(QCoreApplication::translate("ModUpdate", "无法为更新准备已下载的文件：%1").arg(path));
  }
  const auto checked = fingerprint(dest, &item.file);
  if (!checked)
    return std::unexpected(checked.error());
  after.insert(path, *checked);
  return {};
}

Result<void> Transaction::prepareIndex() {
  records = plan->records;
  records.removeIf([&](const InstalledModRecord &rec) {
    return rec.enabled && before.contains("mods/" + rec.fileName);
  });
  QHash<QString, QString> ids;
  for (const auto &rec : std::as_const(records))
    if (rec.enabled)
      for (const auto &id : rec.modIds)
        ids.insert(id, rec.fileName);
  for (auto it = after.cbegin(); it != after.cend(); ++it) {
    const auto path = it.key();
    if (!modJar(path))
      continue;
    const auto &payload = *plan->changes.constFind(path)->after;
    const QFileInfo file(incoming.filePath(path));
    auto metadata = readModMetadata(file.absoluteFilePath(), true);
    if (!metadata && plan->kind != Details::Kind::Undo)
      return std::unexpected(QCoreApplication::translate("ModUpdate", "无法读取新模组的 JAR：%1").arg(path));
    if (payload.preview &&
        (!metadata || !metadata->sameConstraints(*payload.preview)))
      return std::unexpected(
          QCoreApplication::translate(
              "ModUpdate", "新模组的清单与预览不一致，请重新检查 · %1")
              .arg(path));
    auto identity = regularFileIdentity(file.filesystemFilePath());
    if (!identity)
      return changed(path);
    InstalledModRecord record;
    record.fileName = file.fileName();
    record.identity = *identity;
    record.fileSize = file.size();
    record.lastModifiedMs = file.lastModified().toMSecsSinceEpoch();
    record.libraryEntry = entries.value(path);
    if (plan->kind != Details::Kind::Pack) {
      record.sourceId = payload.ref.sourceId;
      record.projectId = payload.ref.projectId;
      record.releaseId = payload.ref.releaseId;
    }
    if (metadata) {
      record.modIds = metadata->modIds;
      record.loader = metadata->loader;
      record.displayName = metadata->displayName;
      record.version = metadata->version;
    }
    if (record.displayName.isEmpty())
      record.displayName = payload.title;
    if (record.version.isEmpty())
      record.version = payload.version;
    for (const auto &id : record.modIds) {
      if (ids.contains(id) && plan->kind != Details::Kind::Undo)
        return std::unexpected(QCoreApplication::translate("ModUpdate", "模组 ID %1 重复，请检查 %2 和 %3")
                                   .arg(id, ids.value(id), record.fileName));
      ids.insert(id, record.fileName);
    }
    records.append(std::move(record));
  }
  return {};
}

Result<void> Transaction::writeReceipt() {
  if (plan->kind == Details::Kind::Undo)
    return {};
  QJsonObject files;
  for (auto it = plan->changes.cbegin(); it != plan->changes.cend(); ++it) {
    const auto path = it.key();
    QJsonObject change;
    if (it->before) {
      auto original = describe(before.value(path));
      if (modJar(path)) {
        for (const auto &rec : plan->records) {
          if (!rec.enabled || "mods/" + rec.fileName != path)
            continue;
          original.insert("source", rec.sourceId);
          original.insert("project", rec.projectId);
          original.insert("release", rec.releaseId);
          original.insert("libraryEntry", rec.libraryEntry);
          original.insert("title", rec.displayName);
          original.insert("version", rec.version);
          break;
        }
      }
      change.insert("before", original);
    }
    if (it->after)
      change.insert("after", describe(after.value(path)));
    files.insert(path, change);
  }
  const QJsonObject receipt{{"schema", 1},
                            {"id", QDir(workspace->path()).dirName()},
                            {"inventory", inventoryId(records)},
                            {"runtime", runtimeId(plan->target)},
                            {"files", files}};
  return writeFile(incoming.filePath(receiptPath),
                   QJsonDocument(receipt).toJson(QJsonDocument::Compact));
}

Result<void> Transaction::move(const QString &path, const QDir &from,
                               const QDir &to) {
  if (!safeParents(from, path) || !safeParents(to, path))
    return changed(path);
  const QFileInfo src(from.filePath(path)), dest(to.filePath(path));
  if (to == plan->target.instance) {
    auto dir = dest.dir();
    while (dir != to && !dir.exists()) {
      if (!created.contains(dir.path()))
        created.prepend(dir.path());
      dir = QFileInfo(dir.path()).dir();
    }
  }
  if (modJar(path))
    return plan->target.library().moveMod(src.fileName(), src.dir(), dest.dir(),
                                          {});
  if (!dest.dir().mkpath(".") ||
      !moveFileNoReplace(src.filesystemFilePath(), dest.filesystemFilePath()))
    return std::unexpected(QCoreApplication::translate("ModUpdate", "无法移动文件：%1").arg(path));
  return {};
}

Result<void> Transaction::publish() {
  const auto &game = plan->target.instance;
  auto save = before.keys();
  auto install = after.keys();
  if (!previous.id.isEmpty())
    save << receiptPath;
  if (plan->kind != Details::Kind::Undo)
    install << receiptPath;
  for (const auto &path : std::as_const(save)) {
    if (auto result = move(path, game, backup); !result)
      return result;
    saved.append(path);
  }
  for (const auto &path : std::as_const(install)) {
    if (auto result = move(path, incoming, game); !result)
      return result;
    published.append(path);
  }
  return {};
}

Result<void> Transaction::restore() {
  const auto &game = plan->target.instance;
  QStringList errors;
  for (auto it = published.crbegin(); it != published.crend(); ++it)
    if (auto result = move(*it, game, incoming); !result)
      errors << result.error();
  for (auto it = saved.crbegin(); it != saved.crend(); ++it)
    if (auto result = move(*it, backup, game); !result)
      errors << result.error();
  for (auto it = created.crbegin(); it != created.crend(); ++it)
    QDir().rmdir(*it);
  if (errors.isEmpty())
    return {};
  workspace->setAutoRemove(false);
  return std::unexpected(QCoreApplication::translate("ModUpdate", "未能完整还原，原件保留在 %1\n%2")
                             .arg(backup.absolutePath(), errors.join('\n')));
}

Result<void> Transaction::commit() {
  if (auto result = checkState(true); !result)
    return result;
  if (auto result = prepareIndex(); !result)
    return result;
  if (auto result = writeReceipt(); !result)
    return result;
  if (cancelled(cancel))
    return std::unexpected(QCoreApplication::translate("ModUpdate", "已取消，未更改实例。"));
  const auto &t = plan->target;
  auto result = t.index.commitFiles(
      lock, plan->records, records, [this] { return publish(); },
      [this] { return restore(); });
  if (!result)
    return result;
  if (plan->kind != Details::Kind::Undo) {
    workspace->setAutoRemove(false);
    // incoming 是本次新建的私有暂存目录，正式文件已全部发布。
    incoming.removeRecursively();
    if (!previous.id.isEmpty())
      QFile::remove(backup.filePath(receiptPath));
  }
  retireHistory(t, previous);
  return {};
}
} // namespace ModUpdate
