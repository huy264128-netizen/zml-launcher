#include "CurseForge_p.hpp"
#include "File/ResourceZip.hpp"
#include "InstallVersion/PackImport.hpp"

#include <QCoreApplication>
#include <QFile>
#include <QJsonDocument>
#include <QRegularExpression>

namespace ModUpdate::cf {
namespace {
bool externalPath(const QString &path) {
  return modJar(path) || (path.count('/') == 1 &&
                          (path.startsWith("resourcepacks/") ||
                           path.startsWith("shaderpacks/")) &&
                          path.endsWith(".zip", Qt::CaseInsensitive));
}

bool labelValid(const QString &text) {
  static const QRegularExpression invalid(
      R"([\p{Cc}\p{Zl}\p{Zp}\x{061C}\x{200E}\x{200F}\x{202A}-\x{202E}\x{2066}-\x{2069}])");
  return !text.trimmed().isEmpty() && text.size() <= 512 &&
         !text.contains(invalid);
}

bool requiresOrigin(const QString &path) {
  const auto folder = path.section('/', 0, 0).toCaseFolded();
  return path.endsWith(".jar", Qt::CaseInsensitive) ||
         folder == "resourcepacks" || folder == "shaderpacks";
}

Result<QJsonObject> manifest(const QString &path, bool jsonOnly,
                             QStringList &entries, const Cancellation &cancel) {
  if (jsonOnly)
    return readObject(path);
  QByteArray json;
  auto read = ResourceZip::visit(
      path, [&](const QString &entry) -> Result<ResourceZip::Output> {
        if (cancelled(cancel))
          return std::unexpected(QCoreApplication::translate("ModUpdate", "已取消读取整合包。"));
        if (entry == "manifest.json")
          return ResourceZip::Output{{}, &json};
        entries << entry;
        return ResourceZip::Output{};
      });
  if (!read)
    return std::unexpected(read.error());
  const auto doc = QJsonDocument::fromJson(json);
  if (!doc.isObject())
    return std::unexpected(
        QCoreApplication::translate("ModUpdate", "ZIP 缺少有效的 CurseForge manifest.json。"));
  return doc.object();
}
} // namespace

QJsonObject dependencies(const VersionSpec &spec) {
  QJsonObject deps{{"minecraft", spec.minecraftVersion}};
  if (!spec.forgeVersion.isEmpty())
    deps.insert("forge", spec.forgeVersion);
  if (!spec.neoforgeVersion.isEmpty())
    deps.insert("neoforge", spec.neoforgeVersion);
  if (!spec.fabricVersion.isEmpty())
    deps.insert("fabric-loader", spec.fabricVersion);
  if (!spec.quiltVersion.isEmpty())
    deps.insert("quilt-loader", spec.quiltVersion);
  return deps;
}

// 区分固定外部文件与原包覆盖文件。与迁移模块共用 schema 1 的 files。
Result<void> validateFiles(const QJsonObject &files) {
  if (files.size() > 50000)
    return std::unexpected(QCoreApplication::translate("ModUpdate", "整合包文件记录过多。"));
  QSet<QString> projects, ids, names, parents;
  for (auto it = files.begin(); it != files.end(); ++it) {
    const auto path = it.key();
    const auto key =
        path.normalized(QString::NormalizationForm_C).toCaseFolded();
    const auto item = it.value().toObject();
    const auto expected = readDescription(item);
    if (!ResourceZip::validPath(path) || !safeRelative(path) ||
        key.section('/', 0, 0) == "zml" || names.contains(key) ||
        parents.contains(key) || !expected)
      return std::unexpected(
          QCoreApplication::translate("ModUpdate", "文件记录不安全、重名或摘要无效 · ") + path);
    names.insert(key);
    for (auto slash = key.indexOf('/'); slash >= 0;
         slash = key.indexOf('/', slash + 1)) {
      const auto prefix = key.left(slash);
      if (names.contains(prefix))
        return std::unexpected(QCoreApplication::translate("ModUpdate", "文件与目录路径冲突 · ") + path);
      parents.insert(prefix);
    }
    if (!item.contains("projectId") && !item.contains("releaseId")) {
      if (requiresOrigin(path))
        return std::unexpected(
            QCoreApplication::translate("ModUpdate", "模组或资源缺少明确的发布记录 · ") + path);
      if (!expected->hashes.contains("sha512"))
        return std::unexpected(QCoreApplication::translate("ModUpdate", "原包覆盖文件缺少 SHA-512 · ") +
                               path);
      continue;
    }
    const auto project = item["projectId"].toString();
    const auto file = item["releaseId"].toString();
    if (!validId(project) || !validId(file) || !externalPath(path) ||
        projects.contains(project) || ids.contains(file) ||
        !expected->hashes.contains("sha1") || expected->size <= 0 ||
        projects.size() >= 5000)
      return std::unexpected(
          QCoreApplication::translate("ModUpdate", "整合包固定项目、文件 ID 或摘要无效或重复 · ") + path);
    projects.insert(project);
    ids.insert(file);
  }
  return {};
}

Result<Origin> origin(const Target &target) {
  Origin result;
  if (!safeParents(target.instance, manifestPath))
    return std::unexpected(QCoreApplication::translate("ModUpdate", "整合包来源路径不可用。"));
  const auto path = target.instance.filePath(manifestPath);
  if (!occupied(path))
    return result;
  // 对同一份字节解析并计算摘要，防止把旧解析结果与新文件的摘要混用。
  constexpr qint64 limit = 64LL * 1024 * 1024;
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly) || file.size() > limit)
    return std::unexpected(QCoreApplication::translate("ModUpdate", "无法读取整合包来源或记录过大。"));
  const auto bytes = file.read(limit + 1);
  if (bytes.size() != file.size() || bytes.size() > limit)
    return std::unexpected(QCoreApplication::translate("ModUpdate", "读取整合包来源记录失败。"));
  const auto object = QJsonDocument::fromJson(bytes).object();
  result.digest = fingerprint(bytes);
  if (object.value("schema").toInt() != 1 || !object.value("files").isObject())
    return std::unexpected(QCoreApplication::translate("ModUpdate", "整合包来源缺少有效的文件记录。"));
  const auto files = object.value("files").toObject();
  for (auto it = files.begin(); it != files.end(); ++it)
    result.managed.insert(it.key());
  if (object.value("source") == "modrinth")
    return result;
  static const QRegularExpression digest(R"(\A[a-f0-9]{128}\z)");
  if (object.value("source") != id ||
      !labelValid(object.value("name").toString()) ||
      !labelValid(object.value("version").toString()) ||
      (object.contains("archiveSha512") &&
       !digest.match(object.value("archiveSha512").toString()).hasMatch()) ||
      (object.contains("dependencies") &&
       object.value("dependencies") != dependencies(target.spec)))
    return std::unexpected(
        QCoreApplication::translate("ModUpdate", "整合包来源或运行版本与当前实例不符。"));
  if (auto valid = validateFiles(files); !valid)
    return std::unexpected(valid.error());
  for (const auto &item : files) {
    const auto project = item.toObject()["projectId"].toString();
    if (!project.isEmpty())
      result.fixedProjects.insert(project);
  }
  result.pack = object;
  return result;
}

