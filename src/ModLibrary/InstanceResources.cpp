#include "ModLibrary/InstanceResources.hpp"
#include "File/ResourceZip.hpp"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopeGuard>
#include <QSet>
#include <QTemporaryDir>

namespace {
template <class T> using Result = std::expected<T, QString>;
bool link(const QFileInfo &info) {
  return info.isSymLink() || info.isJunction();
}
bool occupied(const QString &path) {
  const QFileInfo info(path);
  return info.exists() || link(info);
}

Result<QDir> checked(const QDir &game, const QString &path) {
  const QFileInfo instance(game.absolutePath());
  if (!game.isAbsolute() || !instance.isDir() || link(instance) ||
      link(QFileInfo(instance.absolutePath())) || !ResourceZip::validPath(path))
    return std::unexpected(QCoreApplication::translate("ModLibrary", "实例或资源目录无效。"));
  auto current = game;
  for (const auto &part : path.split('/')) {
    const QFileInfo child(current, part);
    if (link(child) || (child.exists() && !child.isDir()))
      return std::unexpected(QCoreApplication::translate("ModLibrary", "资源目录不能是链接或普通文件：%1").arg(part));
    current = QDir(child.absoluteFilePath());
  }
  return current;
}

bool isWorld(const QDir &dir) {
  const QFileInfo file(dir, "level.dat");
  return file.isFile() && !link(file) && file.size() > 0;
}

Result<QDir> inspect(const QString &zip, ResourceKind kind,
                     const QDir &staging) {
  const QDir extracted(staging.filePath("world"));
  QByteArray meta;
  bool assets = false, data = false, shaders = false;
  QString world;
  auto verified = ResourceZip::visit(
      zip, [&](const QString &name) -> Result<ResourceZip::Output> {
        if (kind == ResourceKind::World) {
          const auto output = extracted.filePath(name);
          if (name == "level.dat" || name.endsWith("/level.dat")) {
            if (!world.isEmpty())
              return std::unexpected(
                  QCoreApplication::translate("ModLibrary", "地图 ZIP 含多个存档，请分别导入。"));
            world = QFileInfo(output).absolutePath();
          }
          return ResourceZip::Output{output};
        }
        if (name == "pack.mcmeta" && kind != ResourceKind::ShaderPack)
          return ResourceZip::Output{{}, &meta};
        assets |= name.startsWith("assets/");
        data |= name.startsWith("data/");
        shaders |= name.startsWith("shaders/");
        return ResourceZip::Output{{}, nullptr, true};
      });
  if (!verified)
    return std::unexpected(verified.error());
  if (kind == ResourceKind::World) {
    if (world.isEmpty() || !isWorld(QDir(world)))
      return std::unexpected(
          QCoreApplication::translate("ModLibrary", "地图 ZIP 中缺少有效的 level.dat。"));
    return QDir(world);
  }
  if (kind == ResourceKind::ShaderPack) {
    if (!shaders)
      return std::unexpected(
          QCoreApplication::translate("ModLibrary", "光影包 ZIP 的根目录中缺少 shaders 文件夹。"));
  } else {
    const auto pack = QJsonDocument::fromJson(meta).object().value("pack");
    if (!pack.isObject() ||
        (kind == ResourceKind::ResourcePack ? !assets : !data))
      return std::unexpected(
          QCoreApplication::translate("ModLibrary", "ZIP 根目录缺少有效的 pack.mcmeta 或 %1 文件夹。")
              .arg(kind == ResourceKind::ResourcePack ? "assets" : "data"));
  }
  return staging;
}

Result<QDir> archives(const QDir &game, const QString &world) {
  if (!ResourceZip::validName(world))
    return std::unexpected(QCoreApplication::translate("ModLibrary", "地图名称无效。"));
  return checked(game, "zml/map-archives/" + world);
}

Result<void> move(const QString &path, const QDir &to) {
  const auto destination = to.filePath(QFileInfo(path).fileName());
  if (occupied(destination) || !to.mkpath("."))
    return std::unexpected(QCoreApplication::translate("ModLibrary", "目标已存在或无法创建目录：%1").arg(destination));
  if (QFileInfo(path).isDir()) {
    if (!QDir().rename(path, destination))
      return std::unexpected(
          QCoreApplication::translate("ModLibrary", "无法移动该目录，请关闭正在使用它的程序。"));
  } else if (!moveFileNoReplace(QFileInfo(path).filesystemFilePath(),
                                QFileInfo(destination).filesystemFilePath())) {
    return std::unexpected(QCoreApplication::translate("ModLibrary", "无法安全移动资源文件。"));
  }
  return {};
}

std::optional<FileIdentity> fileIdentity(const QFileInfo &info) {
  if (const auto id = regularFileIdentity(info.filesystemFilePath()))
    return *id;
  return {};
}

Result<InstalledResource>
worldArchive(const QDir &game, const ModLibrary &library, const QString &name) {
  const auto folder = archives(game, name);
  if (!folder)
    return std::unexpected(folder.error());
  const auto entries = folder->entryInfoList(
      {"*.zip"}, QDir::Files | QDir::NoSymLinks | QDir::Hidden);
  if (entries.size() != 1 || link(entries.first()))
    return std::unexpected(QCoreApplication::translate("ModLibrary", "缺少地图安装包缓存，或找到多个同名缓存。"));
  const auto &zip = entries.first();
  auto entry = library.linkedEntry(zip.absoluteFilePath());
  if (!entry || entry->isEmpty())
    return std::unexpected(QCoreApplication::translate("ModLibrary", "地图安装包已不再关联共享资源库。"));
  InstalledResource item;
  item.target.kind = ResourceKind::World;
  item.name = name;
  item.path = zip.absoluteFilePath();
  item.enabled = false;
  item.archive = zip.fileName();
  item.libraryEntry = *entry;
  item.identity = fileIdentity(zip);
  item.size = zip.size();
  item.modified = zip.lastModified().toMSecsSinceEpoch();
  return item;
}

Result<InstalledResource> describe(const QDir &game, const ModLibrary &library,
                                   const ResourceTarget &target,
                                   const QFileInfo &info, bool enabled) {
  InstalledResource item;
  item.target = target;
  item.name = info.fileName();
  item.path = info.absoluteFilePath();
  item.enabled = enabled;
  item.directory = info.isDir();
  item.modified = info.lastModified().toMSecsSinceEpoch();
  if (!ResourceZip::validName(item.name) || link(info))
    return std::unexpected(QCoreApplication::translate("ModLibrary", "无效的资源文件。"));
  if (!item.directory) {
    if (!info.isFile() || !item.name.endsWith(".zip", Qt::CaseInsensitive) ||
        target.kind == ResourceKind::World)
      return std::unexpected(QCoreApplication::translate("ModLibrary", "无法识别此资源 ZIP，无法在此管理。"));
    item.identity = fileIdentity(info);
    item.size = info.size();
    auto entry = library.linkedEntry(item.path);
    if (!entry)
      return std::unexpected(entry.error());
    item.libraryEntry = *entry;
  } else if (target.kind == ResourceKind::World) {
    if (!isWorld(QDir(item.path)))
      return std::unexpected(QCoreApplication::translate("ModLibrary", "存档信息不可用。"));
    item.identity = fileIdentity(QFileInfo(QDir(item.path), "level.dat"));
    if (const auto stored = worldArchive(game, library, item.name)) {
      item.archive = stored->archive;
      item.libraryEntry = stored->libraryEntry;
    }
  } else {
    const bool shader = target.kind == ResourceKind::ShaderPack;
    const QFileInfo marker(QDir(item.path), shader ? "shaders" : "pack.mcmeta");
    if (link(marker) || (shader ? !marker.isDir() : !marker.isFile()))
      return std::unexpected(QCoreApplication::translate("ModLibrary", "未识别的资源文件夹。"));
    if (!shader)
      item.identity = fileIdentity(marker);
  }
  return item;
}
} // namespace

