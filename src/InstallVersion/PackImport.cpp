#include "InstallVersion/PackImport.hpp"
#include "File/ResourceZip.hpp"
#include "ModSource/CurseForgeSource.hpp"
#include <QCoreApplication>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>
#include <QTimer>

namespace {
template <class T> using Result = std::expected<T, QString>;

Result<VersionSpec> readMinecraft(const QJsonObject &mc) {
  VersionSpec spec;
  spec.minecraftVersion = mc["version"].toString();
  static const QRegularExpression version(
      R"(\A[A-Za-z0-9][A-Za-z0-9._+-]{0,127}\z)");
  if (!version.match(spec.minecraftVersion).hasMatch() ||
      spec.minecraftVersion.endsWith('.') || !mc["modLoaders"].isArray())
    return std::unexpected(
        QCoreApplication::translate("InstallVersion", "CurseForge 整合包的 Minecraft 版本或加载器列表无效。"));
  const auto loaders = mc["modLoaders"].toArray();
  if (loaders.isEmpty())
    return spec;
  if (loaders.size() != 1)
    return std::unexpected(
        QCoreApplication::translate("InstallVersion", "暂不支持多加载器 CurseForge 整合包。"));
  const auto loader = loaders.first().toObject();
  const auto id = loader["id"].toString();
  const auto type = id.section('-', 0, 0).toLower();
  const auto number = id.section('-', 1);
  if ((loader.contains("primary") && !loader["primary"].toBool()) ||
      !version.match(number).hasMatch() || number.endsWith('.'))
    return std::unexpected(QCoreApplication::translate("InstallVersion", "CurseForge 主加载器信息无效。"));
  if (type == "forge")
    spec.forgeVersion = number;
  else if (type == "neoforge")
    spec.neoforgeVersion = number;
  else if (type == "fabric")
    spec.fabricVersion = number;
  else if (type == "quilt")
    spec.quiltVersion = number;
  else
    return std::unexpected(QCoreApplication::translate("InstallVersion", "不支持的 CurseForge 加载器：") +
                           type);
  return spec;
}

Result<QString> destination(ResourceKind kind, const QString &name) {
  if (!ResourceZip::validName(name))
    return std::unexpected(QCoreApplication::translate("InstallVersion", "CurseForge 返回了不安全的文件名。"));
  if (kind == ResourceKind::Mod && name.endsWith(".jar", Qt::CaseInsensitive))
    return QStringLiteral("mods");
  if (name.endsWith(".zip", Qt::CaseInsensitive)) {
    if (kind == ResourceKind::ResourcePack)
      return QStringLiteral("resourcepacks");
    if (kind == ResourceKind::ShaderPack)
      return QStringLiteral("shaderpacks");
  }
  return std::unexpected(
      QCoreApplication::translate("InstallVersion", "清单未提供可确定的安装目录或文件类型不支持：") + name);
}

Result<QList<ModInfo>> resolve(CurseForgeSource &source,
                               const QList<ModRef> &refs,
                               const std::shared_ptr<std::atomic_bool> &cancel) {
  using Response = std::expected<QList<ModInfo>, ModSourceError>;
  QFutureWatcher<Response> watcher;
  QEventLoop loop;
  QObject::connect(&watcher, &QFutureWatcherBase::finished, &loop,
                   &QEventLoop::quit);
  QTimer poll;
  if (cancel) {
    QObject::connect(&poll, &QTimer::timeout, &loop, [&] {
      if (cancel->load()) loop.quit();
    });
    poll.start(80);
  }
  watcher.setFuture(source.pinnedFiles(refs));
  if (!watcher.isFinished())
    loop.exec();
  if ((cancel && cancel->load()) || !watcher.isFinished() || watcher.isCanceled())
    return std::unexpected(QCoreApplication::translate("InstallVersion", "已取消来源核验。"));
  const auto response = watcher.result();
  if (!response)
    return std::unexpected(response.error().message);
  return *response;
}
} // namespace

