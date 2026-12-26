#include "ModSource/ModResolver.hpp"
#include "ModLibrary/ModMetadata.hpp"
#include <QCoreApplication>
#include <QFileInfo>
#include <algorithm>

namespace {
struct Requirement {
  ModRef ref;
  QStringList path;
  QString optionalKey;
};

struct Selected {
  ModRef ref;
  QString title;
  ModRelease release;
  QStringList path;
};

const ModFile *installFile(const ModRelease &release) {
  const ModFile *onlyJar = nullptr;
  int jars = 0;
  for (const auto &file : release.files) {
    if (!file.fileName.endsWith(".jar", Qt::CaseInsensitive))
      continue;
    if (file.primary)
      return &file;
    onlyJar = &file;
    ++jars;
  }
  return jars == 1 ? onlyJar : nullptr;
}

bool compatible(const ModRelease &release, const ModFilter &filter) {
  return release.minecraftVersions.contains(filter.minecraftVersion) &&
         release.loaders.contains(filter.loader);
}

int localRank(const ModFile &file, const QDir &target,
              const ModHashIndex &index) {
  int rank = 0;
  const auto disabled =
      instanceModDirectory(QFileInfo(target.path()).dir(), false);
  for (auto it = file.hashes.cbegin(); it != file.hashes.cend(); ++it) {
    const auto existing = index.find(it.value());
    if (existing.modFiles.contains(target.absoluteFilePath(file.fileName)))
      return 3;
    for (const auto &path : existing.disabledFiles)
      if (QFileInfo(path).absolutePath() == disabled.absolutePath())
        rank = 2;
    if (!rank && !existing.libraryFiles.isEmpty())
      rank = 1;
  }
  return rank;
}

bool hashesMatchFile(const ModFile &file, const ModHashIndex::Hashes &local) {
  if (file.hashes.isEmpty() || local.isEmpty())
    return false;
  bool checked = false;
  for (auto it = file.hashes.cbegin(); it != file.hashes.cend(); ++it) {
    const auto found = local.constFind(it.key().toLower());
    if (found == local.cend())
      continue;
    if (*found != it.value().toLower())
      return false;
    checked = true;
  }
  return checked;
}

bool recordMatchesRelease(const InstalledModRecord &record,
                          const ModRelease &release, const QDir &target,
                          const ModHashIndex &index) {
  if (!record.releaseId.isEmpty() && record.releaseId == release.releaseId)
    return true;
  const auto localHashes =
      index.hashes(target.absoluteFilePath(record.fileName));
  if (!localHashes.isEmpty()) {
    for (const auto &file : release.files) {
      if (hashesMatchFile(file, localHashes))
        return true;
    }
  }
  if (!record.version.isEmpty() && !release.version.isEmpty() &&
      record.version == release.version)
    return true;
  return false;
}

bool installed(const ModRelease &release, const QDir &target,
               const ModHashIndex &index, const QSet<QString> &removingFiles) {
  for (const auto &file : release.files)
    for (const auto &digest : file.hashes)
      for (const auto &path : index.find(digest).modFiles) {
        const QFileInfo info(path);
        if (path.endsWith(".jar", Qt::CaseInsensitive) &&
            info.absolutePath() == target.absolutePath() &&
            !removingFiles.contains(info.fileName()))
          return true;
      }
  return false;
}

QStringList detectCachedModIds(const ModFile &file, const QDir &target,
                               const ModHashIndex &index) {
  QStringList candidates;
  const QString direct = target.absoluteFilePath(file.fileName);
  // 同名本地文件可能是完全无关的模组，不能用它推断下载项的 ID 并安排卸载。
  if (hashesMatchFile(file, index.hashes(direct)))
    candidates.append(direct);
  for (auto it = file.hashes.cbegin(); it != file.hashes.cend(); ++it) {
    const auto locations = index.find(it.value());
    candidates.append(locations.modFiles);
    candidates.append(locations.disabledFiles);
    candidates.append(locations.libraryFiles);
  }
  candidates.removeDuplicates();
  for (const auto &path : candidates) {
    if (!hashesMatchFile(file, index.hashes(path)))
      continue;
    if (const auto meta = readModMetadata(path))
      return meta->modIds;
  }
  return {};
}

bool loaderMismatch(const QString &recordLoader, const QString &filterLoader) {
  if (recordLoader.isEmpty() || filterLoader.isEmpty())
    return false;
  const QString rec = recordLoader.toLower();
  const QString want = filterLoader.toLower();
  if (rec == want)
    return false;
  if (rec == "legacy_forge" && want == "forge")
    return false;
  return true;
}

QString displayVersion(const InstalledModRecord &record) {
  return record.version.isEmpty() ? record.fileName : record.version;
}
} // namespace