QString InstanceResources::label(ResourceKind kind) {
  switch (kind) {
  case ResourceKind::Mod:
    return QCoreApplication::translate("ModLibrary", "模组");
  case ResourceKind::Modpack:
    return QCoreApplication::translate("ModLibrary", "整合包");
  case ResourceKind::ResourcePack:
    return QCoreApplication::translate("ModLibrary", "资源包");
  case ResourceKind::ShaderPack:
    return QCoreApplication::translate("ModLibrary", "光影包");
  case ResourceKind::DataPack:
    return QCoreApplication::translate("ModLibrary", "数据包");
  case ResourceKind::World:
    return QCoreApplication::translate("ModLibrary", "地图");
  }
  return {};
}

QStringList InstanceResources::worlds(const QDir &game) {
  QStringList names;
  auto saves = checked(game, "saves");
  if (!saves)
    return names;
  for (const auto &info : saves->entryInfoList(QDir::Dirs | QDir::NoSymLinks |
                                                   QDir::NoDotAndDotDot,
                                               QDir::Name | QDir::IgnoreCase)) {
    if (ResourceZip::validName(info.fileName()) && !link(info) &&
        isWorld(QDir(info.absoluteFilePath())))
      names.append(info.fileName());
  }
  return names;
}

Result<QDir> InstanceResources::directory(const QDir &game,
                                          const ResourceTarget &target,
                                          bool enabled) {
  QString path;
  switch (target.kind) {
  case ResourceKind::Modpack:
    return std::unexpected(QCoreApplication::translate("ModLibrary", "请将整合包导入为新实例。"));
  case ResourceKind::ResourcePack:
    path = "resourcepacks";
    break;
  case ResourceKind::ShaderPack:
    path = "shaderpacks";
    break;
  case ResourceKind::World:
    path = "saves";
    break;
  case ResourceKind::DataPack: {
    if (!ResourceZip::validName(target.world))
      return std::unexpected(QCoreApplication::translate("ModLibrary", "请先选择要安装数据包的存档。"));
    const auto world = checked(game, "saves/" + target.world);
    if (!world || !isWorld(*world))
      return std::unexpected(
          QCoreApplication::translate("ModLibrary", "存档已移动或不可用，请刷新后重试。"));
    // 禁用项和存档一起移动，不能因另一个存档改成同名而重新启用。
    return checked(game,
                   "saves/" + target.world +
                       (enabled ? "/datapacks" : "/zml/disabled-datapacks"));
  }
  default:
    return std::unexpected(QCoreApplication::translate("ModLibrary", "请在模组管理中操作模组。"));
  }
  return checked(game, enabled ? path : "zml/disabled-resources/" + path);
}

