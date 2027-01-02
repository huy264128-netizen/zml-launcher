#include "../ModUpdate/Update_p.hpp"
#include "Migration_p.hpp"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>

namespace PackMigration {
namespace {
struct Component {
  const char *key;
  const char *dependency;
  const char *title;
  QString VersionSpec::*value;
};

constexpr Component components[] = {
    {"minecraftVersion", "minecraft", "Minecraft",
     &VersionSpec::minecraftVersion},
    {"fabricVersion", "fabric-loader", "Fabric", &VersionSpec::fabricVersion},
    {"quiltVersion", "quilt-loader", "Quilt", &VersionSpec::quiltVersion},
    {"forgeVersion", "forge", "Forge", &VersionSpec::forgeVersion},
    {"neoforgeVersion", "neoforge", "NeoForge", &VersionSpec::neoforgeVersion},
    {"optifineVersion", nullptr, "OptiFine", &VersionSpec::optifineVersion},
    {"liteloaderVersion", nullptr, "LiteLoader",
     &VersionSpec::liteloaderVersion},
    {"riftVersion", nullptr, "Rift", &VersionSpec::riftVersion},
    {"cleanroomLoaderVersion", nullptr, "CleanroomLoader",
     &VersionSpec::cleanroomLoaderVersion}};

Kind difference(const QString &before, const QString &after) {
  return before == after    ? Kind::Kept
         : before.isEmpty() ? Kind::Added
         : after.isEmpty()  ? Kind::Removed
                            : Kind::Replaced;
}

QJsonObject dependencies(const VersionSpec &spec) {
  QJsonObject result;
  for (const auto &c : components)
    if (c.dependency && !(spec.*c.value).isEmpty())
      result.insert(c.dependency, spec.*c.value);
  return result;
}

void runtime(Preview &view) {
  const auto &target = view.target;
  static const QRegularExpression number(QStringLiteral("[0-9]"));
  static const QRegularExpression floating(
      QStringLiteral(
          R"((?:^|[._+-])(?:x|latest|recommended|stable|any)(?:$|[._+-])|\+$)"),
      QRegularExpression::CaseInsensitiveOption);
  require(!target.managed && fs::spec(config(target)) == config(target),
          QCoreApplication::translate("PackMigration", "新版整合包没有指定有效的 Minecraft 版本。"));
  for (const auto &c : components) {
    const auto &before = view.request.current.*c.value;
    const auto &after = target.*c.value;
    if (before.isEmpty() && after.isEmpty())
      continue;
    require(after.isEmpty() || (c.dependency && after.contains(number) &&
                                !after.contains(floating)),
            QCoreApplication::translate("PackMigration", "加载器不受支持或未指定具体版本：%1").arg(c.title));
    view.dependencies.append({difference(before, after),
                              QString::fromLatin1(c.title),
                              before,
                              after,
                              {}});
  }
  if (target.minecraftVersion != view.request.current.minecraftVersion)
    view.warnings
        << QCoreApplication::translate("PackMigration", "Minecraft "
           "版本变化。打开世界副本可能升级其中的数据，降级可能损坏世界。");
  if (loader(target) != loader(view.request.current))
    view.warnings
        << QCoreApplication::translate("PackMigration", "加载器变化。旧模组不会自动移植，部分配置和世界数据可能失效。");
  if (target == view.request.current)
    view.warnings << QCoreApplication::translate("PackMigration", "游戏版本和加载器都没有变化。迁移仍会创建独立副本。要更新原实例，"
                     "请在「模组管理」中点击「检查更新」。");
  if (!target.forgeVersion.isEmpty() || !target.neoforgeVersion.isEmpty())
    view.warnings << QCoreApplication::translate("PackMigration", "如果需要安装加载器，启动器可能会运行官方安装包中的 Java 程序。");
}

bool validLabel(const QString &text) {
  static const QRegularExpression controls(QStringLiteral(
      R"([\p{Cc}\p{Zl}\p{Zp}\x{061C}\x{200E}\x{200F}\x{202A}-\x{202E}\x{2066}-\x{2069}])"));
  return text.size() <= 512 && !text.contains(controls);
}

bool archiveHash(const QJsonObject &manifest) {
  static const QRegularExpression sha(QStringLiteral(R"(\A[0-9a-f]{128}\z)"));
  return manifest["archiveSha512"].toString().contains(sha);
}

QString releaseLabel(const QJsonObject &manifest) {
  const auto version = manifest["version"].toString().simplified();
  const auto hash = manifest["archiveSha512"].toString().left(12);
  if (hash.isEmpty())
    return version;
  return version.isEmpty() ? hash : version + " (" + hash + ')';
}

bool settings(const QString &path) {
  if (path == "options.txt" || path == "optionsof.txt" ||
      path == "optionsshaders.txt")
    return true;
  // 不把旧脚本、客户端扩展或额外的模组当作普通配置自动带进新环境。
  static const QRegularExpression supported(
      QStringLiteral(
          R"(\A(?:config|defaultconfigs|kubejs/config)/.+\.(?:json[5c]?|toml|ya?ml|properties|cfg|conf|config|ini|xml|txt|snbt|nbt|dat|csv|list|lang|hocon|rules|options|mcmeta)(?:\.bak)?\z)"),
      QRegularExpression::CaseInsensitiveOption);
  return path.contains(supported);
}

bool save(const QString &path) {
  return path.startsWith("saves/") ||
         path.startsWith("zml/disabled-resources/saves/");
}

QString shortDigest(const ModFile &file) {
  return file.hashes.value("sha512", file.hashes.value("sha1")).left(12);
}

bool sameFile(const fs::Entry &entry, const ModFile &expected) {
  return entry.size == expected.size &&
         bool(ModUpdate::fingerprint(entry.source, &expected));
}

void validateFiles(const QJsonObject &files) {
  fs::Tree shape;
  require(files.size() <= 50000, QCoreApplication::translate("PackMigration", "整合包文件数超过限制。"));
  for (auto it = files.begin(); it != files.end(); ++it) {
    const auto path = it.key();
    require(path.section('/', 0, 0).compare("zml", Qt::CaseInsensitive) != 0,
            QCoreApplication::translate("PackMigration", "整合包不能改写启动器的设置和状态文件。"));
    const auto file =
        checked(ModUpdate::readDescription(it.value().toObject()));
    shape.add(path, {{}, file.size, {}});
  }
}

QJsonObject previousPack(PlanData &plan) {
  const auto path =
      plan.view.request.instance.filePath(ModUpdate::manifestPath);
  if (!ModUpdate::occupied(path)) {
    require(!plan.original.files.contains(ModUpdate::manifestPath),
            QCoreApplication::translate("PackMigration", "读取期间原整合包记录已变化，请重新预览。"));
    plan.view.warnings
        << QCoreApplication::translate("PackMigration", "原实例未关联整合包。会保留现有配置，但无法判断哪些默认配置曾被手动删除。");
    return {};
  }
  const auto raw = fs::readSmall(path, fs::maxManifest);
  const auto old = fs::parseObject(raw);
  const auto hash =
      QCryptographicHash::hash(raw, QCryptographicHash::Sha256).toHex();
  require(
      plan.original.files.contains(ModUpdate::manifestPath) &&
          hash == plan.original.files.value(ModUpdate::manifestPath).sha256 &&
          validLabel(old["version"].toString()) &&
          (!old.contains("archiveSha512") || archiveHash(old)) &&
          (old["source"] != "modrinth" ||
           (archiveHash(old) && old.contains("dependencies"))) &&
          old["schema"].toInt() == 1 && old["files"].isObject() &&
          old["name"].toString() == plan.view.packName &&
          old["source"].toString() == plan.view.source,
      QCoreApplication::translate("PackMigration",
          "原整合包记录无效，或两个整合包的名称或来源不同。请将新版整合包导入为新实例。"));
  if (old.contains("dependencies"))
    require(old["dependencies"].toObject() ==
                dependencies(plan.view.request.current),
            QCoreApplication::translate("PackMigration", "原整合包记录的游戏版本或加载器与当前实例不同，请先核对「基本设置」。"));
  if (old.contains("projectId") && plan.manifest.contains("projectId"))
    require(old["projectId"] == plan.manifest["projectId"],
            QCoreApplication::translate("PackMigration", "整合包项目编号不同，已停止迁移。"));
  plan.view.previousRelease = releaseLabel(old);
  const auto files = old["files"].toObject();
  validateFiles(files);
  return files;
}

// 来源层已将 CurseForge 可分发文件链接到 game。旧版清单没有单列 overrides，
// 从该私有目录补录其摘要，绝不把尚待解析的项目当作空包。
void readOverrides(const QDir &base, const QString &relative,
                   QJsonObject &files, qsizetype &count,
                   const Cancellation &cancel) {
  const QDir folder(base.filePath(relative));
  fs::checkDirectory(folder);
  for (const auto &entry :
       folder.entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot |
                            QDir::Hidden | QDir::System)) {
    checkCancel(cancel);
    const auto path = relative.isEmpty() ? entry.fileName()
                                         : relative + '/' + entry.fileName();
    require(++count <= 50000 && !fs::link(entry) && fs::safeRelative(path) &&
                path.section('/', 0, 0).compare("zml", Qt::CaseInsensitive) !=
                    0,
            QCoreApplication::translate("PackMigration", "已解析包的覆盖文件路径无效或条目过多。"));
    if (entry.isDir())
      readOverrides(base, path, files, count, cancel);
    else if (!files.contains(path)) {
      require(entry.isFile() && entry.size() <= fs::maxBytes,
              QCoreApplication::translate("PackMigration", "无效的覆盖文件：%1").arg(path));
      files.insert(path, ModUpdate::describe(checked(ModUpdate::fingerprint(
                             entry.absoluteFilePath()))));
    }
  }
}

// 只接受上游明确解析的精确发布。下载过或命中缓存都不能替代平台兼容性和分发校验。
void validateResolved(const ResolvedPack &resolved) {
  require(resolved.pack && resolved.pinned.size() <= 5000,
          QCoreApplication::translate("PackMigration", "缺少已解析的 CurseForge 包或项目过多。"));
  const auto &pack = *resolved.pack;
  const auto files = pack.updateManifest["files"].toObject();
  QMap<QString, QString> ids;
  QSet<QString> releases;
  for (const auto &info : resolved.pinned) {
    const auto &ref = info.project.ref;
    require(ref.sourceId == "curseforge" && info.releases.size() == 1 &&
                !ids.contains(ref.projectId) && info.nextCursor.isEmpty(),
            QCoreApplication::translate("PackMigration",
                "需要逐项核验的单个 CurseForge 发布，不能包含重复项目。"));
    const auto &release = info.releases.first();
    require(
        release.files.size() == 1 &&
            release.channel != ModRelease::Channel::Unknown &&
            !releases.contains(release.releaseId) &&
            (ref.releaseId.isEmpty() || ref.releaseId == release.releaseId) &&
            release.minecraftVersions.contains(pack.spec.minecraftVersion),
        QCoreApplication::translate("PackMigration", "CurseForge 文件不唯一或与目标 Minecraft 不符：%1").arg(ref.projectId));
    const auto &file = release.files.first();
    const bool mod = info.project.kind == ResourceKind::Mod;
    const auto folder = mod ? "mods/"
                        : info.project.kind == ResourceKind::ResourcePack
                            ? "resourcepacks/"
                            : "shaderpacks/";
    const auto path = QString::fromLatin1(folder) + file.fileName;
    const auto entry = files.value(path).toObject();
    const auto url = file.urls.value(0);
    require((mod || info.project.kind == ResourceKind::ResourcePack ||
             info.project.kind == ResourceKind::ShaderPack) &&
                file.fileName.endsWith(mod ? ".jar" : ".zip",
                                       Qt::CaseInsensitive) &&
                fs::safeName(file.fileName) &&
                (!mod || (release.dependencies &&
                          release.loaders.contains(loader(pack.spec)))) &&
                entry["projectId"].toString() == ref.projectId &&
                entry["releaseId"].toString() == release.releaseId &&
                entry["size"].toInteger() == file.size && file.size > 0 &&
                file.hashes.contains("sha1") &&
                !file.hashes.value("sha1").isEmpty() &&
                entry["sha1"].toString().toLower() ==
                    file.hashes.value("sha1").toLower() &&
                file.urls.size() == 1 && url.isValid() && !url.hasFragment() &&
                !url.path().isEmpty() && !url.path().endsWith('/') &&
                url.scheme() == "https" && url.userInfo().isEmpty() &&
                (url.host() == "forgecdn.net" ||
                 url.host().endsWith(".forgecdn.net")) &&
                url.port(443) == 443,
            QCoreApplication::translate("PackMigration", "CurseForge 分发地址、加载器或锁定条目不匹配：%1").arg(path));
    ids.insert(ref.projectId, release.releaseId);
    releases.insert(release.releaseId);
  }
  qsizetype external = 0;
  for (auto it = files.begin(); it != files.end(); ++it) {
    const auto item = it.value().toObject();
    if (item.contains("releaseId") || item.contains("projectId"))
      ++external;
    else
      require(!item["sha512"].toString().isEmpty(),
              QCoreApplication::translate("PackMigration", "覆盖文件缺少 SHA-512。"));
  }
  require(external == ids.size(),
          QCoreApplication::translate("PackMigration", "CurseForge 清单中仍有未经核实的项目。"));
  for (const auto &info : resolved.pinned) {
    const auto &release = info.releases.first();
    if (!release.dependencies)
      continue;
    for (const auto &dep : *release.dependencies) {
      using Kind = ModDependency::Kind;
      if (dep.kind != Kind::Required && dep.kind != Kind::Incompatible)
        continue;
      require(dep.target && dep.target->sourceId == "curseforge" &&
                  !dep.target->projectId.isEmpty(),
              QCoreApplication::translate("PackMigration", "缺少 CurseForge 依赖项目编号。"));
      const bool present =
          ids.contains(dep.target->projectId) &&
          (dep.target->releaseId.isEmpty() ||
           ids.value(dep.target->projectId) == dep.target->releaseId);
      require(present == (dep.kind == Kind::Required),
              QCoreApplication::translate("PackMigration", "新版整合包需要的 CurseForge 项目缺失或与其他项目冲突：%1").arg(dep.target->projectId));
    }
  }
}

QJsonObject cleanManifest(const Modpack &pack, bool curse,
                          const Cancellation &cancel) {
  const auto &data = pack.updateManifest;
  const auto source =
      curse ? QStringLiteral("curseforge") : QStringLiteral("modrinth");
  require(pack.workspace.isValid() &&
              pack.game.absolutePath() == pack.workspace.filePath("game") &&
              data["schema"].toInt() == 1 && data["source"] == source &&
              data["files"].isObject() &&
              data["name"].toString() == pack.name &&
              !pack.name.simplified().isEmpty() && validLabel(pack.name) &&
              validLabel(data["version"].toString()) &&
              (!curse || !data["version"].toString().trimmed().isEmpty()),
          QCoreApplication::translate("PackMigration", "目标包无效或解析尚未完成，请先完成来源和文件校验。"));
  fs::checkDirectory(QDir(pack.workspace.path()));
  fs::checkDirectory(pack.game);
  const auto deps = dependencies(pack.spec);
  require((curse && !data.contains("dependencies")) ||
              data["dependencies"].toObject() == deps,
          QCoreApplication::translate("PackMigration", "整合包清单指定的游戏版本或加载器与要安装的版本不一致。"));
  QJsonObject result{{"schema", 1},
                     {"source", source},
                     {"name", pack.name},
                     {"version", data["version"].toString()},
                     {"dependencies", deps}};
  if (!curse || data.contains("archiveSha512")) {
    require(archiveHash(data), QCoreApplication::translate("PackMigration", "整合包文件的校验值无效。"));
    result.insert("archiveSha512", data["archiveSha512"]);
  }
  auto files = data["files"].toObject();
  if (curse) {
    qsizetype count = 0;
    readOverrides(pack.game, {}, files, count, cancel);
    for (const auto key : {"projectId", "releaseId", "fileId"})
      if (data.contains(key)) {
        require(data[key].toVariant().toLongLong() > 0,
                QCoreApplication::translate("PackMigration", "CurseForge 发布编号无效。"));
        result.insert(key, data[key]);
      }
  }
  validateFiles(files);
  QJsonObject sanitized;
  for (auto it = files.constBegin(); it != files.constEnd(); ++it) {
    const auto entry = it.value().toObject();
    if (curse && !entry.contains("projectId")) {
      const auto folder = it.key().section('/', 0, 0).toCaseFolded();
      require(!it.key().endsWith(".jar", Qt::CaseInsensitive) &&
                  folder != "resourcepacks" && folder != "shaderpacks",
              QCoreApplication::translate("PackMigration", "请先核实 CurseForge 覆盖资源的分发记录：%1").arg(it.key()));
    }
    QJsonObject clean;
    for (const auto key : {"size", "sha1", "sha512"})
      if (entry.contains(key))
        clean.insert(key, entry[key]);
    if (curse && (entry.contains("projectId") || entry.contains("releaseId"))) {
      for (const auto key : {"projectId", "releaseId"}) {
        const auto id = entry[key].toString();
        require(id.toInt() > 0 && QString::number(id.toInt()) == id,
                QCoreApplication::translate("PackMigration", "CurseForge 条目缺少精确编号：%1").arg(it.key()));
        clean.insert(key, id);
      }
    }
    sanitized.insert(it.key(), clean);
  }
  result.insert("files", sanitized);
  return result;
}

void planFiles(PlanData &plan, const QJsonObject &previous,
               const Cancellation &cancel) {
  auto &view = plan.view;
  const auto files = plan.manifest["files"].toObject();
  const auto &original = plan.original;
  const auto &pack = *plan.lease;
  const bool curse = view.source == "curseforge";
  QMap<QString, QUrl> urls;
  if (!curse) {
    for (const auto &download : pack.files) {
      const auto relative = pack.game.relativeFilePath(download.path);
      require(files.contains(relative) && !urls.contains(relative),
              QCoreApplication::translate("PackMigration", "下载条目与目标文件清单不一致。"));
      urls.insert(relative, download.url);
    }
  }

  auto paths = files.keys() + previous.keys() + original.files.keys();
  paths.removeDuplicates();
  paths.sort();

  fs::Tree shape;
  QMap<QString, QString> localJars;
  bool extraMods = false, scripts = false;
  qsizetype omittedSaves = 0;
  for (const auto &path : std::as_const(paths)) {
    checkCancel(cancel);
    const auto old = previous.value(path).toObject();
    const auto next = files.value(path).toObject();
    const auto current = original.files.constFind(path);
    const bool exists = current != original.files.cend();
    const bool world = save(path);
    const bool photos = path.startsWith("screenshots/");
    const bool jar = ModUpdate::modJar(path);
    const bool personal = settings(path);

    if (world || photos || !fs::included(path, true) ||
        original.protectedPaths.contains(path)) {
      if (!next.isEmpty())
        view.files.append(
            {Kind::Omitted, path, {}, {}, QCoreApplication::translate("PackMigration", "不从整合包导入私人数据或存档")});
      if (exists && (world || photos)) {
        if (world && !view.request.copySaves) {
          ++omittedSaves;
          continue;
        }
        shape.add(path, *current);
        plan.copies.append(path);
        view.copyBytes += current->size;
        if (world)
          ++view.saveFiles;
      }
      continue;
    }

    const auto before =
        old.isEmpty() ? QString{}
                      : shortDigest(checked(ModUpdate::readDescription(old)));
    const auto after =
        next.isEmpty() ? QString{}
                       : shortDigest(checked(ModUpdate::readDescription(next)));
    if (personal && (exists || !old.isEmpty())) {
      const bool keep =
          !exists || old.isEmpty() || !ModUpdate::packPath(path) ||
          !sameFile(*current, checked(ModUpdate::readDescription(old)));
      if (keep) {
        if (exists) {
          shape.add(path, *current);
          plan.copies.append(path);
          view.copyBytes += current->size;
        }
        view.files.append({Kind::Kept, path, before, after,
                           exists ? QCoreApplication::translate("PackMigration", "保留本地配置") : QCoreApplication::translate("PackMigration", "此配置已在本地删除，不再复制到新实例")});
        continue;
      }
    }
    if (next.isEmpty()) {
      if (jar && exists && old.isEmpty())
        extraMods = true;
      if (exists &&
          (jar || !old.isEmpty() || path.startsWith("zml/disabled-mods/") ||
           (ModUpdate::packPath(path) && !personal)))
        view.files.append(
            {old.isEmpty() ? Kind::Omitted : Kind::Removed,
             path,
             before,
             {},
             old.isEmpty() ? QCoreApplication::translate("PackMigration", "不属于整合包，只保留在原实例") : QCoreApplication::translate("PackMigration", "新版整合包已移除此文件")});
      continue;
    }
    if (!ModUpdate::packPath(path)) {
      if (path == "servers.dat" || path == "icon.png" ||
          path == "optionsof.txt" || path == "optionsshaders.txt" ||
          path.startsWith("README", Qt::CaseInsensitive))
        view.files.append(
            {Kind::Omitted, path, before, after, QCoreApplication::translate("PackMigration", "不在更新范围内")});
      else
        view.blockers << QCoreApplication::translate("PackMigration", "无法安全应用目标包路径：%1").arg(path);
      continue;
    }
    if (path.startsWith("scripts/") ||
        (path.startsWith("kubejs/") && !personal))
      scripts = true;
    File file;
    file.expected = checked(ModUpdate::readDescription(next));
    file.expected.fileName = path.section('/', -1);
    shape.add(path, {{}, file.expected.size, {}});
    if (urls.contains(path)) {
      file.expected.urls.append(urls.value(path));
      if (jar)
        file.ref = {"modrinth", "mrpack",
                    file.expected.hashes.value(
                        "sha512", file.expected.hashes.value("sha1"))};
    } else {
      require(ModUpdate::safeParents(pack.game, path),
              QCoreApplication::translate("PackMigration", "覆盖文件路径不可用：%1").arg(path));
      file.local = pack.game.absoluteFilePath(path);
      require(bool(ModUpdate::fingerprint(file.local, &file.expected)),
              QCoreApplication::translate("PackMigration", "目标文件缺失或校验失败：%1").arg(path));
      if (curse && next.contains("projectId"))
        file.ref = {"curseforge", next["projectId"].toString(),
                    next["releaseId"].toString()};
    }
    const bool same = exists && sameFile(*current, file.expected);
    if (same && file.local.isEmpty())
      file.local = current->source;
    if (file.local.isEmpty())
      view.downloadBytes += file.expected.size;
    if (jar) {
      if (loader(view.target).isEmpty())
        view.blockers << QCoreApplication::translate("PackMigration", "目标包包含模组却未指定加载器：%1").arg(path);
      if (!file.local.isEmpty())
        localJars.insert(path, file.local);
      if (original.files.contains("zml/disabled-mods/" +
                                  file.expected.fileName))
        view.warnings << QCoreApplication::translate("PackMigration", "原实例已经禁用此文件，新实例会按目标清单启用：%1").arg(path);
    }
    view.files.append({same     ? Kind::Kept
                       : exists ? Kind::Replaced
                                : Kind::Added,
                       path, before, after,
                       same  ? QCoreApplication::translate("PackMigration", "内容相同")
                       : jar ? QCoreApplication::translate("PackMigration", "新版整合包中的模组")
                             : QCoreApplication::translate("PackMigration", "新版整合包中的文件")});
    plan.incoming.insert(path, std::move(file));
  }
  if (extraMods)
    view.warnings
        << QCoreApplication::translate("PackMigration", "自行添加的模组只保留在原实例。请为新实例查找兼容的模组版本。");
  if (scripts)
    view.warnings << QCoreApplication::translate("PackMigration", "目标包含脚本。游戏运行时可能执行这些文件，请核对发布者。");
  if (original.excluded)
    view.warnings
        << QCoreApplication::translate("PackMigration", "备份时会跳过游戏运行时的锁文件和能识别的隐私文件。它们只保留在原实例。");
  if (omittedSaves)
    view.warnings
        << QCoreApplication::translate("PackMigration", "%1 个存档文件仅留在原实例。").arg(omittedSaves);
  if (view.downloadBytes > 0)
    view.warnings
        << QCoreApplication::translate("PackMigration", "下载的模组通过校验后还会检查兼容性。若发现明确的版本冲突，将停止创建新实例。");
  checkJars(view.target, localJars, view.blockers, view.warnings, cancel);
}

Plan build(Request request, std::shared_ptr<const Modpack> pack, bool curse,
           const Cancellation &cancel) {
  checkCancel(cancel);
  require(pack && request.root.isAbsolute() && request.instance.isAbsolute(),
          QCoreApplication::translate("PackMigration", "需要有效的本地整合包、游戏根目录和实例。"));
  require(validLabel(request.newName),
          QCoreApplication::translate("PackMigration", "新实例名称包含不可显示字符。"));
  auto plan = std::make_shared<PlanData>();
  const auto source = fs::locate(request.instance);
  require(source.root.absolutePath() == request.root.absolutePath(),
          QCoreApplication::translate("PackMigration", "原实例不属于此游戏目录。"));
  const auto held = fs::reserve(source.game, {});
  fs::newLocation(request.root, request.newName);
  checkSelection(request.root, request.newName);
  plan->sourceId = identity(source.game);
  plan->original = fs::capture(source);
  request.current.managed = false;
  require(plan->original.versions == config(request.current),
          QCoreApplication::translate("PackMigration", "实例版本与磁盘不一致，请重新打开实例。"));
  checkCancel(cancel);
  auto &view = plan->view;
  view.request = std::move(request);
  view.packName = pack->name;
  view.target = pack->spec;
  runtime(view);
  plan->manifest = cleanManifest(*pack, curse, cancel);
  plan->lease = std::move(pack);
  view.source = plan->manifest["source"].toString();
  view.targetRelease = releaseLabel(plan->manifest);
  const auto old = previousPack(*plan);
  view.warnings << QCoreApplication::translate("PackMigration", "只迁移来源可信的整合包。文件校验通过也不能保证模组、配置和世界兼容，"
                   "请先单独备份重要存档。")
                << QCoreApplication::translate("PackMigration", "不会复制账号、Java 路径、JVM 参数、云绑定或原客户端补丁。");
  planFiles(*plan, old, cancel);
  checkCancel(cancel);
  return plan;
}
} // namespace