bool overlay(const QString &path) {
  // 原位更新不从 ZIP 侧载 JAR，模组和清单里的外部资源必须有授权的精确发布。
  return packPath(path) && !requiresOrigin(path);
}

Result<Archive> readArchive(const Target &target, const QString &path,
                            const Cancellation &cancel) {
  Archive result;
  result.jsonOnly = path.endsWith(".json", Qt::CaseInsensitive);
  const QFileInfo input(path);
  if ((!result.jsonOnly && !path.endsWith(".zip", Qt::CaseInsensitive)) ||
      input.size() <= 0 ||
      input.size() >
          (result.jsonOnly ? 16LL * 1024 * 1024 : 4LL * 1024 * 1024 * 1024))
    return std::unexpected(
        QCoreApplication::translate("ModUpdate", "请选择有效的 CurseForge ZIP 或 manifest.json。"));
  const auto original = fingerprint(path);
  if (!original)
    return std::unexpected(original.error());
  QStringList entries;
  const auto data = manifest(path, result.jsonOnly, entries, cancel);
  if (!data)
    return std::unexpected(data.error());
  // 使用同一解析器校验格式、加载器、文件 ID、可选标记和 ZIP 解压边界。
  // 只调用 open，预览不能调用会命中共享资源库的 prepare。
  auto opened = PackImport::open(path, QDir::temp());
  if (!opened)
    return std::unexpected(opened.error());
  if (!opened->isCurseForge() || !fingerprint(path, &*original))
    return std::unexpected(
        QCoreApplication::translate("ModUpdate", "整合包格式错误或读取期间发生变化。"));
  result.pack = std::move(opened->pack);
  const auto &pack = *result.pack;
  auto spec = target.spec;
  spec.managed = false;
  if (pack.spec != spec)
    return std::unexpected(QCoreApplication::translate("ModUpdate",
        "整合包要求不同的 Minecraft 或加载器版本，请迁移到新实例。"));
  if (!labelValid(pack.name) || !labelValid(data->value("version").toString()))
    return std::unexpected(QCoreApplication::translate("ModUpdate", "整合包缺少有效的名称或版本。"));
  result.sha512 = original->hashes.value("sha512");
  result.files = data->value("files").toArray();
  auto prefix = data->value("overrides").toString("overrides");
  if (!prefix.endsWith('/'))
    prefix += '/';
  for (const auto &entry : std::as_const(entries)) {
    if (cancelled(cancel))
      return std::unexpected(QCoreApplication::translate("ModUpdate", "已取消核对整合包。"));
    if (!entry.startsWith(prefix))
      continue;
    const auto relative = entry.mid(prefix.size());
    if (!overlay(relative)) {
      if (requiresOrigin(relative))
        return std::unexpected(
            QCoreApplication::translate("ModUpdate",
                "原位更新只接受清单中已核验的模组及资源，请检查覆盖目录 · ") +
            relative);
      result.skipped << relative;
      continue;
    }
    if (!safeParents(pack.game, relative))
      return std::unexpected(QCoreApplication::translate("ModUpdate", "无效的整合包覆盖路径 · ") +
                             relative);
    const auto digest = fingerprint(pack.game.filePath(relative));
    if (!digest)
      return std::unexpected(digest.error());
    result.overrides.insert(relative, describe(*digest));
  }
  return result;
}
} // namespace ModUpdate::cf

