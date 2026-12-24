#pragma once

#include "Download/DownloadManager.hpp"
#include "ModLibrary/InstanceMods.hpp"
#include "ModLibrary/ModLibrary.hpp"
#include "ModSource/ModResolver.hpp"
#include <functional>

struct ModInstallOutcome {
  qsizetype installedCount = 0;
  qsizetype enabledCount = 0;
  qsizetype skippedCount = 0;
  qsizetype removedCount = 0;
  QStringList skippedNotes;
  QStringList removedFiles;
  QString error;
};

void installMods(DownloadManager &downloads, ModLibrary library, QDir target,
                 QList<PlannedMod> files,
                 std::function<void(DownloadTaskPtr)> taskAdded,
                 std::function<void(qsizetype, const QString &)> finished);

void installMods(DownloadManager &downloads, ModLibrary library, QDir target,
                 QList<PlannedMod> files, QList<ModRemoval> removals,
                 InstanceModIndex instanceMods,
                 std::function<void(DownloadTaskPtr)> taskAdded,
                 std::function<void(ModInstallOutcome)> finished,
                 InstanceModLock::Ptr reservation = {});