bool sameName(const QString &a, const QString &b) {
  return a.normalized(QString::NormalizationForm_C).toCaseFolded() ==
         b.normalized(QString::NormalizationForm_C).toCaseFolded();
}

void checkSelection(const QDir &root, const QString &name) {
  const auto file = root.filePath("zml/instanceSelection.json");
  if (!fs::occupied(QFileInfo(file)))
    return;
  const auto selected =
      fs::parseObject(fs::readSmall(file)).value("selectedInstance");
  require(selected.isString() && !sameName(selected.toString(), name),
          QCoreApplication::translate("PackMigration", "无法确认选中的实例，或已选中新实例。请在首页双击选择原实例。"));
}

FileIdentity identity(const QDir &dir) {
  const auto value =
      directoryIdentity(QFileInfo(dir.absolutePath()).filesystemFilePath());
  require(value.has_value(),
          QCoreApplication::translate("PackMigration", "目录不存在或包含链接：%1").arg(dir.absolutePath()));
  return *value;
}

QJsonObject config(const VersionSpec &spec) {
  QJsonObject result;
  if (!spec.mmcPatchHash.isEmpty()) result.insert("mmcPatchHash", spec.mmcPatchHash);
  for (const auto &c : components)
    if (!(spec.*c.value).isEmpty())
      result.insert(c.key, spec.*c.value);
  return result;
}