Result<QList<InstalledResource>>
InstanceResources::list(const ResourceTarget &target) const {
  QList<InstalledResource> result;
  for (bool enabled : {true, false}) {
    auto folder = directory(game, target, enabled);
    if (!folder)
      return std::unexpected(folder.error());
    for (const auto &file :
         folder->entryInfoList(QDir::Dirs | QDir::Files | QDir::Hidden |
                                   QDir::NoSymLinks | QDir::NoDotAndDotDot,
                               QDir::Name | QDir::IgnoreCase)) {
      if (auto record = describe(game, library, target, file, enabled))
        result.append(std::move(*record));
    }
  }
  // 游戏内删除、重命名或迁移世界后，仍可从原名称找到并回收仅剩的缓存。
  if (target.kind == ResourceKind::World) {
    const auto caches = checked(game, "zml/map-archives");
    if (!caches)
      return std::unexpected(caches.error());
    QSet<QString> seen;
    for (const auto &row : std::as_const(result))
      seen.insert(row.name);
    for (const auto &name :
         caches->entryList(QDir::Dirs | QDir::NoSymLinks | QDir::Hidden |
                           QDir::NoDotAndDotDot)) {
      if (seen.contains(name))
        continue;
      if (auto stored = worldArchive(game, library, name))
        result.append(std::move(*stored));
    }
  }
  return result;
}

// 图标是可选的预览，不影响资源能否安装或启用。
QList<QByteArray> InstanceResources::icons(const InstalledResource &item) const {
  constexpr qsizetype limit = 2 * 1024 * 1024;
  const bool world = item.target.kind == ResourceKind::World;
  QStringList names = world ? QStringList{"icon.png"}
                            : QStringList{"pack.png", "icon.png"};
  if (item.target.kind == ResourceKind::ShaderPack)
    names << "logo.png" << "shaders/pack.png" << "shaders/icon.png"
          << "shaders/logo.png";

  QList<QByteArray> result;
  QString zip;
  if (!item.cacheOnly()) {
    const auto root = directory(game, item.target, item.enabled);
    if (!root || !ResourceZip::validName(item.name) ||
        root->absoluteFilePath(item.name) != item.path)
      return {};
    const QFileInfo source(item.path);
    if (link(source))
      return {};
    if (item.directory) {
      if (!source.isDir())
        return {};
      for (const auto &name : names) {
        if (name.startsWith("shaders/") && link(QFileInfo(QDir(item.path), "shaders")))
          continue;
        const QFileInfo icon(QDir(item.path), name);
        if (link(icon) || !icon.isFile() || icon.size() <= 0 || icon.size() > limit)
          continue;
        QFile file(icon.absoluteFilePath());
        if (file.open(QIODevice::ReadOnly))
          result.append(file.read(limit + 1));
      }
    } else if (item.identity && fileIdentity(source) == item.identity &&
               source.size() == item.size &&
               source.lastModified().toMSecsSinceEpoch() == item.modified) {
      zip = item.path;
    }
  }
  if (world && !item.archive.isEmpty() && result.isEmpty()) {
    const auto folder = archives(game, item.name);
    if (folder && ResourceZip::validName(item.archive))
      zip = folder->absoluteFilePath(item.archive);
  }
  if (zip.isEmpty())
    return result;

  // 地图 ZIP 可以带外层目录。只选取与 level.dat 同级的 icon.png。
  QHash<QString, QByteArray> images;
  QString worldIcon;
  const auto read = ResourceZip::visit(
      zip, [&](const QString &path) -> Result<ResourceZip::Output> {
        if (world && (path == "level.dat" || path.endsWith("/level.dat")))
          worldIcon = path.chopped(9) + "icon.png";
        const bool wanted = world ? path == "icon.png" || path.endsWith("/icon.png")
                                  : names.contains(path);
        if (wanted && images.size() < 8)
          return ResourceZip::Output{{}, &images[path], false, limit};
        return ResourceZip::Output{};
      });
  if (read) {
    if (world)
      names = {worldIcon};
    for (const auto &path : names)
      if (images.contains(path))
        result.append(images.value(path));
  }
  return result;
}