Result<PackImport> PackImport::open(const QString &path, const QDir &root) {
  PackImport result;
  const bool jsonOnly = path.endsWith(".json", Qt::CaseInsensitive);
  QByteArray manifest;
  bool curse = false, modrinth = false;
  if (jsonOnly) {
    const QFileInfo info(path);
    QFile input(path);
    if (!info.isFile() || info.isSymLink() || info.isJunction() ||
        !input.open(QIODevice::ReadOnly) || input.size() > 16 * 1024 * 1024)
      return std::unexpected(
          QCoreApplication::translate("InstallVersion", "无法读取 CurseForge 清单或文件过大。"));
    manifest = input.read(16 * 1024 * 1024);
    curse = true;
  } else if (!path.endsWith(".mrpack", Qt::CaseInsensitive)) {
    auto read = ResourceZip::visit(
        path, [&](const QString &name) -> Result<ResourceZip::Output> {
          if (name == "manifest.json") {
            curse = true;
            return ResourceZip::Output{{}, &manifest};
          }
          if (name == "modrinth.index.json")
            modrinth = true;
          return ResourceZip::Output{};
        });
    if (!read)
      return std::unexpected(read.error());
  }
  if (!curse) {
    auto unpacked = Modpack::unpack(path, root);
    if (!unpacked)
      return std::unexpected(unpacked.error());
    result.pack = std::move(*unpacked);
    return result;
  }
  if (modrinth)
    return std::unexpected(QCoreApplication::translate("InstallVersion",
        "ZIP 同时含有 CurseForge 和 Modrinth 清单，无法确定格式。"));

  const auto data = QJsonDocument::fromJson(manifest).object();
  const auto name = data["name"].toString().trimmed();
  const auto files = data["files"].toArray();
  if (data["manifestType"] != "minecraftModpack" ||
      data["manifestVersion"].toInt() != 1 || name.isEmpty() ||
      !data["files"].isArray() || files.size() > 5000 ||
      (data.contains("overrides") && !data["overrides"].isString()))
    return std::unexpected(
        QCoreApplication::translate("InstallVersion", "无效或不支持的 CurseForge v1 清单。"));
  const auto spec = readMinecraft(data["minecraft"].toObject());
  if (!spec)
    return std::unexpected(spec.error());
  QSet<int> ids;
  for (const auto &item : files) {
    const auto obj = item.toObject();
    const auto projectId = obj["projectID"].toInt();
    const auto fileId = obj["fileID"].toInt();
    if (projectId <= 0 || fileId <= 0 || ids.contains(fileId) ||
        (obj.contains("required") && !obj["required"].isBool()))
      return std::unexpected(QCoreApplication::translate("InstallVersion",
          "CurseForge 项目/文件编号无效、重复或可选项标记错误。"));
    ids.insert(fileId);
    auto &list =
        obj["required"].toBool(true) ? result.required : result.optional;
    list.append(
        {"curseforge", QString::number(projectId), QString::number(fileId)});
  }

  auto prefix = data["overrides"].toString("overrides");
  if (prefix.endsWith('/'))
    prefix.chop(1);
  if (!ResourceZip::validPath(prefix))
    return std::unexpected(QCoreApplication::translate("InstallVersion", "CurseForge 覆盖目录无效。"));
  if (root.canonicalPath().isEmpty())
    return std::unexpected(QCoreApplication::translate("InstallVersion", "游戏目录不存在。"));
  auto pack = std::make_shared<Modpack>(QDir(root.canonicalPath()));
  if (!pack->workspace.isValid() || !pack->game.mkpath("."))
    return std::unexpected(QCoreApplication::translate("InstallVersion", "无法创建整合包暂存目录。"));
  pack->name = name;
  pack->spec = *spec;
  pack->updateManifest = {{"schema", 1},
                          {"source", "curseforge"},
                          {"name", name},
                          {"version", data["version"].toString()}};
  if (!jsonOnly) {
    prefix += '/';
    auto read = ResourceZip::visit(
        path, [&](const QString &entry) -> Result<ResourceZip::Output> {
          if (!entry.startsWith(prefix))
            return ResourceZip::Output{};
          const auto relative = entry.mid(prefix.size());
          if (relative.section('/', 0, 0).compare("zml", Qt::CaseInsensitive) ==
              0)
            return std::unexpected(
                QCoreApplication::translate("InstallVersion", "整合包不能写入实例的 zml 目录。"));
          return ResourceZip::Output{pack->game.filePath(relative)};
        });
    if (!read)
      return std::unexpected(read.error());
  }
  result.pack = std::move(pack);
  return result;
}

