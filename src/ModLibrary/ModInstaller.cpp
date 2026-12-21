#include "ModLibrary/ModInstaller.hpp"
#include "ModLibrary/ModMetadata.hpp"
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QSet>
#include <QTemporaryDir>
#include <QTimer>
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
  rec.fileName = planned.file.fileName;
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
public:
  Operation(DownloadManager &downloads, ModLibrary library, QDir target,
            QList<PlannedMod> files, QList<ModRemoval> removals,
            InstanceModIndex instanceMods,
            std::function<void(DownloadTaskPtr)> taskAdded,
            std::function<void(ModInstallOutcome)> finished)
      : QObject(&downloads), downloads(downloads), library(std::move(library)),
        target(std::move(target)), files(std::move(files)),
        pendingRemovals(std::move(removals)),
        instanceMods(std::move(instanceMods)), taskAdded(std::move(taskAdded)),
        finished(std::move(finished)) {
    for (const auto &removal : pendingRemovals)
      plannedRemovalNames.insert(removal.fileName);
    timer.setInterval(300);
    connect(&timer, &QTimer::timeout, this, [this] {
      if (task)
        this->downloads.refreshTask(task);
      inspect();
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
  };

  void install(const QString &downloaded = {}) {
    const auto planned = files.at(cursor);
    const bool allowSameNameReplace =
        plannedRemovalNames.contains(planned.file.fileName);
    const auto removalNamesSnapshot = plannedRemovalNames;

    (void)QtConcurrent::run(
        [library = library, target = target, planned, downloaded,
         instanceMods = instanceMods, lease = staging, allowSameNameReplace,
         removalNamesSnapshot] -> StepResult {
          const QFileInfo gameDir(
              QFileInfo(target.absolutePath()).absolutePath());
          if (!gameDir.isDir() || gameDir.isSymLink() || gameDir.isJunction())
            return {StepResult::Action::Failed, tr("实例目录已移除或不可用。"),
                    {}, {}, false};

          std::optional<ModMetadata> downloadedMeta;
          QList<ModRemoval> extraRemovals;
          bool sameNameReplace = allowSameNameReplace;

          // 对下载到暂存目录的新文件在入库前做真实 modId 确认。
          if (!downloaded.isEmpty()) {
            if (const auto parsed = readModMetadata(downloaded))
              downloadedMeta = *parsed;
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
                      sameNameReplace = true;
                    extraRemovals.append(
                        {rec.fileName, rec.libraryEntry, rec.version,
                         rec.modIds,
                         tr("主模组升级替换（%1 → %2）")
                             .arg(existingVer, planned.version)});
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
                      sameNameReplace = true;
                    extraRemovals.append(
                        {rec.fileName, rec.libraryEntry, rec.version,
                         rec.modIds,
                         tr("前置依赖升级替换（%1 → %2）")
                             .arg(existingVer, planned.version)});
                  }
                }
              }
            }
          }

          // 若目标路径已有同名旧文件在删除列表中，先移入临时备份；失败或需下载时还原。
          const QString targetPath =
              target.absoluteFilePath(planned.file.fileName);
          QTemporaryDir backupDir;
          QString backupPath;
          if (sameNameReplace && QFileInfo::exists(targetPath)) {
            if (!backupDir.isValid())
              return {StepResult::Action::Failed,
                      tr("无法创建旧模组备份目录。"), {}, {}, false};
            backupPath = backupDir.filePath(planned.file.fileName);
            if (!QFile::rename(targetPath, backupPath))
              return {StepResult::Action::Failed,
                      tr("无法替换现有模组文件：%1").arg(targetPath), {}, {},
                      false};
          }

          auto restoreBackup = [&] {
            if (!backupPath.isEmpty() && QFileInfo::exists(backupPath) &&
                !QFileInfo::exists(targetPath)) {
              QFile::rename(backupPath, targetPath);
            }
          };

          const auto result = library.install(planned.ref, planned.file, target,
                                              downloaded, true);
          if (!result) {
            restoreBackup();
            return {StepResult::Action::Failed, result.error(), {}, {}, false};
          }
          if (result->status == ModLibrary::Status::NeedsDownload) {
            restoreBackup();
            return {StepResult::Action::NeedsDownload, {}, {}, {}, false};
          }

          // 安装成功，若原文件来自本地缓存且未解析元数据，补读一次元数据写入实例索引。
          if (instanceMods.isInitialized()) {
            if (!downloadedMeta && QFileInfo::exists(targetPath)) {
              if (const auto parsed = readModMetadata(targetPath))
                downloadedMeta = *parsed;
            }
            instanceMods.upsert(buildRecord(planned, targetPath,
                                            result->entryName, downloadedMeta));
          }

          return {StepResult::Action::Installed,
                  {},
                  {},
                  std::move(extraRemovals),
                  !backupPath.isEmpty()};
        })
        .then(this, [this, fileName = planned.file.fileName](StepResult step) {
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
          installedFileNames.insert(fileName);
          if (step.replacedSameName) {
            ++outcome.removedCount;
            outcome.removedFiles.append(fileName);
          }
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
                             installedNames,
                             instanceMods = instanceMods] -> QStringList {
      QStringList removed;
      for (const auto &removal : removals) {
        if (removal.fileName.isEmpty() ||
            installedNames.contains(removal.fileName))
          continue;
        bool didRemove = false;
        if (!removal.libraryEntry.isEmpty()) {
          if (library.uninstall(removal.libraryEntry, target))
            didRemove = true;
        }
        const QString path = target.absoluteFilePath(removal.fileName);
        if (!didRemove && QFileInfo::exists(path))
          didRemove = QFile::remove(path);
        if (didRemove) {
          removed.append(removal.fileName);
          if (instanceMods.isInitialized())
            instanceMods.removeByFileName(removal.fileName);
        }
      }
      return removed;
    }).then(this, [this](QStringList removed) {
      outcome.removedCount += removed.size();
      outcome.removedFiles.append(removed);
      end({});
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
    task = downloads.download(urls, staging->path(),
                              QStringLiteral("payload.jar"));
    if (!task) {
      end(tr("下载管理器未创建任务。"));
      return;
    }
    taskAdded(task);
    timer.start();
    inspect();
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
    finished(std::move(outcome));
    deleteLater();
  }

  DownloadManager &downloads;
  ModLibrary library;
  QDir target;
  QList<PlannedMod> files;
  QList<ModRemoval> pendingRemovals;
  QSet<QString> plannedRemovalNames;
  QSet<QString> installedFileNames;
  InstanceModIndex instanceMods;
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
  installMods(
      downloads, std::move(library), std::move(target), std::move(files), {},
      {}, std::move(taskAdded),
      [finished = std::move(finished)](ModInstallOutcome outcome) {
        finished(outcome.installedCount, outcome.error);
      });
}

void installMods(DownloadManager &downloads, ModLibrary library, QDir target,
                 QList<PlannedMod> files, QList<ModRemoval> removals,
                 InstanceModIndex instanceMods,
                 std::function<void(DownloadTaskPtr)> taskAdded,
                 std::function<void(ModInstallOutcome)> finished) {
  auto *operation = new Operation(
      downloads, std::move(library), std::move(target), std::move(files),
      std::move(removals), std::move(instanceMods), std::move(taskAdded),
      std::move(finished));
  operation->start();
}