Result<ResourceInstall>
InstanceResources::install(const ResourceTarget &target, const ModRef &ref,
                           const ModFile &file, const QString &downloaded,
                           InstanceModLock::Ptr reservation) const {
  if (!reservation) {
    auto acquired = InstanceModLock::acquire(game);
    if (!acquired)
      return std::unexpected(acquired.error());
    reservation = std::move(*acquired);
  }
  if (!reservation->covers(game) || !ResourceZip::validName(file.fileName) ||
      !file.fileName.endsWith(".zip", Qt::CaseInsensitive) || file.size <= 0 ||
      file.size > 4LL * 1024 * 1024 * 1024 ||
      (!file.hashes.contains("sha1") && !file.hashes.contains("sha256") &&
       !file.hashes.contains("sha512")) ||
      (ref.sourceId != "local" && file.urls.isEmpty()))
    return std::unexpected(
        QCoreApplication::translate("ModLibrary", "只能安装来源允许分发且提供文件大小和校验值的 ZIP。"));
  if (guard && !guard(reservation))
    return std::unexpected(QCoreApplication::translate("ModLibrary", "资源已改变，请刷新后重试。"));
  const auto enabled = directory(game, target);
  if (!enabled)
    return std::unexpected(enabled.error());
  const auto disabled = directory(game, target, false);
  if (!disabled)
    return std::unexpected(disabled.error());
  const bool map = target.kind == ResourceKind::World;
  const auto name = map ? (target.world.isEmpty()
                               ? QFileInfo(file.fileName).completeBaseName()
                               : target.world)
                        : file.fileName;
  if (!ResourceZip::validName(name))
    return std::unexpected(QCoreApplication::translate("ModLibrary", "资源名称无效。"));
  if (occupied(enabled->filePath(name)) || occupied(disabled->filePath(name)))
    return std::unexpected(QCoreApplication::translate("ModLibrary", "已有同名资源或禁用项，未覆盖：%1").arg(name));

  QTemporaryDir staging(game.filePath(".zml-resource-XXXXXX"));
  if (!staging.isValid())
    return std::unexpected(QCoreApplication::translate("ModLibrary", "无法创建实例资源暂存目录。"));
  auto linked = QDir(staging.filePath("link"));
  // 本地文件也可能与已从平台安装的文件相同。先查询共享哈希索引。
  const bool local = ref.sourceId == "local" && !downloaded.isEmpty();
  auto hit =
      library.install(ref, file, linked, local ? QString{} : downloaded, true);
  if (local && hit && hit->status == ModLibrary::Status::NeedsDownload)
    hit = library.install(ref, file, linked, downloaded, true);
  if (!hit)
    return std::unexpected(hit.error());
  if (hit->status == ModLibrary::Status::NeedsDownload)
    return ResourceInstall{{}, true};
  if (hit->entryName.isEmpty())
    return std::unexpected(QCoreApplication::translate("ModLibrary", "无法确认该资源是否与共享资源库共用文件。"));
  auto rollback =
      qScopeGuard([&] { (void)library.uninstall(hit->entryName, linked); });
  const QString zip = linked.filePath(file.fileName);
  const auto content = inspect(zip, target.kind, QDir(staging.path()));
  if (!content)
    return std::unexpected(content.error());
  if (guard && !guard(reservation))
    return std::unexpected(QCoreApplication::translate("ModLibrary", "资源已改变，请刷新后重试。"));

  if (map) {
    const auto cache = archives(game, name);
    if (!cache)
      return std::unexpected(cache.error());
    if (cache->exists() && !cache->isEmpty())
      return std::unexpected(
          QCoreApplication::translate("ModLibrary", "同名地图仍有安装包缓存，请换一个存档名。"));
    if (auto stored = move(zip, *cache); !stored)
      return std::unexpected(stored.error());
    linked = *cache;
    // 玩家会修改世界内容。只共享原始安装包，解压后的文件独立发布。
    if (!enabled->mkpath(".") || occupied(enabled->filePath(name)) ||
        !QDir().rename(content->absolutePath(), enabled->filePath(name)))
      return std::unexpected(
          QCoreApplication::translate("ModLibrary", "无法保存地图，可能已存在同名存档。"));
  } else if (auto published = move(zip, *enabled); !published) {
    return std::unexpected(published.error());
  }
  rollback.dismiss();
  return ResourceInstall{enabled->filePath(name), false};
}

