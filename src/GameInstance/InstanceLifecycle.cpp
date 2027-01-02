#include "InstanceLifecycle_p.hpp"
#include "VersionData_p.hpp"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QUuid>
#include <algorithm>

namespace zml::lifecycle {
using namespace detail;

namespace {
enum class Origin { Copy, Prism, Archive, Snapshot, WorldDirectory, WorldArchive };

QString snapshot(const Location &loc, Tree tree, const QString &label,
                 SnapshotSource source = SnapshotSource::Manual) {
  if (tree.world.isEmpty()) {
    if (!tree.localSnapshot())
      tree = capture(loc, {}, false, fullKind);
    return saveSnapshot(loc, tree, label, source);
  }
  const auto history = loc.history();
  require(history.mkpath("."), QCoreApplication::translate("GameInstance", "无法创建快照目录。"));
  QTemporaryDir stage(history.filePath(".snapshot-XXXXXX"));
  require(stage.isValid() && QDir(stage.path()).mkdir("game"), QCoreApplication::translate("GameInstance", "无法暂存快照。"));
  tree.kind = "snapshot";
  tree.label = label.trimmed().left(128);
  tree.created = QDateTime::currentDateTimeUtc();
  copyFiles(loc.root, tree, tree.files.keys(), QDir(stage.filePath("game")));
  const auto metadata = QJsonDocument(manifest(tree)).toJson(QJsonDocument::Compact);
  require(metadata.size() <= maxManifest, QCoreApplication::translate("GameInstance", "快照清单超过大小上限。"));
  writeNew(stage.filePath(manifestName), metadata);
  require(capture(locate(loc.game), tree.world).matches(tree),
          QCoreApplication::translate("GameInstance", "生成快照时实例内容发生变化，请关闭游戏后重试。"));
  const auto id = tree.created.toString("yyyyMMdd-HHmmss-zzz-") + QUuid::createUuid().toString(QUuid::Id128);
  const auto destination = history.filePath(id);
  moveDirectory(stage.path(), destination);
  stage.setAutoRemove(false);
  return destination;
}

void removeLocalMetadata(Tree &tree) {
  tree.files.removeIf([&](auto item) {
    if (!localMetadata(item.key()))
      return false;
    tree.bytes -= item->size;
    return true;
  });
}

QByteArray configBytes(const Tree &source, const Tree &before, const Location &loc) {
  QJsonObject config;
  const auto original = loc.version ? before.runtimeHash : before.configHash;
  if (!original.isEmpty()) {
    const auto bytes = readSmall(loc.game.filePath(configName));
    require(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256) == original,
            QCoreApplication::translate("GameInstance", "实例配置已改变，请重新预览。"));
    config = parseObject(bytes);
  }
  if (!loc.version) {
    for (const auto &key : before.versions.keys())
      config.remove(key);
    config.remove("isolateGameDirectory");
    config.remove("managed");
    for (auto it = source.versions.begin(); it != source.versions.end(); ++it)
      config.insert(it.key(), it.value());
  }
  if (source.localSnapshot())
    for (const auto *key : {"selectedJvm", "useGraalVM", "useSandbox", "usePrimeRun"})
      config.insert(key, source.runtime.value(key));
  return QJsonDocument(config).toJson();
}

bool transferFile(const QDir &from, const QDir &to, const QString &name, QStringList *created = nullptr) {
  // 发布和撤销都复核父目录。此处的任何失败必须回到统一的撤销流程。
  if (!run([&] {
        checkParents(from, name);
        checkParents(to, name);
      }))
    return false;
  const QFileInfo source(from.filePath(name)), dest(to.filePath(name));
  if (created) {
    auto path = name.indexOf('/');
    while (path >= 0) {
      const auto directory = name.first(path);
      if (!occupied(QFileInfo(to.filePath(directory)))) {
        if (!to.mkdir(directory))
          return false;
        created->append(directory);
      }
      path = name.indexOf('/', path + 1);
    }
  } else if (!QDir().mkpath(dest.absolutePath())) {
    return false;
  }
  return moveFileNoReplace(source.filesystemFilePath(), dest.filesystemFilePath()).has_value();
}

// 仅移动预览列出的文件。未纳入恢复范围的目录及本地账号设置保持原位。
// 失败先撤回新文件，再放回旧文件，回退受阻时保留整个暂存目录。
void replaceFiles(QTemporaryDir &stage, const QDir &target, const QStringList &replaced,
                  const QStringList &installed, const QString &backup, const Tree &before) {
  const QDir previous(stage.filePath("previous"));
  const QDir next(stage.filePath("next"));
  require(previous.mkpath("."), QCoreApplication::translate("GameInstance", "无法创建用来临时保存原文件的目录。"));
  qsizetype saved = 0, applied = 0;
  QStringList created;
  QString failure;
  for (const auto &name : replaced) {
    if (!transferFile(target, previous, name)) {
      failure = name;
      break;
    }
    ++saved;
    // 整树复核可能耗时较长。移到私有暂存目录后再核对实际被替换的文件。
    const auto file = before.files.constFind(name);
    const auto expected =
        file != before.files.cend() ? file->sha256
        : name == jvmName ? before.jvmHash.toHex()
                          : (before.runtimeHash.isEmpty() ? before.configHash : before.runtimeHash).toHex();
    if (run([&] { return digest(previous.filePath(name)); }) != expected) {
      failure = QCoreApplication::translate("GameInstance", "%1（内容已变化）").arg(name);
      break;
    }
  }
  if (failure.isEmpty()) {
    for (const auto &name : installed) {
      if (!transferFile(next, target, name, &created)) {
        failure = name;
        break;
      }
      ++applied;
    }
  }
  if (failure.isEmpty()) {
    for (const auto &name : replaced) {
      auto parent = QFileInfo(target.filePath(name)).dir();
      while (parent.absolutePath() != target.absolutePath() && target.rmdir(parent.absolutePath()))
        parent = QFileInfo(parent.absolutePath()).dir();
    }
    return;
  }
  bool ok = true;
  while (applied)
    ok &= transferFile(target, next, installed.at(--applied));
  while (saved)
    ok &= transferFile(previous, target, replaced.at(--saved));
  for (auto it = created.crbegin(); it != created.crend(); ++it)
    ok &= run([&] { checkParents(target, *it); }).has_value() && !link(QFileInfo(target.filePath(*it))) &&
          target.rmdir(*it);
  const bool configuration = before.kind == versionKind;
  if (!ok) {
    stage.setAutoRemove(false);
    const auto message = configuration
        ? QCoreApplication::translate("GameInstance", "写入失败，部分原文件未能放回。请保留临时目录 %1 和回滚前的配置修订版：%2")
        : QCoreApplication::translate("GameInstance", "写入失败，部分原文件未能放回。请保留临时目录 %1 和恢复前的快照：%2");
    throw Failure{message.arg(stage.path(), backup)};
  }
  const auto message = configuration
      ? QCoreApplication::translate("GameInstance", "写入 %1 失败，已放回原文件。回滚前的配置修订版：%2")
      : QCoreApplication::translate("GameInstance", "写入 %1 失败，已放回原文件。恢复前的快照：%2");
  throw Failure{message.arg(failure, backup)};
}

bool worldExists(const Location &target, const QString &name) {
  require(safeName(name) && !name.startsWith('.'), QCoreApplication::translate("GameInstance", "存档名称无效。"));
  checkDirectory(target.saves(), true);
  const auto exists = occupied(QFileInfo(target.saves().filePath(name)));
  verifyWorldName(target, name, exists);
  return exists;
}
} // namespace