Result<void> PackImport::prepare(const ModLibrary &library,
                                 bool includeOptional,
                                 std::shared_ptr<std::atomic_bool> cancel) {
  auto refs = required;
  if (includeOptional)
    refs.append(optional);
  if (!isCurseForge() || refs.isEmpty())
    return {};
  if (!CurseForgeSource::available())
    return std::unexpected(QCoreApplication::translate("InstallVersion",
        "请在「设置 → 镜像源 → CurseForge」输入获授权的 API Key 或启用镜像。"));
  CurseForgeSource source;
  QSet<QString> targets;
  // 先核实所有条目和分发许可，再命中缓存或提交下载。缺失文件不能当作成功。
  for (qsizetype i = 0; i < refs.size(); i += 50) {
    if (cancel && cancel->load()) return std::unexpected(QCoreApplication::translate("InstallVersion", "已取消来源核验。"));
    const auto batch = resolve(source, refs.mid(i, 50), cancel);
    if (!batch)
      return std::unexpected(batch.error());
    for (const auto &info : *batch) {
      const auto &release = info.releases.first();
      const auto &file = release.files.first();
      auto ref = info.project.ref;
      ref.releaseId = release.releaseId;
      if (file.urls.isEmpty() || !file.hashes.contains("sha1"))
        return std::unexpected(
            QCoreApplication::translate("InstallVersion", "CurseForge 未提供可分发且可校验的客户端文件 "
                           "%1（项目 %2，文件 %3）。%4")
                .arg(file.fileName, ref.projectId, ref.releaseId,
                     info.project.projectUrl.toString()));
      const auto folder = destination(info.project.kind, file.fileName);
      if (!folder)
        return std::unexpected(folder.error());
      const auto relative = *folder + '/' + file.fileName;
      const auto key = relative.toCaseFolded();
      if (targets.contains(key) || pack->game.exists(relative))
        return std::unexpected(
            QCoreApplication::translate("InstallVersion", "CurseForge 清单与其他文件冲突：") + relative);
      targets.insert(key);
      items.append({ref, file, *folder, {}, {}});
      if (info.project.kind == ResourceKind::Mod && release.dependencies) {
        ModInfo evidence;
        evidence.project.ref = ref;
        evidence.releases.append(release);
        for (auto &entry : evidence.releases.first().files) entry.urls.clear();
        pack->verifiedMods.append(std::move(evidence));
      }
    }
  }
  for (auto &item : items) {
    if (cancel && cancel->load()) return std::unexpected(QCoreApplication::translate("InstallVersion", "已取消整合包准备。"));
    const QDir target(pack->game.filePath(item.folder));
    auto hit = library.install(item.ref, item.file, target, {}, true);
    if (!hit)
      return std::unexpected(hit.error());
    if (hit->status != ModLibrary::Status::NeedsDownload) {
      item.libraryEntry = hit->entryName;
      continue;
    }
    VersionInstallFile file;
    item.downloadedPath = pack->workspace.filePath(
        "payload/" + item.ref.releaseId + "/" + item.file.fileName);
    file.path = item.downloadedPath;
    file.url = item.file.urls.first();
    file.sha1 = item.file.hashes.value("sha1");
    file.size = item.file.size;
    pack->files.append(file);
  }
  return {};
}

Result<void> PackImport::linkFiles(const ModLibrary &library,
                                   std::shared_ptr<std::atomic_bool> cancel) {
  if (!isCurseForge())
    return {};
  QJsonObject files;
  for (auto &item : items) {
    if (cancel && cancel->load()) return std::unexpected(QCoreApplication::translate("InstallVersion", "已取消整合包准备。"));
    if (!item.downloadedPath.isEmpty()) {
      auto installed = library.install(item.ref, item.file,
                                       QDir(pack->game.filePath(item.folder)),
                                       item.downloadedPath, true);
      if (!installed)
        return std::unexpected(installed.error());
      item.libraryEntry = installed->entryName;
    }
    if (item.libraryEntry.isEmpty())
      return std::unexpected(
          QCoreApplication::translate("InstallVersion", "无法确认 CurseForge 文件的共享库链接：") +
          item.file.fileName);
    files.insert(item.folder + '/' + item.file.fileName,
                 QJsonObject{{"projectId", item.ref.projectId},
                             {"releaseId", item.ref.releaseId},
                             {"libraryEntry", item.libraryEntry},
                             {"size", item.file.size},
                             {"sha1", item.file.hashes.value("sha1")}});
  }
  pack->updateManifest.insert("files", files);
  return {};
}

Result<void> PackImport::recordOrigins(const QDir &instance,
                                       const QJsonObject &manifest,
                                       const InstanceModIndex &index,
                                       const ModLibrary &library) {
  if (!index.isFor(instance))
    return std::unexpected(QCoreApplication::translate("InstallVersion", "实例索引不可用。"));
  const auto lease = InstanceModLock::acquire(instance);
  if (!lease)
    return std::unexpected(lease.error());
  if (const auto message = index.error(); !message.isEmpty())
    return std::unexpected(message);
  const auto files = manifest["files"].toObject();
  QList<InstalledModRecord> records;
  for (auto record : index.records()) {
    const auto relative = "mods/" + record.fileName;
    if (!files.contains(relative))
      continue;
    const auto origin = files.value(relative).toObject();
    const auto entry = origin["libraryEntry"].toString();
    if (entry.isEmpty() ||
        !library.linkedEntry(instance.filePath(relative), entry))
      return std::unexpected(QCoreApplication::translate("InstallVersion", "导入后模组链接已改变：") +
                             record.fileName);
    record.sourceId = "curseforge";
    record.projectId = origin["projectId"].toString();
    record.releaseId = origin["releaseId"].toString();
    record.libraryEntry = entry;
    records.append(std::move(record));
  }
  Result<void> result;
  auto saved = index.batch([&](InstanceModIndex staged) {
    for (const auto &record : records) {
      result = staged.upsert(record);
      if (!result)
        break;
    }
  });
  return saved ? result : saved;
}
