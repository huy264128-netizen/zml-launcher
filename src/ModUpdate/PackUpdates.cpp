#include "InstallVersion/Modpack.hpp"
#include "Update_p.hpp"

#include <QCoreApplication>
#include <QJsonDocument>
#include <QRegularExpression>
#include <algorithm>

namespace ModUpdate {
namespace {
Result<void> validate(const QJsonObject &object) {
  static const QRegularExpression digest(
      QStringLiteral(R"(\A[a-f0-9]{128}\z)"));
  if (object["schema"].toInt() != 1 || object["source"] != "modrinth" ||
      !digest.match(object["archiveSha512"].toString()).hasMatch() ||
      object["name"].toString().isEmpty() || !object["files"].isObject() ||
      object["dependencies"].toObject()["minecraft"].toString().isEmpty())
    return std::unexpected(QCoreApplication::translate("ModUpdate", "无效的整合包来源记录。"));
  QSet<QString> seen;
  const auto files = object["files"].toObject();
  for (auto it = files.constBegin(); it != files.constEnd(); ++it) {
    const auto path = it.key();
    if (!safeRelative(path) || seen.contains(path.toCaseFolded()) ||
        !readDescription(it.value().toObject()))
      return std::unexpected(QCoreApplication::translate("ModUpdate", "整合包文件清单无效或路径重复：%1").arg(path));
    seen.insert(path.toCaseFolded());
  }
  return {};
}

QString dependencies(const QJsonObject &deps) {
  QStringList result;
  for (auto it = deps.constBegin(); it != deps.constEnd(); ++it)
    result << it.key() + " " + it.value().toString();
  return result.join(" · ");
}

QString packName(const QJsonObject &pack) {
  return pack["name"].toString() + " " + pack["version"].toString() + " (" +
         pack["archiveSha512"].toString().left(12) + ")";
}

Payload incoming(const QString &path, ModFile file, const Modpack &pack,
                 const QMap<QString, QUrl> &downloads) {
  file.fileName = path.section('/', -1);
  Payload item;
  item.title = pack.name;
  if (const auto url = downloads.value(path); !url.isEmpty()) {
    file.urls.append(url);
    // 这是包的文件，不能把 CDN 路径推测成可独立更新的模组发布 ID。
    if (modJar(path))
      item.ref = {"modrinth", "mrpack",
                  file.hashes.value("sha512", file.hashes.value("sha1"))};
  } else
    item.localPath = pack.game.filePath(path);
  item.file = std::move(file);
  return item;
}
} // namespace

Result<QJsonObject> readManifest(const Target &target) {
  if (!safeParents(target.instance, manifestPath))
    return std::unexpected(QCoreApplication::translate("ModUpdate", "整合包记录路径不可用。"));
  const auto path = target.instance.filePath(manifestPath);
  if (!occupied(path))
    return std::unexpected(QCoreApplication::translate("ModUpdate",
        "未记录整合包来源，请先选择当前版本的原始 .mrpack 关联。"));
  auto object = readObject(path);
  if (!object)
    return object;
  if (object->value("source") != "modrinth")
    return std::unexpected(
        QCoreApplication::translate("ModUpdate", "此整合包来自其他平台，无法通过 Modrinth 检查更新。"));
  if (auto valid = validate(*object); !valid)
    return std::unexpected(valid.error());
  return object;
}

Result<Candidate> checkPack(const Target &target, const Source &source,
                            ModRelease::Channel channel) {
  if (auto valid = checkTarget(target); !valid)
    return std::unexpected(valid.error());
  if (target.versionAsInstance)
    return std::unexpected(QCoreApplication::translate("ModUpdate", "整合包更新仅支持独立实例。"));
  const auto manifest = readManifest(target);
  if (!manifest)
    return std::unexpected(manifest.error());
  if (source.id != manifest->value("source").toString() || !source.archive)
    return std::unexpected(QCoreApplication::translate("ModUpdate", "此来源不支持通过文件校验值查找整合包。"));
  const auto sha512 = manifest->value("archiveSha512").toString();
  const auto ref = source.archive(sha512);
  if (!ref)
    return std::unexpected(ref.error());
  if (ref->projectId.isEmpty() || ref->releaseId.isEmpty())
    return std::unexpected(
        QCoreApplication::translate("ModUpdate", "来源未返回原整合包的项目和版本编号。"));
  auto result = candidates(target, source, *ref, channel, true);
  if (!result)
    return result;
  if (std::ranges::none_of(result->current.files, [&](const ModFile &file) {
        return file.fileName.endsWith(".mrpack", Qt::CaseInsensitive) &&
               file.hashes.value("sha512").toLower() == sha512;
      }))
    return std::unexpected(QCoreApplication::translate("ModUpdate", "已安装整合包与在线版本不匹配。"));
  result->archiveSha512 = sha512;
  return result;
}

Plan planPack(const Target &target, const QString &archive, bool associate,
              const ModFile *expectedArchive, const QString &expectedOriginal) {
  auto plan = std::make_shared<Details>();
  plan->target = target;
  plan->kind = associate ? Details::Kind::Associate : Details::Kind::Pack;
  auto fail = [&](const QString &reason) {
    plan->errors << reason;
    return plan;
  };
  if (auto valid = checkTarget(target); !valid)
    return fail(valid.error());
  if (target.versionAsInstance)
    return fail(QCoreApplication::translate("ModUpdate", "整合包更新仅支持独立实例。"));
  auto lock = InstanceModLock::acquire(target.instance);
  if (!lock)
    return fail(lock.error());
  plan->records = target.index.records(ModScope::All);
  const auto recordPath = target.instance.filePath(manifestPath);
  QJsonObject old;
  if (associate) {
    if (occupied(recordPath))
      return fail(QCoreApplication::translate("ModUpdate", "该实例已有整合包记录。"));
  } else {
    const auto current = readManifest(target);
    if (!current)
      return fail(current.error());
    old = *current;
    if (!expectedOriginal.isEmpty() &&
        old.value("archiveSha512").toString() != expectedOriginal)
      return fail(QCoreApplication::translate("ModUpdate", "原始整合包在检查后已变化，请重新检查。"));
    const auto actual = fingerprint(recordPath);
    if (!actual)
      return fail(actual.error());
    plan->changes[manifestPath].before = *actual;
  }
  if (expectedArchive) {
    if (const auto check = fingerprint(archive, expectedArchive); !check)
      return fail(check.error());
  }
  auto unpacked = Modpack::unpack(archive, target.root);
  if (!unpacked)
    return fail(unpacked.error());
  plan->workspace = std::move(*unpacked);
  const auto &pack = *plan->workspace;
  const auto &now = pack.updateManifest;
  if (auto valid = validate(now); !valid)
    return fail(valid.error());
  if (associate)
    plan->notes << QCoreApplication::translate("ModUpdate", "关联原始整合包 · ") + packName(now) +
                       QCoreApplication::translate("ModUpdate", "（仅记录来源与文件清单）");
  else {
    plan->notes << QCoreApplication::translate("ModUpdate", "整合包 · ") + packName(old) + " → " + packName(now);
    plan->notes << QCoreApplication::translate("ModUpdate", "当前游戏版本和加载器 · ") + dependencies(old["dependencies"].toObject());
    if (now["archiveSha512"] == old["archiveSha512"])
      return fail(QCoreApplication::translate("ModUpdate", "当前已是该整合包版本。"));
    if (!expectedArchive && old["name"] != now["name"])
      return fail(QCoreApplication::translate("ModUpdate", "本地整合包名称不同，请用原项目的版本或导入为新实例。"));
  }
  plan->notes << QCoreApplication::translate("ModUpdate", "新版要求的游戏版本和加载器 · ") + dependencies(now["dependencies"].toObject());
  auto spec = target.spec;
  spec.managed = false;
  if (spec != pack.spec)
    return fail(QCoreApplication::translate("ModUpdate", "需要不同的 Minecraft "
                "或加载器版本。请先核对基本设置，或将新版导入独立实例。"));

  QMap<QString, QUrl> downloads;
  for (const auto &file : pack.files)
    downloads.insert(pack.game.relativeFilePath(file.path), file.url);
  auto files = now["files"].toObject();
  const auto previous = old["files"].toObject();
  auto paths = files.keys() + previous.keys();
  paths.removeDuplicates();
  paths.sort();
  QSet<QString> seen;
  for (const auto &path : std::as_const(paths)) {
    if (!packPath(path)) {
      plan->notes << QCoreApplication::translate("ModUpdate", "不在更新范围内，保留原文件 · ") + path;
      continue;
    }
    if (seen.contains(path.toCaseFolded()) ||
        !safeParents(target.instance, path)) {
      plan->errors << QCoreApplication::translate("ModUpdate", "路径冲突、链接或目录不可用 · ") + path;
      continue;
    }
    seen.insert(path.toCaseFolded());
    const auto dest = target.instance.filePath(path);
    const auto oldFile = previous.value(path).toObject();
    const auto newFile = files.value(path).toObject();
    if (associate) {
      const auto expected = readDescription(newFile);
      const auto actual = fingerprint(dest, &*expected);
      if (!actual)
        plan->errors << QCoreApplication::translate("ModUpdate", "原整合包的文件与当前实例不一致 · ") + path;
      else
        plan->guards.insert(path, *actual);
      continue;
    }
    if (!oldFile.isEmpty()) {
      const auto expected = readDescription(oldFile);
      const auto actual = fingerprint(dest, &*expected);
      if (!actual) {
        if (modJar(path) && oldFile != newFile)
          plan->errors << QCoreApplication::translate("ModUpdate", "原模组已禁用、缺失或被修改，请先核对 · ") + path;
        else
          plan->notes << QCoreApplication::translate("ModUpdate", "保留本地修改或删除 · ") + path;
        continue;
      }
      if (oldFile == newFile) {
        if (modJar(path))
          plan->guards.insert(path, *actual);
        continue;
      }
      plan->changes[path].before = *actual;
    } else if (occupied(dest)) {
      plan->errors << QCoreApplication::translate("ModUpdate", "要添加的文件与本地文件重名 · ") + path;
      continue;
    }
    if (!newFile.isEmpty()) {
      if (modJar(path) && occupied(instanceModDirectory(target.instance, false)
                                       .filePath(path.section('/', 1)))) {
        plan->errors << QCoreApplication::translate("ModUpdate", "禁用目录已有同名文件 · ") + path;
        continue;
      }
      plan->changes[path].after =
          incoming(path, *readDescription(newFile), pack, downloads);
    }
  }
  if (associate && plan->guards.isEmpty())
    return fail(QCoreApplication::translate("ModUpdate", "没有可以核对的原始整合包文件。"));
  Payload metadata;
  metadata.contents = QJsonDocument(now).toJson(QJsonDocument::Compact);
  metadata.file = fingerprint(metadata.contents);
  plan->changes[manifestPath].after = std::move(metadata);
  return plan;
}
} // namespace ModUpdate