struct PreparedChange {
  Location target;
  QString world;
  QString description;
  Origin origin;
  QString path;
  QByteArray archiveHash;
  std::shared_ptr<QTemporaryDir> workspace;
  Tree source, before;
  std::shared_ptr<QTemporaryDir> conversion;
  Tree originalPrism, runtime;
  QMap<QString, QByteArray> dependencies;
  QStringList added, changed, removed;
  bool create = false;

  QDir destination() const { return world.isEmpty() ? target.game : QDir(target.saves().filePath(world)); }

  void unpack(bool isWorld) {
    origin = isWorld ? Origin::WorldArchive : Origin::Archive;
    archiveHash = digest(path);
    workspace = std::make_shared<QTemporaryDir>(target.root.filePath(".zml-preview-XXXXXX"));
    require(workspace->isValid(), QCoreApplication::translate("GameInstance", "无法创建预览暂存目录。"));
    source = readZip(path, QDir(workspace->path()), isWorld);
    excludePrivateText(source);
    description = isWorld                   ? QCoreApplication::translate("GameInstance", "世界 ZIP")
                  : source.kind == "prism"  ? QStringLiteral("Prism / MultiMC ZIP")
                  : source.kind == "backup" ? QCoreApplication::translate("GameInstance", "ZML 备份")
                                            : QCoreApplication::translate("GameInstance", "ZML 便携包");
  }

