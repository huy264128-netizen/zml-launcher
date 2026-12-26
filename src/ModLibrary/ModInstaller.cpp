#include "ModLibrary/ModInstaller.hpp"
#include "ModLibrary/InstanceModManager.hpp"
#include "ModLibrary/ModMetadata.hpp"
#include <QCoreApplication>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QSet>
#include <QTemporaryDir>
#include <QTimer>
#include <QPointer>
#include <QtConcurrent/QtConcurrentRun>
#include <memory>

namespace {
bool loaderConflicts(const QString &existingLoader, const QString &newLoader) {
  if (existingLoader.isEmpty() || newLoader.isEmpty())
    return false;
  const QString a = existingLoader.toLower();
  const QString b = newLoader.toLower();
  if (a == b)
    return false;
  if ((a == "legacy_forge" && b == "forge") ||
      (a == "forge" && b == "legacy_forge"))
    return false;
  return true;
}

bool versionsMatch(const InstalledModRecord &existing,
                   const PlannedMod &planned,
                   const std::optional<ModMetadata> &meta) {
  if (!existing.releaseId.isEmpty() && !planned.ref.releaseId.isEmpty() &&
      existing.releaseId == planned.ref.releaseId)
    return true;
  if (!existing.version.isEmpty()) {
    if (!planned.version.isEmpty() && existing.version == planned.version)
      return true;
    if (meta && !meta->version.isEmpty() && existing.version == meta->version)
      return true;
  }
  return false;
}

InstalledModRecord buildRecord(const PlannedMod &planned,
                               const QString &installedPath,
                               const QString &libraryEntry,
                               const std::optional<ModMetadata> &meta) {
  const QFileInfo info(installedPath);
  InstalledModRecord rec;
  rec.fileName = info.fileName();
  rec.fileSize = info.size();
  rec.lastModifiedMs = info.lastModified().toMSecsSinceEpoch();
  if (meta) {
    rec.modIds = meta->modIds;
    rec.loader = meta->loader;
    rec.displayName = meta->displayName;
    rec.version = meta->version;
  }
  if (rec.modIds.isEmpty())
    rec.modIds = planned.modIds;
  if (rec.displayName.isEmpty())
    rec.displayName = planned.title;
  if (rec.version.isEmpty())
    rec.version = planned.version;
  rec.sourceId = planned.ref.sourceId;
  rec.projectId = planned.ref.projectId;
  rec.releaseId = planned.ref.releaseId;
  rec.libraryEntry = libraryEntry;
  return rec;
}

class Operation final : public QObject {
  Q_DECLARE_TR_FUNCTIONS(Operation)
public:
  Operation(DownloadManager &downloads, ModLibrary library, QDir target,
            QList<PlannedMod> files, QList<ModRemoval> removals,
            InstanceModIndex instanceMods, InstanceModLock::Ptr reservation,
            std::function<void(DownloadTaskPtr)> taskAdded,
            std::function<void(ModInstallOutcome)> finished)
      : QObject(&downloads), downloads(downloads), library(std::move(library)),
        target(std::move(target)), files(std::move(files)),
        pendingRemovals(std::move(removals)),
        instanceMods(std::move(instanceMods)),
        reservation(std::move(reservation)), taskAdded(std::move(taskAdded)),
        finished(std::move(finished)) {
    for (const auto &removal : pendingRemovals)
      plannedRemovalNames.insert(removal.fileName);
    timer.setInterval(300);
    connect(&timer, &QTimer::timeout, this, [this] {
      const QPointer<Operation> guard(this);
      if (task)
        this->downloads.refreshTask(task);
      if (guard) inspect();
    });
    connect(&downloads, &DownloadManager::taskChanged, this,
            [this](const DownloadTaskPtr &changed) {
              if (task && task == changed)
                inspect();
            });
  }

  void start() {
    if (cursor == files.size()) {
      applyRemovals();
      return;
    }
    install();
  }

private:
  struct StepResult {
    enum class Action { Installed, NeedsDownload, Skipped, Failed };
    Action action = Action::Failed;
    QString error;
    QString skipNote;
    QList<ModRemoval> extraRemovals;
    bool replacedSameName = false;
    QString reusedName;
  };

