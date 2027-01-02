#include "../ModUpdate/Update_p.hpp"
#include "Staging_p.hpp"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QScopeGuard>
#include <QUuid>

namespace PackMigration {
namespace {
QByteArray json(const QJsonObject &object) {
  return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

void checkUndoReferences(const QDir &root, const QString &name) {
  checkSelection(root, name);
  const auto groups = root.filePath("zml/instanceNodes.json");
  if (!fs::occupied(QFileInfo(groups)))
    return;
  const auto nodes =
      QJsonDocument::fromJson(fs::readSmall(groups, 16 * 1024 * 1024));
  require(nodes.isArray(), QCoreApplication::translate("PackMigration", "无法核对实例分组。"));
  for (const auto &node : nodes.array()) {
    const auto row = node.toObject();
    require(row["child"].isString() && row["parent"].isString() &&
                !sameName(row["child"].toString(), name) &&
                !sameName(row["parent"].toString(), name),
            QCoreApplication::translate("PackMigration", "新实例已加入分组，或分组无效，无法直接撤销。"));
  }
}

std::unique_ptr<QLockFile> installationLock(const QDir &root) {
  const auto path = root.filePath("zml/install.lock");
  const QFileInfo lockFile(path);
  require(!fs::occupied(lockFile) ||
              (!fs::link(lockFile) &&
               hardLinkCount(lockFile.filesystemFilePath()) == 1u),
          QCoreApplication::translate("PackMigration", "安装锁文件或链接不可用。"));
  auto lock = std::make_unique<QLockFile>(path);
  lock->setStaleLockTime(0);
  require(lock->tryLock(0),
          QCoreApplication::translate("PackMigration", "有安装、启动或清理操作正在使用此游戏目录。"));
  return lock;
}

// 撤销的比较覆盖新实例的整个目录，包括非备份范围的新文件。仅在内存中保存摘要。
void inventory(const QDir &game, fs::Tree &tree, const QString &relative,
               const Cancellation &cancel) {
  const QDir folder(game.filePath(relative));
  fs::checkDirectory(folder);
  for (const auto &entry :
       folder.entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot |
                            QDir::Hidden | QDir::System)) {
    checkCancel(cancel);
    const auto path = relative.isEmpty() ? entry.fileName()
                                         : relative + '/' + entry.fileName();
    require(!fs::link(entry) && fs::safeRelative(path),
            QCoreApplication::translate("PackMigration", "迁移目录内存在链接或非法路径：%1").arg(path));
    if (entry.isDir())
      inventory(game, tree, path, cancel);
    else
      tree.add(path, {{}, entry.size(), fs::digest(entry.absoluteFilePath())});
  }
}

// 用实际文件重建索引。重新链接到正式共享资源库后，不复用私有事务中的库键与文件身份。
void indexMods(const QDir &game, const PlanData &plan,
               const QMap<QString, QString> &entries) {
  const auto held = fs::reserve(game, {});
  InstanceModIndex index;
  index.initialize(game);
  const auto error = index.error();
  require(error.isEmpty(), error);
  const auto before = index.records(ModScope::All);
  auto after = before;
  for (auto &record : after) {
    const auto path = "mods/" + record.fileName;
    const auto it = plan.incoming.constFind(path);
    require(it != plan.incoming.cend() && record.enabled,
            QCoreApplication::translate("PackMigration", "新实例出现计划外的模组：%1").arg(path));
    record.libraryEntry = entries.value(path);
    if (it->ref.sourceId == "curseforge") {
      record.sourceId = it->ref.sourceId;
      record.projectId = it->ref.projectId;
      record.releaseId = it->ref.releaseId;
    }
  }
  auto noChange = [] { return Result<void>{}; };
  checked(index.commitFiles(held, before, after, noChange, noChange));
}

QStringList prepareResult(Stage &stage, fs::Tree &expected,
                          const Cancellation &cancel) {
  const auto &plan = *stage.plan;
  const auto &view = plan.view;
  QMap<QString, QString> jars;
  for (auto it = plan.incoming.cbegin(); it != plan.incoming.cend(); ++it) {
    checkCancel(cancel);
    const auto &path = it.key();
    require(ModUpdate::safeParents(stage.work, path),
            QCoreApplication::translate("PackMigration", "迁移使用的临时位置不可用：%1").arg(path));
    const auto hash = fs::digest(stage.work.filePath(path));
    auto payload = it->expected;
    payload.hashes.insert("sha256", QString::fromLatin1(hash));
    require(bool(ModUpdate::fingerprint(stage.work.filePath(path), &payload)),
            QCoreApplication::translate("PackMigration", "迁移用的临时文件已更改：%1").arg(path));
    expected.add(path, {{}, payload.size, hash});
    if (ModUpdate::modJar(path))
      jars.insert(path, stage.work.filePath(path));
  }
  QStringList blockers, warnings;
  checkJars(view.target, jars, blockers, warnings, cancel);
  require(blockers.isEmpty(), blockers.join('\n'));

  auto manifest = plan.manifest;
  auto files = manifest["files"].toObject();
  const auto &result = stage.result;
  for (auto it = plan.incoming.cbegin(); it != plan.incoming.cend(); ++it) {
    checkCancel(cancel);
    const auto &path = it.key();
    const QFileInfo from(stage.work.filePath(path)), to(result.filePath(path));
    fs::checkParents(result, path);
    require(QDir().mkpath(to.absolutePath()),
            QCoreApplication::translate("PackMigration", "无法创建目标目录：%1").arg(path));
    if (ModUpdate::modJar(path) && !it->expected.urls.isEmpty()) {
      if (!stage.entries.contains(path)) {
        const auto installed = checked(stage.library.install(
            it->ref, it->expected, to.dir(), from.absoluteFilePath(), true));
        require(!installed.entryName.isEmpty(),
                QCoreApplication::translate("PackMigration", "无法关联共享模组：%1").arg(path));
        stage.entries.insert(path, installed.entryName);
      }
      checked(stage.library.linkedEntry(to.absoluteFilePath(),
                                        stage.entries.value(path)));
    } else if (it->ref.sourceId == "curseforge") {
      const auto key = checked(stage.library.linkedEntry(it->local));
      if (!key.isEmpty()) {
        require(bool(createHardLink(QFileInfo(it->local).filesystemFilePath(),
                                    to.filesystemFilePath())),
                QCoreApplication::translate("PackMigration", "无法复用已核验的 CurseForge 资源：%1").arg(path));
        stage.entries.insert(path, key);
        auto item = files.value(path).toObject();
        item.insert("libraryEntry", key);
        files.insert(path, item);
      } else {
        require(bool(moveFileNoReplace(from.filesystemFilePath(),
                                       to.filesystemFilePath())),
                QCoreApplication::translate("PackMigration", "无法为新实例准备整合包文件：%1").arg(path));
      }
    } else {
      require(bool(moveFileNoReplace(from.filesystemFilePath(),
                                     to.filesystemFilePath())),
              QCoreApplication::translate("PackMigration", "无法为新实例准备文件：%1").arg(path));
    }
  }
  manifest.insert("files", files);
  const auto metadata = [&](const QString &path, const QJsonObject &object) {
    const auto bytes = json(object);
    fs::writeNew(result.filePath(path), bytes);
    expected.add(
        path,
        {{},
         bytes.size(),
         QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()});
  };
  metadata(fs::configName, config(view.target));
  metadata(ModUpdate::manifestPath, manifest);
  indexMods(result, plan, stage.entries);
  const QFileInfo index(result.filePath("zml/mods.json"));
  if (fs::occupied(index))
    expected.add("zml/mods.json",
                 {{}, index.size(), fs::digest(index.absoluteFilePath())});
  return warnings;
}
} // namespace

Stage::Stage(Plan plan, ModLibrary library)
    : plan(std::move(plan)), library(std::move(library)),
      workspace(this->plan->view.request.root.filePath(".zml-migrate-XXXXXX")),
      work(workspace.filePath("instances/staged")),
      result(workspace.filePath("next")) {}

// 更新事务只作用于隔离的空实例。保留一次事务的校验、下载、重复 ID
// 检查和失败回退，
// 不向原实例伪造新版本，也不把暂存实例的“撤销更新”记录发布到新实例。
Result<std::shared_ptr<Stage>> prepare(Plan plan, ModLibrary library,
                                       Cancellation cancel) {
  return fs::run([&] {
    checkCancel(cancel);
    const auto &view = plan->view;
    auto stage = std::make_shared<Stage>(plan, std::move(library));
    require(stage->workspace.isValid() && stage->work.mkpath("zml") &&
                stage->result.mkpath("."),
            QCoreApplication::translate("PackMigration", "无法创建迁移暂存目录，请检查可用空间和权限。"));
    fs::writeNew(stage->work.filePath(fs::configName),
                 json(config(view.target)));
    auto update = std::make_shared<ModUpdate::Details>();
    update->kind = ModUpdate::Details::Kind::Pack;
    auto &target = update->target;
    target.root = QDir(stage->workspace.path());
    target.instance = stage->work;
    target.directoryId = identity(stage->work);
    target.spec = view.target;
    target.loader = loader(view.target);
    target.index.initialize(stage->work);
    checked(ModUpdate::checkTarget(target));
    for (auto it = plan->incoming.cbegin(); it != plan->incoming.cend(); ++it) {
      checkCancel(cancel);
      const auto &path = it.key();
      ModUpdate::Payload payload;
      payload.file = it->expected;
      payload.ref = it->ref;
      payload.title = view.packName;
      payload.localPath = it->local;
      if (!it->local.isEmpty()) {
        const auto &base =
            it->local == view.request.instance.absoluteFilePath(path)
                ? view.request.instance
                : plan->lease->game;
        require(ModUpdate::safeParents(base, path) &&
                    base.absoluteFilePath(path) == it->local &&
                    ModUpdate::fingerprint(it->local, &it->expected),
                QCoreApplication::translate("PackMigration", "预览后本地文件已变化：%1").arg(path));
      }
      if (ModUpdate::modJar(path) && !it->expected.urls.isEmpty()) {
        const auto hit = checked(stage->library.install(
            it->ref, it->expected, QDir(stage->result.filePath("mods")), {},
            true));
        if (hit.status != ModLibrary::Status::NeedsDownload) {
          require(!hit.entryName.isEmpty(),
                  QCoreApplication::translate("PackMigration", "缓存出现同名冲突：%1").arg(path));
          stage->entries.insert(path, hit.entryName);
          payload.localPath = stage->result.filePath(path);
        }
      }
      update->changes[path].after = std::move(payload);
    }
    ModUpdate::Payload manifest;
    manifest.contents = json(plan->manifest);
    manifest.file = ModUpdate::fingerprint(manifest.contents);
    update->changes[ModUpdate::manifestPath].after = std::move(manifest);
    stage->update = std::move(update);
    return stage;
  });
}

Result<Outcome> publish(const std::shared_ptr<Stage> &stage, Version runtime,
                        bool reused, Cancellation cancel) {
  return fs::run([&] {
    checkCancel(cancel);
    const auto &plan = *stage->plan;
    const auto &req = plan.view.request;
    Outcome result;
    fs::Tree expected;
    const auto candidateId = identity(stage->result);
    result.warnings = prepareResult(*stage, expected, cancel);
    const auto source = fs::locate(req.instance);
    const auto read = fs::reserve(source.game, {});
    const auto target = fs::newLocation(req.root, req.newName);
    const auto write = fs::reserve(target.game, {});
    verifySource(plan);
    checkCancel(cancel);

    // 分批复制，取消只会丢弃暂存目录。快照和原实例中的可变文件不与新实例共用
    // inode。
    for (qsizetype i = 0; i < plan.copies.size(); i += 128) {
      checkCancel(cancel);
      const auto batch = plan.copies.mid(i, 128);
      fs::copyFiles(req.root, plan.original, batch, stage->result);
      for (const auto &path : batch)
        expected.add(path, plan.original.files.value(path));
    }
    auto token = std::make_shared<UndoData>();
    token->root = req.root;
    token->source = req.instance;
    token->sourceId = plan.sourceId;
    token->target = target.game;
    token->targetId = candidateId;

    const auto create = fs::publicationLock(target, true);
    const auto installing = installationLock(req.root);
    verifyRuntime(req.root, runtime, plan.view.target, cancel);
    checkSelection(req.root, req.newName);
    fs::newLocation(req.root, req.newName);
    checkCancel(cancel);
    result.configurationVersion =
        checked(zml::lifecycle::createConfigurationVersion(
            source.game, QCoreApplication::translate("PackMigration", "跨版本迁移前 · ") + req.newName,
            zml::lifecycle::SnapshotSource::Update, read));
    const auto sourceLock = fs::publicationLock(source);
    // 完整复核生成的配置、共享资源库链接和本地副本。撤销只信任实际发布的这一份清单。
    inventory(stage->result, token->published, {}, cancel);
    require(expected.matches(token->published),
            QCoreApplication::translate("PackMigration", "迁移期间文件已变化，未创建新实例。请重新预览。"));
    for (auto it = stage->entries.cbegin(); it != stage->entries.cend(); ++it) {
      checkCancel(cancel);
      checked(stage->library.linkedEntry(stage->result.filePath(it.key()),
                                         it.value()));
    }
    verifySource(plan);
    verifyRuntimeMetadata(req.root, runtime, plan.view.target);
    require(identity(stage->result) == token->targetId &&
                req.root.mkpath("instances"),
            QCoreApplication::translate("PackMigration", "无法确认新实例目录，请重新预览。"));
    checkCancel(cancel);
    // 最终提交点。已完成的移动不能因迟到的取消请求误报失败。
    fs::moveDirectory(stage->result.absolutePath(), target.game.absolutePath());
    result.instance = target.game;
    result.managedVersion = runtime.directory.dirName();
    result.reused = reused;
    result.javaMajor = runtime.requiredJavaMajorVersion();
    result.javaRequirementLabel = runtime.javaRequirement().label();
    result.undo = std::move(token);
    return result;
  });
}

Result<QString> undo(const Undo &token, Cancellation cancel) {
  return fs::run([&] {
    checkCancel(cancel);
    require(bool(token), QCoreApplication::translate("PackMigration", "没有可撤销的迁移。"));
    const auto &root = token->root;
    const auto from = fs::locate(token->source);
    const auto target = fs::locate(token->target);
    const auto sourceHeld = fs::reserve(from.game, {});
    const auto targetHeld = fs::reserve(target.game, {});
    const auto creating = fs::publicationLock(target, true);
    const auto installing = installationLock(root);
    const auto sourceLock = fs::publicationLock(from);
    const auto targetLock = fs::publicationLock(target);
    require(identity(from.game) == token->sourceId &&
                identity(target.game) == token->targetId,
            QCoreApplication::translate("PackMigration", "实例目录已替换，拒绝撤销。"));
    checkUndoReferences(root, target.name());
    fs::Tree actual;
    inventory(target.game, actual, {}, cancel);
    require(
        actual.matches(token->published),
        QCoreApplication::translate("PackMigration", "新实例在迁移后已修改，无法撤销。可继续使用原实例。"));
    const auto id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const QDir archive(root.filePath("zml/pack-migrations"));
    fs::checkDirectory(archive, true);
    checkCancel(cancel);
    require(archive.mkpath(".") && archive.mkdir(id),
            QCoreApplication::translate("PackMigration", "无法创建用于保留新实例文件的目录。"));
    // 失败时只移除本次创建的空目录，绝不递归删除保管内容。
    auto cleanup = qScopeGuard([&] {
      archive.rmdir(id + "/instances");
      archive.rmdir(id);
    });
    require(archive.mkdir(id + "/instances"),
            QCoreApplication::translate("PackMigration", "无法创建用于保留新实例文件的目录。"));
    const auto path = archive.filePath(id + "/instances/" + target.name());
    fs::checkParents(archive, id + "/instances/" + target.name());
    checkUndoReferences(root, target.name());
    require(identity(from.game) == token->sourceId &&
                identity(target.game) == token->targetId,
            QCoreApplication::translate("PackMigration", "实例目录已替换，拒绝撤销。"));
    checkCancel(cancel);
    fs::moveDirectory(target.game.absolutePath(), path);
    cleanup.dismiss();
    return path;
  });
}
} // namespace PackMigration