  void verifySource() const {
    for (auto it = dependencies.cbegin(); it != dependencies.cend(); ++it) {
      checkParents(target.root, it.key());
      require(digest(target.root.filePath(it.key())) == it.value(),
              QCoreApplication::translate("GameInstance", "本地版本或依赖已更改，请重新预览。"));
    }
    if (workspace) {
      require(digest(path) == archiveHash, QCoreApplication::translate("GameInstance", "ZIP 已更改，请重新预览。"));
      return;
    }
    Tree current;
    switch (origin) {
    case Origin::Copy:
      current = capture(locate(QDir(path)));
      break;
    case Origin::Prism:
      current = readPrism(QDir(path), originalPrism.caseSensitiveConfig);
      break;
    case Origin::WorldDirectory:
      current = scanWorld(QDir(path));
      break;
    case Origin::Snapshot:
      current = readSnapshot(target, path);
      break;
    default:
      throw Failure{QCoreApplication::translate("GameInstance", "缺少预览来源。")};
    }
    require(current.matches(conversion ? originalPrism : source), QCoreApplication::translate("GameInstance", "来源内容已变化，请重新预览。"));
  }

  void verifyTarget() const {
    if (world.isEmpty() && create) {
      (void)newLocation(target.root, target.name());
      return;
    }
    const auto loc = locate(target.game);
    if (!world.isEmpty())
      require(worldExists(loc, world) != create, QCoreApplication::translate("GameInstance", "存档目录状态已变化，请重新预览。"));
    if (!create) {
      require(capture(loc, world, false, source.kind).matches(before),
              QCoreApplication::translate("GameInstance", "目标已在预览后更改，请重新预览。"));
      for (const auto &name : added) {
        checkParents(destination(), name);
        require(!occupied(QFileInfo(destination().filePath(name))), QCoreApplication::translate("GameInstance", "目标已存在：%1").arg(name));
      }
    }
  }

  RestorePreview prepare() && {
    if (!create) {
      before = capture(target, world, false, source.kind);
      if (world.isEmpty() && target.version)
        require(before.versions == source.versions,
                QCoreApplication::translate("GameInstance", "版本绑定实例无法更换 Minecraft 版本或加载器，请改为导入新实例。"));
    }
    for (auto it = source.files.cbegin(); it != source.files.cend(); ++it) {
      const auto old = before.files.constFind(it.key());
      if (old == before.files.cend()) {
        if (!create) {
          require(!before.protectedPaths.contains(it.key()),
                  QCoreApplication::translate("GameInstance", "目标配置可能含有凭据，为防止覆盖已停止恢复：%1").arg(it.key()));
          checkParents(destination(), it.key());
          require(!occupied(QFileInfo(destination().filePath(it.key()))),
                  QCoreApplication::translate("GameInstance", "文件与现有目录冲突：%1").arg(it.key()));
          auto prefix = it.key();
          while (!prefix.isEmpty()) {
            const auto alias =
                before.spellings.value(before.caseSensitiveConfig && prefix.startsWith("config/")
                    ? prefix.normalized(QString::NormalizationForm_C)
                    : prefix.normalized(QString::NormalizationForm_C).toCaseFolded());
            require(alias.isEmpty() || alias == prefix, QCoreApplication::translate("GameInstance", "文件名大小写冲突：%1").arg(prefix));
            if (!prefix.contains('/'))
              break;
            prefix = prefix.section('/', 0, -2);
          }
        }
        added.append(it.key());
      } else if (*old != *it) {
        changed.append(it.key());
      }
    }
    // 便携文件不接收本地来源索引，也不应因 ZIP 未携带这些文件就删掉现有索引。
    for (const auto &name : before.files.keys())
      if (!source.files.contains(name) && !source.protectedPaths.contains(name) &&
          !(origin == Origin::Archive && localMetadata(name)))
        removed.append(name);
    if (world.isEmpty()) {
      const bool javaChanged = source.localSnapshot() &&
                               (source.runtime.value("selectedJvm") != before.runtime.value("selectedJvm") ||
                                source.runtime.value("useSandbox") != before.runtime.value("useSandbox") ||
                                source.runtime.value("usePrimeRun") != before.runtime.value("usePrimeRun") ||
                                source.runtime.value("useGraalVM") != before.runtime.value("useGraalVM"));
      if ((!conversion || !target.version) && (source.versions != before.versions || javaChanged))
        (create || (target.version && before.runtimeHash.isEmpty()) ? added : changed).append(configName);
      if ((source.localSnapshot() || source.kind == "prism") &&
          source.runtime.value("jvmArguments") != before.runtime.value("jvmArguments")) {
        if (!source.runtime.contains("jvmArguments"))
          removed.append(jvmName);
        else
          (before.jvmHash.isEmpty() ? added : changed).append(jvmName);
      }
    }
    return RestorePreview(std::make_shared<const PreparedChange>(std::move(*this)));
  }
};