  void install(const QString &downloaded = {}) {
    const auto planned = files.at(cursor);
    InstalledModRecord replacing;
    for (const auto &removal : std::as_const(pendingRemovals))
      if (removal.fileName == planned.file.fileName)
        replacing = removal.snapshot;
    const auto removalNamesSnapshot = plannedRemovalNames;

    (void)QtConcurrent::run(
        [library = library, target = target, planned, downloaded,
         instanceMods = instanceMods, lease = staging, replacing,
         reservation = reservation, removalNamesSnapshot] -> StepResult {
          const QFileInfo gameDir(
              QFileInfo(target.absolutePath()).absolutePath());
          if (!gameDir.isDir() || gameDir.isSymLink() || gameDir.isJunction())
            return {StepResult::Action::Failed, tr("实例目录已移除或不可用。"),
                    {}, {}, false};

          InstanceModManager manager(gameDir.absoluteFilePath(), library,
                                     instanceMods);
          if (instanceMods.isInitialized()) {
            if (auto held = manager.reserve(reservation); !held)
              return {StepResult::Action::Failed, held.error()};
          }
          if (planned.enable) {
            if (planned.enable->enabled || planned.file.hashes.isEmpty())
              return {StepResult::Action::Failed,
                      tr("禁用文件的安装计划已失效。")};
            if (auto enabled =
                    manager.setEnabled(*planned.enable, true, &planned.file);
                !enabled)
              return {StepResult::Action::Failed, enabled.error()};
            return {StepResult::Action::Installed};
          }
          std::optional<ModMetadata> downloadedMeta;
          QList<ModRemoval> extraRemovals;
          auto previous = replacing;

          // 对下载到暂存目录的新文件在入库前做真实 modId 确认。
          if (!downloaded.isEmpty()) {
            if (const auto parsed = readModMetadata(downloaded))
              downloadedMeta = *parsed;
            if (planned.preview &&
                (!downloadedMeta ||
                 !downloadedMeta->sameConstraints(*planned.preview)))
              return {StepResult::Action::Failed,
                      tr("%1 的 JAR 清单与选版预览不一致，请重新解析。")
                          .arg(planned.title)};
            if (downloadedMeta && instanceMods.isInitialized()) {
              QList<InstalledModRecord> unexpectedMatches;
              QSet<QString> seenFiles;
              for (const auto &id : downloadedMeta->modIds) {
                for (const auto &rec : instanceMods.findByModId(id)) {
                  if (removalNamesSnapshot.contains(rec.fileName) ||
                      seenFiles.contains(rec.fileName))
                    continue;
                  seenFiles.insert(rec.fileName);
                  unexpectedMatches.append(rec);
                }
              }

              if (!unexpectedMatches.isEmpty()) {
                const auto &first = unexpectedMatches.first();
                const QString existingVer =
                    first.version.isEmpty() ? first.fileName : first.version;
                const QString idsText = downloadedMeta->modIds.join(", ");
                if (planned.isRoot) {
                  const bool exactSame =
                      unexpectedMatches.size() == 1 &&
                      versionsMatch(first, planned, downloadedMeta);
                  if (exactSame) {
                    return {StepResult::Action::Skipped,
                            {},
                            tr("%1 · 实例中已存在相同版本 %2（modId: %3）")
                                .arg(planned.title, existingVer, idsText),
                            {},
                            false};
                  }
                  for (const auto &rec : unexpectedMatches) {
                    if (rec.fileName == planned.file.fileName)
                      previous = rec;
                    extraRemovals.append(
                        {rec.fileName, rec.libraryEntry, rec.version,
                         rec.modIds,
                         tr("主模组升级替换（%1 → %2）")
                             .arg(existingVer, planned.version),
                         rec});
                  }
                } else {
                  const bool existingUsable =
                      !planned.pinnedVersion &&
                      !loaderConflicts(first.loader, downloadedMeta->loader);
                  if (existingUsable) {
                    return {StepResult::Action::Skipped,
                            {},
                            tr("%1 · 前置依赖已有可用版本 %2（modId: %3）")
                                .arg(planned.title, existingVer, idsText),
                            {},
                            false};
                  }
                  for (const auto &rec : unexpectedMatches) {
                    if (rec.fileName == planned.file.fileName)
                      previous = rec;
                    extraRemovals.append(
                        {rec.fileName, rec.libraryEntry, rec.version,
                         rec.modIds,
                         tr("前置依赖升级替换（%1 → %2）")
                             .arg(existingVer, planned.version),
                         rec});
                  }
                }
              }
            }
          }

          // 若目标路径已有同名旧文件在删除列表中，先移入临时备份；失败或需下载时还原。
          const QString targetPath =
              target.absoluteFilePath(planned.file.fileName);
          std::optional<QTemporaryDir> backupDir;
          QString backupPath, oldEntry;
          if (!previous.fileName.isEmpty()) {
            if (previous.fileName != planned.file.fileName || !previous.enabled)
              return {StepResult::Action::Failed,
                      tr("待替换文件与安装计划不符。")};
            const auto verified = manager.verify(previous);
            if (!verified)
              return {StepResult::Action::Failed, verified.error()};
            oldEntry = *verified;
            backupDir.emplace(target.filePath(".replace-XXXXXX"));
            if (!backupDir->isValid())
              return {StepResult::Action::Failed,
                      tr("无法创建旧模组备份目录。")};
            backupPath = backupDir->filePath(previous.fileName);
            if (!moveFileNoReplace(QFileInfo(targetPath).filesystemFilePath(),
                                   QFileInfo(backupPath).filesystemFilePath()))
              return {StepResult::Action::Failed,
                      tr("无法备份旧模组：%1").arg(targetPath)};
          }

          // 同名替换必须发布到原路径，不能把另一个改名的本地副本当成替换结果。
          const auto result = library.install(planned.ref, planned.file, target,
                                              downloaded, !backupDir);
          if (!result || result->status == ModLibrary::Status::NeedsDownload) {
            if (backupDir && !moveFileNoReplace(
                                 QFileInfo(backupPath).filesystemFilePath(),
                                 QFileInfo(targetPath).filesystemFilePath())) {
              backupDir->setAutoRemove(false);
              return {StepResult::Action::Failed,
                      tr("旧模组还原失败，备份保留在 %1").arg(backupPath)};
            }
            if (!result)
              return {StepResult::Action::Failed, result.error()};
            return {StepResult::Action::NeedsDownload};
          }

          // 安装成功，若原文件来自本地缓存且未解析元数据，补读一次元数据写入实例索引。
          if (instanceMods.isInitialized()) {
            const auto actualPath =
                result->existingFileName.isEmpty()
                    ? targetPath
                    : target.absoluteFilePath(result->existingFileName);
            if (!downloadedMeta) {
              if (const auto parsed = readModMetadata(actualPath))
                downloadedMeta = *parsed;
            }
            auto entry = result->entryName;
            if (result->status == ModLibrary::Status::AlreadyPresent) {
              const auto linked = library.linkedEntry(actualPath);
              if (!linked)
                return {StepResult::Action::Failed, linked.error()};
              entry = *linked;
            }
            const auto saved = instanceMods.upsert(
                buildRecord(planned, actualPath, entry, downloadedMeta));
            if (backupDir && !oldEntry.isEmpty()) {
              backupDir->setAutoRemove(false);
              if (auto removed =
                      library.uninstall(oldEntry, QDir(backupDir->path()));
                  !removed)
                return {StepResult::Action::Failed,
                        removed.error() + " · " + backupPath};
              backupDir->setAutoRemove(true);
            }
            if (!saved)
              return {StepResult::Action::Failed, saved.error()};
          }

          return {StepResult::Action::Installed,
                  {},
                  {},
                  std::move(extraRemovals),
                  !backupPath.isEmpty(),
                  result->existingFileName};
        })
        .then(this, [this, fileName = planned.enable ? planned.enable->fileName
                                                     : planned.file.fileName](
                        StepResult step) {
          if (step.action == StepResult::Action::Failed) {
            end(step.error);
            return;
          }
          if (step.action == StepResult::Action::NeedsDownload) {
            if (staging)
              end(tr("下载结束后未找到文件。"));
            else
              download();
            return;
          }
          for (auto &removal : step.extraRemovals) {
            if (!plannedRemovalNames.contains(removal.fileName)) {
              plannedRemovalNames.insert(removal.fileName);
              pendingRemovals.append(std::move(removal));
            }
          }
          if (step.action == StepResult::Action::Skipped) {
            staging.reset();
            ++outcome.skippedCount;
            if (!step.skipNote.isEmpty())
              outcome.skippedNotes.append(step.skipNote);
            ++cursor;
            start();
            return;
          }
          // Installed
          staging.reset();
          installedFileNames.insert(
              step.reusedName.isEmpty() ? fileName : step.reusedName);
          if (step.replacedSameName) {
            ++outcome.removedCount;
            outcome.removedFiles.append(fileName);
          }
          if (files.at(cursor).enable)
            ++outcome.enabledCount;
          else
            ++outcome.installedCount;
          ++cursor;
          start();
        });
  }