namespace ModUpdate {
Result<QList<ModInfo>> verifiedCurseForgeReleases(const Modpack &pack,
                                                  Cancellation cancel) {
  const auto &metadata = pack.updateManifest;
  if (cancelled(cancel))
    return std::unexpected(QCoreApplication::translate("ModUpdate", "已取消来源核对。"));
  if (!pack.workspace.isValid() || !realDirectory(pack.workspace.path()) ||
      pack.game.absolutePath() != pack.workspace.filePath("game") ||
      !realDirectory(pack.game.absolutePath()) ||
      metadata["schema"].toInt() != 1 || metadata["source"] != cf::id ||
      !metadata["files"].isObject() || pack.spec.minecraftVersion.isEmpty())
    return std::unexpected(
        QCoreApplication::translate("ModUpdate", "请先完成 CurseForge 整合包解析和文件链接。"));
  const auto files = metadata["files"].toObject();
  if (auto valid = cf::validateFiles(files); !valid)
    return std::unexpected(valid.error());
  QList<ModRef> refs;
  for (const auto &value : files) {
    const auto entry = value.toObject();
    if (entry.contains("projectId"))
      refs << ModRef{cf::id, entry["projectId"].toString(),
                     entry["releaseId"].toString()};
  }
  Target runtime;
  runtime.spec = pack.spec;
  runtime.loader = cf::detectedLoader(pack.spec);
  const auto pins = cf::resolve(runtime, refs, cancel);
  if (!pins)
    return std::unexpected(pins.error());
  QList<ModInfo> result;
  for (const auto &pin : *pins) {
    if (cancelled(cancel))
      return std::unexpected(QCoreApplication::translate("ModUpdate", "已取消来源核对。"));
    const auto path = cf::destination(runtime, pin.kind, pin.release);
    if (!path)
      return std::unexpected(path.error());
    const auto entry = files.value(*path).toObject();
    const auto &file = pin.release.files.first();
    if (entry["projectId"] != pin.ref.projectId ||
        entry["releaseId"] != pin.ref.releaseId ||
        entry["size"].toInteger(-1) != file.size ||
        entry["sha1"].toString().toLower() != file.hashes.value("sha1") ||
        !safeParents(pack.game, *path) ||
        !fingerprint(pack.game.filePath(*path), &file))
      return std::unexpected(
          QCoreApplication::translate("ModUpdate", "暂存内容、清单和已授权发布不一致 · ") + *path);
    ModInfo info;
    info.project.ref = {cf::id, pin.ref.projectId, {}};
    info.project.kind = pin.kind;
    info.project.name = pin.title;
    info.releases << pin.release;
    result << std::move(info);
  }
  return result;
}
} // namespace ModUpdate