RestorePreview::RestorePreview(std::shared_ptr<const PreparedChange> data) : data(std::move(data)) {}
QString RestorePreview::instance() const { return data->target.name(); }
QString RestorePreview::world() const { return data->world; }
QString RestorePreview::format() const { return data->description; }
QJsonObject RestorePreview::versions() const { return data->source.versions; }
QStringList RestorePreview::added() const { return data->added; }
QStringList RestorePreview::changed() const { return data->changed; }
QStringList RestorePreview::removed() const { return data->removed; }
qint64 RestorePreview::bytes() const { return data->source.bytes; }
bool RestorePreview::createsVersion() const { return data->conversion && data->target.version; }
bool RestorePreview::createsTarget() const { return data->create; }
bool RestorePreview::configurationOnly() const { return data->source.kind == versionKind; }

Result<QList<Snapshot>> snapshots(const QDir &game) {
  return run([&] { return readHistory(locate(game)); });
}

Result<QString> createSnapshot(const QDir &game, const QString &label, Reservation reservation) {
  return run([&] {
    const auto lock = reserve(game, reservation);
    const auto location = locate(game);
    const auto publishing = publicationLock(location);
    return snapshot(location, capture(location, {}, false, fullKind), label);
  });
}

Result<QString> createWorldSnapshot(const QDir &game, const QString &world, const QString &label,
                                    Reservation reservation) {
  return run([&] {
    const auto lock = reserve(game, reservation);
    const auto location = locate(game);
    const auto publishing = publicationLock(location);
    verifyWorldName(location, world, true);
    return snapshot(location, capture(location, world), label);
  });
}

Result<void> writeArchive(const QDir &game, const QString &path, ArchiveKind kind, Reservation reservation) {
  return run([&] {
    const auto lock = reserve(game, reservation);
    auto tree = capture(locate(game), {}, kind != ArchiveKind::Backup);
    tree.kind = kind == ArchiveKind::Prism ? "prism" : kind == ArchiveKind::Export ? "export" : "backup";
    removeLocalMetadata(tree);
    writeZip(tree, path, game);
  });
}

Result<void> exportWorld(const QDir &game, const QString &world, const QString &path,
                         Reservation reservation) {
  return run([&] {
    const auto lock = reserve(game, reservation);
    const auto loc = locate(game);
    verifyWorldName(loc, world, true);
    writeZip(capture(loc, world), path, game);
  });
}