  void applyRemovals() {
    if (pendingRemovals.isEmpty()) {
      end({});
      return;
    }
    const auto removals = pendingRemovals;
    const auto installedNames = installedFileNames;
    (void)QtConcurrent::run([library = library, target = target, removals,
                             installedNames, reservation = reservation,
                             instanceMods = instanceMods] {
      ModInstallOutcome result;
      InstanceModManager manager(QFileInfo(target.absolutePath()).dir(),
                                 library, instanceMods);
      if (auto held = manager.reserve(reservation); !held) {
        result.error = held.error();
        return result;
      }
      for (const auto &removal : removals) {
        if (installedNames.contains(removal.fileName))
          continue;
        const auto &rec = removal.snapshot;
        if (!rec.enabled || rec.fileName != removal.fileName ||
            rec.libraryEntry != removal.libraryEntry) {
          result.error = tr("旧模组的移除计划已失效：%1").arg(removal.fileName);
          break;
        }
        if (auto removed = manager.uninstall(rec); !removed) {
          result.error = removed.error();
          break;
        }
        result.removedFiles.append(removal.fileName);
      }
      return result;
    }).then(this, [this](ModInstallOutcome removed) {
      outcome.removedCount += removed.removedFiles.size();
      outcome.removedFiles.append(removed.removedFiles);
      end(removed.error);
    });
  }