ModInstallPlan resolveMods(const ModRef &root, const ModFilter &filter,
                           const QDir &target, const ModHashIndex &index,
                           const QSet<QString> &selectedOptional,
                           const ModInfoLookup &lookup,
                           const InstanceModIndex &installedMods,
                           const QHash<QString, QString> &selectedVersions) {
  ModInstallPlan plan;
  QHash<QString, Selected> selected;
  QSet<QString> attempted;
  QList<Requirement> excluded;
  QList<Requirement> layer{{root, {root.projectId}}};

  const QList<InstalledModRecord> localRecords = installedMods.records();
  const auto disabled = installedMods.records(ModScope::Disabled);
  const auto disabledDir =
      instanceModDirectory(QFileInfo(target.path()).dir(), false);
  QHash<QString, QList<InstalledModRecord>> recordsByModId;
  for (const auto &rec : localRecords) {
    for (const auto &id : rec.modIds) {
      const QString norm = normalizeModId(id);
      if (!norm.isEmpty())
        recordsByModId[norm].append(rec);
    }
  }

  using Reply = std::expected<ModInfo, ModSourceError>;
  QHash<QString, Reply> cache;
  const auto fetch = [&](const ModRef &ref, const ModFilter &criteria = {}) {
    const auto key = modProjectKey(ref) + ':' + ref.releaseId + ':' +
                     criteria.minecraftVersion + ':' + criteria.loader;
    if (const auto cached = cache.constFind(key); cached != cache.cend())
      return *cached;
    auto response = lookup({ref, criteria, {}});
    while (response && !response->nextCursor.isEmpty()) {
      auto page = lookup({ref, criteria, response->nextCursor});
      if (!page) {
        response = std::unexpected(page.error());
        break;
      }
      response->releases.append(page->releases);
      if (page->nextCursor == response->nextCursor) {
        response = std::unexpected(ModSourceError{
            ModSourceError::Code::InvalidData, QCoreApplication::translate("ModSource", "版本分页游标未推进。")});
        break;
      }
      response->nextCursor = page->nextCursor;
    }
    cache.insert(key, response);
    return response;
  };

  const auto canonicalize = [&](Requirement &item) {
    if (!item.ref.projectId.isEmpty())
      return true;
    auto result = fetch(item.ref);
    if (!result) {
      plan.unresolved.append(item.path.join(" → ") + " · " +
                             result.error().message);
      return false;
    }
    item.ref.projectId = result->project.ref.projectId;
    return true;
  };

  QString rootKey;
  if (!root.projectId.isEmpty())
    rootKey = modProjectKey(root);

  QSet<QString> removalFileNames;
  const auto addRemoval = [&](const InstalledModRecord &rec,
                              const QString &reason) {
    if (rec.fileName.isEmpty() || removalFileNames.contains(rec.fileName))
      return;
    removalFileNames.insert(rec.fileName);
    plan.removals.append(
        {rec.fileName, rec.libraryEntry, rec.version, rec.modIds, reason, rec});
  };

  while (!layer.isEmpty()) {
    QHash<QString, QList<Requirement>> groups;
    QStringList keys;
    for (auto &item : layer) {
      if (!canonicalize(item))
        continue;
      const auto key = modProjectKey(item.ref);
      if (rootKey.isEmpty())
        rootKey = key;
      if (!groups.contains(key))
        keys.append(key);
      groups[key].append(std::move(item));
    }
    layer.clear();

    for (const auto &key : keys) {
      const auto &requests = groups[key];
      const bool isRootNode = (key == rootKey);
      const auto report = [&](const QString &message) {
        for (const auto &item : requests)
          plan.unresolved.append(item.path.join(" → ") + " · " + message);
      };
      QSet<QString> pinned;
      auto &options = plan.options[key];
      for (const auto &item : requests) {
        if (item.optionalKey.isEmpty())
          options.required = true;
        else
          options.optionalKeys.insert(item.optionalKey);
        if (!item.ref.releaseId.isEmpty())
          pinned.insert(item.ref.releaseId);
      }
      const auto requestedVersion = selectedVersions.value(key);
      if (!requestedVersion.isEmpty() && !pinned.isEmpty() &&
          !pinned.contains(requestedVersion)) {
        report(QCoreApplication::translate("ModSource", "所选版本与依赖指定的固定版本冲突。"));
        continue;
      }
      if (const auto prior = selected.constFind(key);
          prior != selected.cend()) {
        if (!pinned.isEmpty() &&
            (pinned.size() != 1 || !pinned.contains(prior->ref.releaseId))) {
          report(QCoreApplication::translate("ModSource", "固定版本与已选版本冲突，已选路径为 ") +
                 prior->path.join(" → ") + " / " + prior->ref.releaseId);
        } else if (!pinned.isEmpty()) {
          // 更深一层的依赖也可能固定先前已解析的项目。
          options.versions.clear();
        }
        continue;
      }
      if (attempted.contains(key))
        continue;
      attempted.insert(key);
      if (pinned.size() > 1) {
        report(QCoreApplication::translate("ModSource", "依赖要求不同的固定版本。"));
        continue;
      }

      const bool isPinned = !pinned.isEmpty() || !requestedVersion.isEmpty();
      auto ref = requests.first().ref;
      ref.releaseId = pinned.isEmpty() ? QString{} : *pinned.cbegin();
      auto response = fetch(ref, pinned.isEmpty() ? filter : ModFilter{});
      if (!response) {
        report(response.error().message);
        continue;
      }

      const ModRelease *best = nullptr;
      options.project = response->project;
      int bestRank = -1;
      QList<const ModRelease *> compatibleReleases;
      for (const auto &candidate : response->releases) {
        const auto *file = installFile(candidate);
        if ((!ref.releaseId.isEmpty() &&
             candidate.releaseId != ref.releaseId) ||
            !file || file->urls.isEmpty() || file->hashes.isEmpty() ||
            !compatible(candidate, filter))
          continue;
        compatibleReleases.append(&candidate);
        if (pinned.isEmpty() && !candidate.releaseId.isEmpty())
          options.versions.append({candidate.releaseId, candidate.version});
        if (!requestedVersion.isEmpty() &&
            candidate.releaseId != requestedVersion)
          continue;
        const auto rank = localRank(*file, target, index);
        if (!best || rank > bestRank ||
            (rank == bestRank && candidate.publishedAt > best->publishedAt)) {
          best = &candidate;
          bestRank = rank;
        }
      }
      if (!best) {
        report(QCoreApplication::translate("ModSource", "找不到兼容且有下载地址和哈希的 JAR。"));
        continue;
      }

      ref.releaseId = best->releaseId;
      if (response->project.kind == ResourceKind::Mod &&
          response->project.ref.sourceId == ref.sourceId &&
          response->project.ref.projectId == ref.projectId &&
          installedMods.isFor(QFileInfo(target.path()).dir()))
        installedMods.rememberRelease(ref, *best);
      const auto title = response->project.name;
      const auto *bestFile = installFile(*best);
      selected.insert(key, {ref, title, *best, requests.first().path});

      // 基于本地缓存、项目记录与已有发布版本识别该节点的 modId 及本地已有记录。
      QStringList candidateModIds = detectCachedModIds(*bestFile, target, index);
      QList<InstalledModRecord> matchedExisting;
      QSet<QString> matchedFiles;
      const auto appendMatched = [&](const InstalledModRecord &rec) {
        if (matchedFiles.contains(rec.fileName))
          return;
        matchedFiles.insert(rec.fileName);
        matchedExisting.append(rec);
        for (const auto &id : rec.modIds) {
          if (!candidateModIds.contains(id))
            candidateModIds.append(id);
        }
      };

      for (const auto &id : QStringList(candidateModIds)) {
        for (const auto &rec : recordsByModId.value(id))
          appendMatched(rec);
      }
      for (const auto &rec : localRecords) {
        if (rec.sourceId == ref.sourceId && rec.projectId == ref.projectId)
          appendMatched(rec);
      }

      // 若本实例有本地 JAR，借助本项目发布版本列表补充识别手动放入的同项目旧版。
      std::optional<Reply> allReleasesReply;
      const auto ensureAllReleases = [&]() -> const Reply & {
        if (!allReleasesReply) {
          ModRef projectOnly = ref;
          projectOnly.releaseId.clear();
          allReleasesReply = fetch(projectOnly);
        }
        return *allReleasesReply;
      };

      if (!localRecords.isEmpty()) {
        for (const auto &rec : localRecords) {
          if (matchedFiles.contains(rec.fileName))
            continue;
          const auto localHashes =
              index.hashes(target.absoluteFilePath(rec.fileName));
          if (localHashes.isEmpty())
            continue;
          bool foundInResponse = false;
          for (const auto &release : response->releases) {
            for (const auto &f : release.files) {
              if (hashesMatchFile(f, localHashes)) {
                appendMatched(rec);
                foundInResponse = true;
                break;
              }
            }
            if (foundInResponse)
              break;
          }
        }
        if (matchedExisting.isEmpty()) {
          const auto &allReply = ensureAllReleases();
          if (allReply) {
            for (const auto &rec : localRecords) {
              const auto localHashes =
                  index.hashes(target.absoluteFilePath(rec.fileName));
              if (localHashes.isEmpty())
                continue;
              for (const auto &release : allReply->releases) {
                bool hit = false;
                for (const auto &f : release.files) {
                  if (hashesMatchFile(f, localHashes)) {
                    appendMatched(rec);
                    hit = true;
                    break;
                  }
                }
                if (hit)
                  break;
              }
            }
          }
        }
        // 补充命中记录的 modId 关联的其他本地文件（防止实例中存在多个同 modId 文件）。
        for (const auto &id : QStringList(candidateModIds)) {
          for (const auto &rec : recordsByModId.value(id))
            appendMatched(rec);
        }
      }

      PlannedMod planned{ref,
                         title,
                         *bestFile,
                         best->version,
                         isRootNode,
                         isPinned,
                         candidateModIds,
                         {},
                         {}};

      if (matchedExisting.isEmpty()) {
        plan.files.append(std::move(planned));
      } else {
        const auto &primaryExisting = matchedExisting.first();
        const QString existingVer = displayVersion(primaryExisting);
        const QString existingFile = primaryExisting.fileName;

        auto sameAsTarget = [&](const InstalledModRecord &rec) {
          return recordMatchesRelease(rec, *best, target, index);
        };

        if (isRootNode) {
          // 用户选择的主模组：先确认版本；版本相同则跳过，版本不同则加入下载并维护删除列表。
          const bool exactAlreadyInstalled =
              matchedExisting.size() == 1 && sameAsTarget(primaryExisting);
          if (exactAlreadyInstalled) {
            plan.skipped.append({ref, title, bestFile->fileName,
                                 candidateModIds, existingVer, existingFile,
                                 QCoreApplication::translate("ModSource", "实例中已有相同版本")});
          } else {
            planned.existingVersion = existingVer;
            planned.existingFileName = existingFile;
            plan.files.append(std::move(planned));
            for (const auto &rec : matchedExisting) {
              if (!sameAsTarget(rec)) {
                addRemoval(rec, QCoreApplication::translate("ModSource", "主模组升级替换（%1 → %2）")
                                    .arg(displayVersion(rec), best->version));
              }
            }
          }
        } else {
          // 前置依赖：能用就用（剔除并标注已有版本），现有版本不支持则维持进下载列表升级并维护删除列表。
          const auto existingUsable = [&](const InstalledModRecord &rec) {
            if (isPinned)
              return sameAsTarget(rec);
            if (loaderMismatch(rec.loader, filter.loader))
              return false;
            // 在当前兼容候选列表中命中，说明现有版本明确支持。
            for (const auto *cand : compatibleReleases) {
              if (recordMatchesRelease(rec, *cand, target, index))
                return true;
            }
            // 检查全量发布列表：若命中了兼容版本则可用；若命中了不兼容版本则不可用需升级。
            const auto &allReply = ensureAllReleases();
            if (allReply) {
              bool matchedAny = false;
              for (const auto &cand : allReply->releases) {
                if (!recordMatchesRelease(rec, cand, target, index))
                  continue;
                matchedAny = true;
                if (compatible(cand, filter))
                  return true;
              }
              if (matchedAny)
                return false;
            }
            // 未在平台版本列表中被判为不兼容的本地同 modId 模组：遵循能用就用。
            return true;
          };

          const InstalledModRecord *usableRecord = nullptr;
          for (const auto &rec : matchedExisting) {
            if (existingUsable(rec)) {
              usableRecord = &rec;
              break;
            }
          }

          if (usableRecord) {
            plan.skipped.append(
                {ref, title, bestFile->fileName, candidateModIds,
                 displayVersion(*usableRecord), usableRecord->fileName,
                 QCoreApplication::translate("ModSource", "前置依赖已有可用版本")});
          } else {
            planned.existingVersion = existingVer;
            planned.existingFileName = existingFile;
            plan.files.append(std::move(planned));
            for (const auto &rec : matchedExisting) {
              addRemoval(rec,
                         QCoreApplication::translate("ModSource", "前置依赖现有版本不兼容，升级替换（%1 → %2）")
                             .arg(displayVersion(rec), best->version));
            }
          }
        }
      }

      if (!best->dependencies) {
        report(QCoreApplication::translate("ModSource", "来源未提供依赖数据。"));
        continue;
      }
      for (const auto &dependency : *best->dependencies) {
        auto path = requests.first().path;
        if (!dependency.target) {
          if (dependency.kind == ModDependency::Kind::Required ||
              dependency.kind == ModDependency::Kind::Unknown)
            plan.unresolved.append(path.join(" → ") + QCoreApplication::translate("ModSource", " · 无法识别依赖 ") +
                                   dependency.fileName);
          continue;
        }

        auto dependencyRef = *dependency.target;
        const auto label = dependencyRef.projectId.isEmpty()
                               ? dependencyRef.releaseId
                               : dependencyRef.projectId;
        path.append(dependencyRef.releaseId.isEmpty() ||
                            label == dependencyRef.releaseId
                        ? label
                        : label + " / " + dependencyRef.releaseId);
        Requirement item{dependencyRef, path};
        switch (dependency.kind) {
        case ModDependency::Kind::Required:
          layer.append(std::move(item));
          break;
        case ModDependency::Kind::Incompatible:
          excluded.append(std::move(item));
          break;
        case ModDependency::Kind::Optional: {
          const auto id =
              modProjectKey(dependencyRef) + ':' + dependencyRef.releaseId;
          if (selectedOptional.contains(id)) {
            item.optionalKey = id;
            layer.append(std::move(item));
          } else
            plan.optionalProjects.insert(id, label);
          break;
        }
        case ModDependency::Kind::Embedded:
          break;
        case ModDependency::Kind::Unknown:
          plan.unresolved.append(path.join(" → ") + QCoreApplication::translate("ModSource", " · 未知依赖类型。"));
          break;
        }
      }
    }
  }

  // 同一前置可能同时被不同项目声明为必需和可选。已满足的可选项不重复展示。
  for (auto it = selected.cbegin(); it != selected.cend(); ++it) {
    plan.optionalProjects.remove(it.key() + ':');
    plan.optionalProjects.remove(it.key() + ':' + it->ref.releaseId);
  }

  for (auto &item : excluded) {
    if (!canonicalize(item))
      continue;
    const auto conflict = selected.constFind(modProjectKey(item.ref));
    if (conflict != selected.cend() &&
        (item.ref.releaseId.isEmpty() ||
         item.ref.releaseId == conflict->ref.releaseId)) {
      plan.unresolved.append(item.path.join(" → ") + QCoreApplication::translate("ModSource", " · 与已选模组不兼容。"));
      continue;
    }
    auto response = fetch(item.ref);
    if (!response)
      plan.unresolved.append(item.path.join(" → ") + QCoreApplication::translate("ModSource", " · 无法验证不兼容项，") +
                             response.error().message);
    else if (std::ranges::any_of(response->releases, [&](const auto &version) {
               return installed(version, target, index, removalFileNames);
             }))
      plan.unresolved.append(item.path.join(" → ") +
                             QCoreApplication::translate("ModSource", " · 与实例中已有模组不兼容。"));
  }

  QSet<QString> names;
  for (auto &file : plan.files) {
    for (const auto &rec : disabled) {
      if (hashesMatchFile(file.file,
                          index.hashes(disabledDir.filePath(rec.fileName)))) {
        file.enable = rec;
        file.disabledAlternative.clear();
        break;
      }
      if ((rec.sourceId == file.ref.sourceId &&
           rec.projectId == file.ref.projectId) ||
          rec.fileName == file.file.fileName ||
          std::ranges::any_of(rec.modIds, [&](const QString &id) {
            return file.modIds.contains(id);
          }))
        file.disabledAlternative = rec.fileName;
    }
    const auto nameOnDisk =
        file.enable ? file.enable->fileName : file.file.fileName;
    const QFileInfo destination(target.filePath(nameOnDisk));
    if (file.enable && (destination.exists() || destination.isSymLink() ||
                        destination.isJunction())) {
      plan.unresolved.append(QCoreApplication::translate("ModSource", "无法启用，目标已存在 · ") + nameOnDisk);
      continue;
    }
    if ((destination.exists() || destination.isSymLink() ||
         destination.isJunction()) &&
        !removalFileNames.contains(file.file.fileName)) {
      const auto hashes = index.hashes(destination.absoluteFilePath());
      bool matches = !file.file.hashes.isEmpty();
      for (auto it = file.file.hashes.cbegin(); it != file.file.hashes.cend();
           ++it)
        matches &= hashes.value(it.key()) == it.value();
      if (!matches)
        plan.unresolved.append(QCoreApplication::translate("ModSource", "目标文件已存在且内容不同 · ") +
                               file.file.fileName);
    }
    auto name = nameOnDisk;
#ifdef Q_OS_WIN
    name = name.toCaseFolded();
#endif
    if (names.contains(name))
      plan.unresolved.append(QCoreApplication::translate("ModSource", "多个模组使用了同一个目标文件名 · ") + nameOnDisk);
    names.insert(name);
  }
  std::ranges::reverse(plan.files);
  plan.unresolved.removeDuplicates();
  return plan;
}