Result<RestorePreview> previewCopy(const QDir &game, const QString &newName, Reservation reservation) {
  return run([&] {
    const auto lock = reserve(game, reservation);
    const auto source = locate(game);
    PreparedChange plan;
    plan.target = newLocation(source.root, newName);
    plan.create = true;
    plan.origin = Origin::Copy;
    plan.path = game.absolutePath();
    plan.description = source.version ? QCoreApplication::translate("GameInstance", "复制版本绑定实例的游戏数据（不含自定义客户端）")
                                      : QCoreApplication::translate("GameInstance", "复制独立实例");
    plan.source = capture(source);
    return std::move(plan).prepare();
  });
}

Result<RestorePreview> previewImport(const QDir &root, const QString &path, const QString &newName) {
  return run([&] {
    PreparedChange plan;
    plan.target = newLocation(root, newName);
    plan.create = true;
    plan.path = QFileInfo(path).absoluteFilePath();
    if (QFileInfo(path).isDir()) {
      plan.origin = Origin::Prism;
      plan.description = QStringLiteral("Prism Launcher / MultiMC");
      plan.source = readPrism(QDir(path), caseSensitiveDirectory(root));
    } else {
      plan.unpack(false);
    }
    if (plan.source.runtime.contains("jvmArguments"))
      plan.description += QCoreApplication::translate("GameInstance", "（含实例 JVM 参数，可能执行代码，请仅导入可信来源）");
    if (plan.source.kind == "prism" && std::ranges::any_of(plan.source.files.keys(), prismComponentFile)) {

      plan.conversion = std::make_shared<QTemporaryDir>(root.filePath(".zml-prism-XXXXXX"));
      require(plan.conversion->isValid(), QCoreApplication::translate("GameInstance", "无法暂存 Prism 组件。"));
      plan.originalPrism = plan.source;
      convertPrism(plan.source, plan.runtime, plan.target, QDir(plan.conversion->path()), plan.dependencies);
      if (plan.runtime.files.isEmpty()) {
        plan.target = {plan.target.root, QDir(root.absoluteFilePath("versions/" + newName)), true};
        plan.description += QCoreApplication::translate("GameInstance", "（版本绑定实例，含自定义客户端）");
      } else {
        plan.description += QCoreApplication::translate("GameInstance", "（共享托管 MMC 版本）");
      }
    }
    return std::move(plan).prepare();
  });
}

Result<RestorePreview> previewRestore(const QDir &game, const QString &path, Reservation reservation) {
  return run([&] {
    const auto lock = reserve(game, reservation);
    PreparedChange plan;
    plan.target = locate(game);
    plan.path = QFileInfo(path).absoluteFilePath();
    if (QFileInfo(path).isDir()) {
      plan.origin = Origin::Snapshot;
      plan.source = readSnapshot(plan.target, plan.path);
      plan.description = plan.source.kind == versionKind ? QCoreApplication::translate("GameInstance", "配置修订版 · ") + plan.source.label
                                                         : QCoreApplication::translate("GameInstance", "实例快照");
      require(plan.source.world.isEmpty(), QCoreApplication::translate("GameInstance", "请在「实例与世界快照」中选中世界快照，再点击「预览恢复快照」。"));
    } else {
      plan.unpack(false);
      require(plan.source.kind == "backup" && plan.source.instance == plan.target.name(),
              QCoreApplication::translate("GameInstance", "只有同名实例的完整备份才能覆盖当前实例。要创建副本，请选择「导入整合包」。"));
    }
    return std::move(plan).prepare();
  });
}

Result<RestorePreview> previewWorldRestore(const QDir &game, const QString &world, const QString &path,
                                           Reservation reservation) {
  return run([&] {
    const auto lock = reserve(game, reservation);
    PreparedChange plan;
    plan.target = locate(game);
    plan.world = world;
    plan.create = !worldExists(plan.target, world);
    const QFileInfo info(path);
    plan.path = info.absoluteFilePath();
    if (!info.isDir()) {
      plan.unpack(true);
    } else if (occupied(QFileInfo(QDir(path).filePath(manifestName)))) {
      plan.origin = Origin::Snapshot;
      plan.description = QCoreApplication::translate("GameInstance", "世界快照");
      plan.source = readSnapshot(plan.target, plan.path);
      require(!plan.source.world.isEmpty(), QCoreApplication::translate("GameInstance", "不能把实例快照作为世界恢复。"));
    } else {
      plan.origin = Origin::WorldDirectory;
      plan.description = QCoreApplication::translate("GameInstance", "世界文件夹");
      plan.source = scanWorld(QDir(path));
    }
    // 世界文件夹里即使有 mods/ 或 resourcepacks/ 也不参与共享资源库去重。
    plan.source.world = world;
    return std::move(plan).prepare();
  });
}