  void download() {
    const auto &file = files.at(cursor).file;
    staging = std::make_shared<QTemporaryDir>();
    if (!staging->isValid()) {
      end(tr("无法创建模组下载暂存目录。"));
      return;
    }

    QStringList urls;
    for (const auto &url : file.urls)
      if (url.scheme() == "https" && url.isValid())
        urls.append(url.toString(QUrl::FullyEncoded));
    if (urls.isEmpty()) {
      end(tr("缺少有效的 HTTPS 下载地址。"));
      return;
    }
    const QPointer<Operation> guard(this);
    const auto created = downloads.downloadFor(DownloadTask::Category::Mod, urls, staging->path(),
                                 QStringLiteral("payload.jar"), file.fileName);
    if (!guard) return;
    task = created;
    if (!task) {
      end(tr("无法开始下载模组。请检查「下载中心」的任务状态后重试。"));
      return;
    }
    timer.start();
    if (taskAdded) taskAdded(task);
    if (guard) inspect();
  }

  void inspect() {
    if (!task)
      return;
    const auto state = task->state();
    if (state == DownloadTask::State::Complete) {
      task.reset();
      timer.stop();
      install(staging->filePath("payload.jar"));
    } else if (state == DownloadTask::State::Failed ||
               state == DownloadTask::State::Removed) {
      const auto message = task->error();
      task.reset();
      end(message.isEmpty() ? tr("模组下载失败。") : message);
    }
  }

  void end(const QString &error) {
    timer.stop();
    if (!error.isEmpty()) {
      outcome.error =
          cursor < files.size()
              ? files.at(cursor).file.fileName + " · " + error
              : error;
    }
    reservation.reset();
    deleteLater();
    finished(std::move(outcome));
  }

  DownloadManager &downloads;
  ModLibrary library;
  QDir target;
  QList<PlannedMod> files;
  QList<ModRemoval> pendingRemovals;
  QSet<QString> plannedRemovalNames;
  QSet<QString> installedFileNames;
  InstanceModIndex instanceMods;
  InstanceModLock::Ptr reservation;
  std::function<void(DownloadTaskPtr)> taskAdded;
  std::function<void(ModInstallOutcome)> finished;
  QTimer timer;
  DownloadTaskPtr task;
  std::shared_ptr<QTemporaryDir> staging;
  qsizetype cursor = 0;
  ModInstallOutcome outcome;
};
} // namespace

void installMods(DownloadManager &downloads, ModLibrary library, QDir target,
                 QList<PlannedMod> files,
                 std::function<void(DownloadTaskPtr)> taskAdded,
                 std::function<void(qsizetype, const QString &)> finished) {
  installMods(downloads, std::move(library), std::move(target),
              std::move(files), {}, {}, std::move(taskAdded),
              [finished = std::move(finished)](ModInstallOutcome outcome) {
                finished(outcome.installedCount + outcome.enabledCount,
                         outcome.error);
              });
}

void installMods(DownloadManager &downloads, ModLibrary library, QDir target,
                 QList<PlannedMod> files, QList<ModRemoval> removals,
                 InstanceModIndex instanceMods,
                 std::function<void(DownloadTaskPtr)> taskAdded,
                 std::function<void(ModInstallOutcome)> finished,
                 InstanceModLock::Ptr reservation) {
  const auto instance = QFileInfo(target.absolutePath()).dir();
  if (!reservation) {
    auto acquired = InstanceModLock::acquire(instance);
    if (!acquired) {
      ModInstallOutcome result;
      result.error = acquired.error();
      finished(std::move(result));
      return;
    }
    reservation = std::move(*acquired);
  }
  if (!reservation->covers(instance) || target.dirName() != "mods") {
    ModInstallOutcome result;
    result.error = QObject::tr("无效的模组安装目录。");
    finished(std::move(result));
    return;
  }
  auto *operation = new Operation(
      downloads, std::move(library), std::move(target), std::move(files),
      std::move(removals), std::move(instanceMods), std::move(reservation),
      std::move(taskAdded), std::move(finished));
  operation->start();
}