QString loader(const VersionSpec &spec) {
  for (const auto &c : components)
    if (c.value != &VersionSpec::minecraftVersion && !(spec.*c.value).isEmpty())
      return QString::fromLatin1(c.title).toLower();
  return {};
}

void verifySource(const PlanData &plan) {
  const auto &req = plan.view.request;
  const auto source = fs::locate(req.instance);
  require(identity(source.game) == plan.sourceId &&
              fs::capture(source).matches(plan.original),
          QCoreApplication::translate("PackMigration", "原实例在预览后已变化，请重新预览。"));
  fs::newLocation(req.root, req.newName);
  checkSelection(req.root, req.newName);
}

Result<Plan> planModrinth(Request request, const QString &archive,
                          Cancellation cancel) {
  return fs::run([&] {
    checkCancel(cancel);
    const QFileInfo info(archive);
    require(info.isFile() && !fs::link(info) && info.size() > 0 &&
                info.size() <= fs::maxBytes,
            QCoreApplication::translate("PackMigration", "请选择可读取的本地 Modrinth 整合包。"));
    const auto id = regularFileIdentity(info.filesystemFilePath());
    require(id.has_value(), QCoreApplication::translate("PackMigration", "无法确认整合包文件。"));
    auto pack = checked(Modpack::unpack(info.absoluteFilePath(), QDir::temp()));
    checkCancel(cancel);
    const auto hash = checked(ModUpdate::fingerprint(info.absoluteFilePath()));
    require(id == regularFileIdentity(info.filesystemFilePath()) &&
                info.size() == hash.size &&
                hash.hashes.value("sha512") ==
                    pack->updateManifest["archiveSha512"].toString(),
            QCoreApplication::translate("PackMigration", "解压期间目标包已变化，请重新预览。"));
    return build(std::move(request), std::move(pack), false, cancel);
  });
}

Result<Plan> planResolved(Request request, ResolvedPack resolved,
                          Cancellation cancel) {
  return fs::run([&] {
    checkCancel(cancel);
    validateResolved(resolved);
    return build(std::move(request), std::move(resolved.pack), true, cancel);
  });
}

Preview preview(const Plan &plan) { return plan ? plan->view : Preview{}; }

bool executable(const Plan &plan) {
  return plan && plan->view.blockers.isEmpty();
}
} // namespace PackMigration