Result<QString> restore(const RestorePreview &preview, Reservation reservation) {
  return run([&] {
    require(bool(preview.data), QCoreApplication::translate("GameInstance", "恢复预览已失效。"));
    const auto &plan = *preview.data;
    const auto &target = plan.target;
    Reservation source;
    if (plan.origin == Origin::Copy)
      source = reserve(QDir(plan.path), std::exchange(reservation, {}));
    const auto lock = reserve(target.game, reservation);
    const auto publishing = publicationLock(target, plan.world.isEmpty() && plan.create);
    plan.verifyTarget();
    plan.verifySource();
    const auto install = plan.added + plan.changed;
    const auto replace = plan.removed + plan.changed;
    if (!plan.create && install.isEmpty() && replace.isEmpty())
      return QString{};
    QTemporaryDir stage(target.root.filePath(".zml-restore-XXXXXX"));
    const QDir next(stage.filePath("next"));
    require(stage.isValid() && next.mkpath("."), QCoreApplication::translate("GameInstance", "无法创建恢复暂存目录。"));
    auto payload = install;
    if (plan.world.isEmpty() && payload.removeAll(configName))
      writeNew(next.filePath(configName), configBytes(plan.source, plan.before, target));
    if ((plan.source.localSnapshot() || plan.source.kind == "prism") && payload.removeAll(jvmName))
      writeNew(next.filePath(jvmName), QJsonDocument(plan.source.runtime["jvmArguments"].toArray()).toJson());
    copyFiles(target.root, plan.source, payload, next,
              plan.workspace || plan.origin == Origin::Prism || plan.source.localSnapshot());
    if (plan.create) {
      plan.verifySource();
      plan.verifyTarget();
      const auto destination = plan.destination();
      require(QDir().mkpath(QFileInfo(destination.absolutePath()).absolutePath()),
              QCoreApplication::translate("GameInstance", "无法创建目标父目录。"));
      // 共享版本与实例均在发布锁内以不覆盖方式移动。复用时逐项复核本次转换的结果。
      QString published;
      if (!plan.runtime.files.isEmpty()) {
        const auto &runtime = plan.runtime;
        const auto name = runtime.instance;
        const auto relative = "versions/" + name;
        const QDir version(target.root.filePath(relative));
        checkDirectory(QDir(target.root.filePath("versions")), true);
        if (occupied(QFileInfo(version.path()))) {
          checkDirectory(version);
          for (auto it = runtime.files.cbegin(); it != runtime.files.cend(); ++it) {
            checkParents(version, it.key());
            require(digest(version.filePath(it.key())) == it->sha256,
                    QCoreApplication::translate("GameInstance", "共享 MMC 版本已更改或损坏，拒绝复用。"));
          }
        } else {
          require(target.name().compare(name, Qt::CaseInsensitive) != 0, QCoreApplication::translate("GameInstance", "实例名称与托管版本冲突。"));
          (void)newLocation(target.root, name);
          const QDir staged(stage.filePath("runtime"));
          copyFiles(target.root, runtime, runtime.files.keys(), staged);
          require(QDir().mkpath(target.root.filePath("versions")), QCoreApplication::translate("GameInstance", "无法创建版本目录。"));
          moveDirectory(staged.path(), version.path());
          published = version.path();
        }
      }
      try {
        if (!plan.runtime.files.isEmpty()) {
          const QDir version(target.root.filePath("versions/" + plan.runtime.instance));
          require(VersionDetail::verifySharedMmc(version, plan.source.versions["mmcPatchHash"].toString()),
                  QCoreApplication::translate("GameInstance", "共享 MMC 版本校验失败，未发布实例。"));
        }
        moveDirectory(next.path(), destination.absolutePath());
      } catch (...) {
        if (!published.isEmpty()) moveDirectory(published, stage.filePath("runtime"));
        throw;
      }
      return QString{};
    }

    // 快照在首次移动现有文件之前完成，若准备期间发生变化则停止。
    const auto backup =
        snapshot(target, plan.before, QCoreApplication::translate("GameInstance", "恢复前自动快照"), SnapshotSource::BeforeRestore);
    const auto publish = [&] {
      plan.verifyTarget();
      replaceFiles(stage, plan.destination(), replace, install, backup, plan.before);
    };
    const auto touchesMods = [](const QString &path) {
      return path == "zml/mods.json" || path.startsWith("mods/") || path.startsWith("zml/disabled-mods/");
    };
    if (plan.world.isEmpty() &&
        (std::ranges::any_of(install, touchesMods) || std::ranges::any_of(replace, touchesMods))) {
      const auto status = InstanceModIndex::publishRestore(target.game, lock, plan.origin == Origin::Snapshot,
                                                           [&] { return run(publish); });
      if (!status)
        throw Failure{status.error()};
    } else {
      publish();
    }
    return backup;
  });
}