Result<ResourceInstall>
InstanceResources::importLocal(const ResourceTarget &target,
                               const QString &zipPath) const {
  auto reservation = InstanceModLock::acquire(game);
  if (!reservation)
    return std::unexpected(reservation.error());
  const QFileInfo info(zipPath);
  if (!info.isFile() || link(info) || info.size() <= 0 ||
      info.size() > 4LL * 1024 * 1024 * 1024 ||
      !info.fileName().endsWith(".zip", Qt::CaseInsensitive))
    return std::unexpected(
        QCoreApplication::translate("ModLibrary", "请选择不超过 4 GiB 的普通 ZIP 文件。"));
  QFile input(zipPath);
  QCryptographicHash hash(QCryptographicHash::Sha256);
  if (!input.open(QIODevice::ReadOnly) || !hash.addData(&input))
    return std::unexpected(QCoreApplication::translate("ModLibrary", "无法读取资源安装包。"));
  input.close();
  const auto digest = QString::fromLatin1(hash.result().toHex());
  const ModFile file{
      info.fileName(), info.size(), {{"sha256", digest}}, {}, true};
  return install(target, {"local", "zip", digest}, file, zipPath,
                 std::move(*reservation));
}

Result<void> InstanceResources::change(const InstalledResource &item,
                                       Action action) const {
  auto lock = InstanceModLock::acquire(game);
  if (!lock)
    return std::unexpected(lock.error());
  if (guard && !guard(*lock))
    return std::unexpected(QCoreApplication::translate("ModLibrary", "资源已改变，请刷新后重试。"));
  if (item.cacheOnly() && action != Action::Remove)
    return std::unexpected(
        QCoreApplication::translate("ModLibrary", "仅剩安装包缓存，无法启用或禁用存档。"));
  const auto from = item.cacheOnly()
                        ? archives(game, item.name)
                        : directory(game, item.target, item.enabled);
  if (!from)
    return std::unexpected(from.error());
  const auto file = item.cacheOnly() ? item.archive : item.name;
  if (!ResourceZip::validName(file) ||
      from->absoluteFilePath(file) != item.path)
    return std::unexpected(QCoreApplication::translate("ModLibrary", "无效的资源路径。"));
  auto current = item.cacheOnly()
                     ? worldArchive(game, library, item.name)
                     : describe(game, library, item.target,
                                QFileInfo(item.path), item.enabled);
  if (!current || current->directory != item.directory ||
      current->identity != item.identity ||
      (!item.directory && !item.identity) ||
      current->modified != item.modified || current->size != item.size ||
      current->libraryEntry != item.libraryEntry ||
      current->archive != item.archive)
    return std::unexpected(QCoreApplication::translate("ModLibrary", "资源已改变，请刷新后重试。"));
  if (action == Action::Toggle) {
    const auto destination = directory(game, item.target, !item.enabled);
    if (!destination)
      return std::unexpected(destination.error());
    return move(item.path, *destination);
  }
  if (item.target.kind == ResourceKind::World && !item.archive.isEmpty()) {
    auto cache = archives(game, item.name);
    if (!cache)
      return std::unexpected(cache.error());
    return library.uninstall(item.libraryEntry, *cache);
  }
  if (item.directory)
    return std::unexpected(
        QCoreApplication::translate("ModLibrary", "这里无法删除整个资源文件夹或世界存档。可先禁用，让游戏不再加载它。"));
  if (!item.libraryEntry.isEmpty())
    return library.uninstall(item.libraryEntry, *from);
  if (!QFile::remove(item.path))
    return std::unexpected(QCoreApplication::translate("ModLibrary", "无法移除资源文件。"));
  return {};
}
