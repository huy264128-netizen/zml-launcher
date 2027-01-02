#include "Transaction_p.hpp"
#include <QCoreApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>

namespace ModUpdate {
namespace {
QString signature(const QJsonObject &object) {
  return fingerprint(QJsonDocument(object).toJson(QJsonDocument::Compact))
      .hashes.value("sha512");
}
} // namespace

QString inventoryId(const QList<InstalledModRecord> &records) {
  QJsonObject summary;
  for (const auto &rec : records)
    summary.insert((rec.enabled ? "enabled/" : "disabled/") + rec.fileName,
                   QJsonArray{rec.fileSize, rec.lastModifiedMs, rec.sourceId,
                              rec.projectId, rec.releaseId});
  return signature(summary);
}

QString runtimeId(const Target &target) {
  const auto &s = target.spec;
  QJsonObject runtime{{"game", s.minecraftVersion},
                    {"loader", target.loader},
                    {"forge", s.forgeVersion},
                    {"fabric", s.fabricVersion},
                    {"neoforge", s.neoforgeVersion},
                    {"quilt", s.quiltVersion},
                    {"optifine", s.optifineVersion},
                    {"cleanroom", s.cleanroomLoaderVersion},
                    {"rift", s.riftVersion},
                    {"liteloader", s.liteloaderVersion}};
  if (!s.mmcPatchHash.isEmpty()) runtime.insert("mmcPatchHash", s.mmcPatchHash);
  return signature(runtime);
}

Result<History> readHistory(const Target &target) {
  const auto &game = target.instance;
  const auto path = game.filePath(receiptPath);
  const auto invalid = std::unexpected(
      QCoreApplication::translate("ModUpdate", "上次更新记录或备份目录无效，请检查实例。"));
  if (!safeParents(game, receiptPath))
    return invalid;
  if (!occupied(path))
    return History{};
  const auto record = readObject(path);
  if (!record)
    return std::unexpected(record.error());
  History history{record->value("id").toString(),
                  record->value("files").toObject(),
                  record->value("inventory").toString(),
                  record->value("runtime").toString()};
  static const QRegularExpression token(
      QStringLiteral(R"(\A\.mod-update-[a-zA-Z0-9]{6}\z)"));
  if (record->value("schema").toInt() != 1 ||
      !token.match(history.id).hasMatch() || history.files.isEmpty() ||
      !realDirectory(game.filePath("zml/" + history.id)) ||
      !realDirectory(game.filePath("zml/" + history.id + "/old")))
    return invalid;
  QSet<QString> names;
  for (auto it = history.files.constBegin(); it != history.files.constEnd();
       ++it) {
    const auto relative = it.key();
    const auto change = it.value().toObject();
    if ((!packPath(relative) && relative != manifestPath) ||
        names.contains(relative.toCaseFolded()) ||
        (!change.contains("before") && !change.contains("after")))
      return invalid;
    names.insert(relative.toCaseFolded());
    for (const auto key : {"before", "after"})
      if (change.contains(key) &&
          !readDescription(change.value(key).toObject()))
        return invalid;
  }
  return history;
}

// 旧记录可能被用户或第三方工具移动。只释放可逐个核对的旧文件，不递归删除目录。
void retireHistory(const Target &target, const History &history) {
  if (history.id.isEmpty())
    return;
  const QDir previous(target.instance.filePath("zml/" + history.id));
  const QDir old(previous.filePath("old"));
  if (!realDirectory(previous.path()) || !realDirectory(old.path()))
    return;
  for (auto it = history.files.constBegin(); it != history.files.constEnd();
       ++it) {
    const auto before = it.value().toObject().value("before").toObject();
    if (before.isEmpty() || !safeParents(old, it.key()))
      continue;
    const auto path = old.filePath(it.key());
    const auto expected = readDescription(before);
    if (!expected || !fingerprint(path, &*expected))
      continue;
    const auto entry = before.value("libraryEntry").toString();
    if (!entry.isEmpty() && modJar(it.key())) {
      const auto library = target.library();
      if (!library.linkedEntry(path, entry))
        continue;
      (void)library.uninstall(entry, QFileInfo(path).dir());
    } else {
      QFile::remove(path);
    }
    auto dir = QFileInfo(path).dir();
    while (dir != old && QDir().rmdir(dir.path()))
      dir = QFileInfo(dir.path()).dir();
  }
  QDir().rmdir(old.path());
  QDir().rmdir(previous.path());
}

Plan planUndo(const Target &target) {
  auto plan = std::make_shared<Details>();
  plan->target = target;
  plan->kind = Details::Kind::Undo;
  auto fail = [&](const QString &error) {
    plan->errors << error;
    return plan;
  };
  if (const auto valid = checkTarget(target); !valid)
    return fail(valid.error());
  auto lock = InstanceModLock::acquire(target.instance);
  if (!lock)
    return fail(lock.error());
  auto history = readHistory(target);
  if (!history)
    return fail(history.error());
  if (history->id.isEmpty())
    return fail(QCoreApplication::translate("ModUpdate", "当前实例没有可撤销的更新。"));
  plan->records = target.index.records(ModScope::All);
  if (history->inventory != inventoryId(plan->records) ||
      history->runtime != runtimeId(target))
    return fail(QCoreApplication::translate("ModUpdate", "上次更新后模组列表、游戏或加载器已变化，无法安全撤销。"));
  plan->undoId = history->id;
  const auto &game = target.instance;
  const QDir old(game.filePath("zml/" + history->id + "/old"));
  plan->notes << QCoreApplication::translate("ModUpdate", "只还原以下文件。撤销上一次更新后无法重做。");
  for (auto it = history->files.constBegin(); it != history->files.constEnd();
       ++it) {
    const auto path = it.key();
    const auto data = it.value().toObject();
    if (!safeParents(game, path) || !safeParents(old, path))
      return fail(QCoreApplication::translate("ModUpdate", "无法安全访问原文件或备份 · ") + path);
    Change change;
    if (data.contains("after")) {
      const auto file = readDescription(data["after"].toObject());
      const auto actual = fingerprint(game.filePath(path), &*file);
      if (!actual)
        return fail(QCoreApplication::translate("ModUpdate", "更新后文件已被修改，无法撤销 · ") + path);
      change.before = *actual;
    } else if (occupied(game.filePath(path)))
      return fail(QCoreApplication::translate("ModUpdate", "恢复路径已被占用 · ") + path);
    if (data.contains("before")) {
      const auto previous = data["before"].toObject();
      const auto file = readDescription(previous);
      const auto actual = fingerprint(old.filePath(path), &*file);
      if (!actual)
        return fail(QCoreApplication::translate("ModUpdate", "备份缺失或已被修改 · ") + path);
      Payload item;
      item.file = *actual;
      item.localPath = old.filePath(path);
      item.ref = {previous["source"].toString(), previous["project"].toString(),
                  previous["release"].toString()};
      item.title = previous["title"].toString();
      item.version = previous["version"].toString();
      item.libraryEntry = previous["libraryEntry"].toString();
      if (!item.version.isEmpty())
        plan->notes << QCoreApplication::translate("ModUpdate", "恢复 · ") + item.title + " · " + item.version;
      change.after = std::move(item);
    }
    plan->changes.insert(path, std::move(change));
  }
  return plan;
}
} // namespace ModUpdate