Result<QList<World>> worlds(const QDir &game, Reservation reservation) {
  return run([&] {
    const auto lock = reserve(game, reservation);
    const auto loc = locate(game);
    const auto folder = loc.saves();
    checkDirectory(folder, true);
    QList<World> result;
    for (const auto &entry : folder.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks)) {
      if (link(entry) || !safeName(entry.fileName()))
        continue;
      const QDir dir(entry.absoluteFilePath());
      const QFileInfo level(dir.filePath("level.dat"));
      if (!level.isFile() || link(level))
        continue;
      const auto tree = run([&] { return scanWorld(dir, false); });
      result.append(
          {entry.fileName(), level.lastModified(), tree ? tree->bytes : 0, tree ? QString{} : tree.error()});
    }
    std::ranges::sort(result, [](const World &a, const World &b) { return a.modified > b.modified; });
    return result;
  });
}

Result<QString> backupDisabledWorld(const QDir &game, const QString &world, bool enabled,
                                    const FileIdentity &levelId) {
  return run([&] {
    const auto lock = reserve(game, {});
    const auto loc = locate(game);
    const auto publishing = publicationLock(loc);
    const QDir disabled(loc.game.filePath("zml/disabled-resources/saves"));
    const QDir archives(loc.game.filePath("zml/map-archives"));
    const auto source = QDir((enabled ? loc.saves() : disabled).filePath(world));
    const auto scanSource = [&] {
      require(safeName(world), QCoreApplication::translate("GameInstance", "存档文件夹名称无效。"));
      checkParents(loc.game, "zml/disabled-resources/saves/" + world);
      checkDirectory(loc.saves(), !enabled);
      checkDirectory(source);
      require(regularFileIdentity(QFileInfo(source, "level.dat").filesystemFilePath()) == levelId,
              QCoreApplication::translate("GameInstance", "存档已变化，请刷新后重试。"));
      auto tree = scanWorld(source);
      require(!tree.excluded, QCoreApplication::translate("GameInstance", "存档含无法纳入备份的文件，未创建副本。"));
      return tree;
    };
    const auto original = scanSource();
    const auto stamp = QDateTime::currentDateTime().toString("_yyyy-MM-dd_HH-mm-ss");
    // 暂存目录放在地图列表之外，所有文件校验成功后才发布。
    QTemporaryDir stage(loc.game.filePath(".zml-world-XXXXXX"));
    require(stage.isValid(), QCoreApplication::translate("GameInstance", "无法创建存档暂存目录。"));
    copyFiles(loc.root, original, original.files.keys(), QDir(stage.path()));
    require(scanSource().matches(original),
            QCoreApplication::translate("GameInstance", "存档已变化，请刷新后重试。"));

    checkDirectory(archives, true);
    QSet<QString> taken;
    for (const auto &folder : {loc.saves(), disabled, archives})
      for (const auto &name : folder.entryList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot))
        taken.insert(name.normalized(QString::NormalizationForm_C).toCaseFolded());
    auto prefix = world.trimmed();
    while (prefix.startsWith('.')) prefix.removeFirst();
    QString name;
    for (int i = 1;; ++i) {
      const auto suffix = i == 1 ? stamp : stamp + "-" + QString::number(i);
      while (prefix.toUtf8().size() + suffix.size() > 255)
        prefix.chop(prefix.back().isLowSurrogate() ? 2 : 1);
      name = prefix + suffix;
      if (!taken.contains(name.normalized(QString::NormalizationForm_C).toCaseFolded())) break;
    }
    verifyWorldName(loc, name, false);
    require(disabled.mkpath("."), QCoreApplication::translate("GameInstance", "无法创建禁用存档目录。"));
    moveDirectory(stage.path(), disabled.filePath(name));
    stage.setAutoRemove(false);
    return name;
  });
}

Result<void> renameWorld(const QDir &game, const QString &world, const QString &newName,
                         Reservation reservation) {
  return run([&] {
    const auto lock = reserve(game, reservation);
    const auto loc = locate(game);
    const auto publishing = publicationLock(loc);
    verifyWorldName(loc, world, true);
    verifyWorldName(loc, newName, false);
    checkParents(loc.game, "zml/map-archives/" + world);
    const QDir archives(loc.game.filePath("zml/map-archives"));
    const QDir cache(archives.filePath(world));
    checkDirectory(cache, true);
    require(!occupied(QFileInfo(archives.filePath(newName))), QCoreApplication::translate("GameInstance", "目标已有同名地图安装包缓存。"));
    const bool moveCache = cache.exists();
    if (moveCache)
      moveDirectory(cache.absolutePath(), archives.filePath(newName));
    try {
      moveDirectory(loc.saves().filePath(world), loc.saves().filePath(newName));
    } catch (const Failure &) {
      if (moveCache)
        moveDirectory(archives.filePath(newName), cache.absolutePath());
      throw;
    }
  });
}

Result<QString> archiveWorld(const QDir &game, const QString &world, Reservation reservation) {
  return run([&] {
    const auto lock = reserve(game, reservation);
    const auto loc = locate(game);
    const auto publishing = publicationLock(loc);
    verifyWorldName(loc, world, true);
    const auto original = capture(loc, world);
    require(!original.excluded, QCoreApplication::translate("GameInstance", "存档内存在未纳入备份的私密文件，已停止移出。"));
    const auto cachePath = "zml/map-archives/" + world;
    checkParents(loc.game, cachePath);
    const QDir cache(loc.game.filePath(cachePath));
    checkDirectory(cache, true);
    if (cache.exists()) {
      const auto entries =
          cache.entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
      for (const auto &item : entries)
        require(!link(item) && item.isFile() && item.fileName().endsWith(".zip", Qt::CaseInsensitive) &&
                    regularFileIdentity(item.filesystemFilePath()).has_value(),
                QCoreApplication::translate("GameInstance", "地图安装包缓存包含未知内容，已停止移出。"));
    }
    const auto backup = snapshot(loc, original, QCoreApplication::translate("GameInstance", "移出存档前自动快照"));
    QTemporaryDir stage(loc.root.filePath(".zml-world-XXXXXX"));
    require(stage.isValid(), QCoreApplication::translate("GameInstance", "无法创建存档暂存目录。"));
    const auto from = loc.saves().filePath(world);
    const auto to = stage.filePath("world");
    moveDirectory(from, to);
    stage.setAutoRemove(false);
    try {
      const auto current = scanWorld(QDir(to));
      require(!current.excluded && original.matches(current), QCoreApplication::translate("GameInstance", "存档发生变化，已取消移出。"));
      // 原始安装包与可变世界分开保管，防止下次新建同名地图时误用旧来源。
      if (cache.exists())
        moveDirectory(cache.absolutePath(), QDir(backup).filePath("map-archive"));
    } catch (const Failure &) {
      try {
        moveDirectory(to, from);
      } catch (const Failure &) {
        throw Failure{QCoreApplication::translate("GameInstance", "移出时存档已变化。原始数据保留位置：%1").arg(to)};
      }
      stage.setAutoRemove(true);
      throw;
    }
    stage.setAutoRemove(true);
    return backup;
  });
}
} // namespace zml::lifecycle
