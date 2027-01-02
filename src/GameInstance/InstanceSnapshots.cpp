#include "InstanceLifecycle_p.hpp"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QRegularExpression>
#include <QUuid>
#include <limits>

namespace zml::lifecycle::detail {
namespace {
constexpr int checkpointInterval = 16;
const QStringList sections{"versions", "runtime", "files"};
const QStringList origins{"manual", "before-restore", "update", "sync"};

QByteArray encode(const QJsonObject &object) { return QJsonDocument(object).toJson(QJsonDocument::Compact); }

QString hashOf(QByteArrayView bytes) {
  return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

bool validHash(const QString &hash) {
  static const QRegularExpression pattern(QStringLiteral(R"(\A[0-9a-f]{64}\z)"));
  return hash.contains(pattern);
}

QJsonObject stateOf(const Tree &tree) {
  QJsonObject files;
  for (auto it = tree.files.cbegin(); it != tree.files.cend(); ++it) {
    QJsonObject ref{{"sha256", QString::fromLatin1(it->sha256)}, {"bytes", it->size}};
    if (!it->mod.isEmpty()) {
      ref.insert("mod", it->mod);
      if (it->modified >= 0)
        ref.insert("modified", it->modified);
    }
    files.insert(it.key(), ref);
  }
  return {{"versions", tree.versions}, {"runtime", tree.runtime}, {"files", files}};
}

ChangeArea areaOf(const QString &section, QJsonValue before, QJsonValue after) {
  if (section == "versions")
    return ChangeArea::Version;
  if (section == "runtime")
    return ChangeArea::Runtime;
  return before.toObject().contains("mod") || after.toObject().contains("mod") ? ChangeArea::Mod
                                                                               : ChangeArea::File;
}

// 持久化只写键和变化后的值，删除仅写键。比较界面另保留旧值。
ChangeCounts changesBetween(const QJsonObject &from, const QJsonObject &to, QJsonArray *patch = nullptr,
                            QList<SnapshotChange> *view = nullptr) {
  ChangeCounts counts;
  for (const auto &section : sections) {
    const auto left = from[section].toObject();
    const auto right = to[section].toObject();
    const auto append = [&](const QString &key, ChangeKind kind, const QJsonValue &a, const QJsonValue &b) {
      if (patch) {
        QJsonArray row{kind == ChangeKind::Added     ? "+"
                       : kind == ChangeKind::Removed ? "-"
                                                     : "~",
                       section, key};
        if (kind != ChangeKind::Removed)
          row.append(b);
        patch->append(row);
      }
      if (view)
        view->append({kind, areaOf(section, a, b), key, a, b});
    };
    for (auto it = right.begin(); it != right.end(); ++it) {
      const auto previous = left.value(it.key());
      if (previous.isUndefined()) {
        ++counts.added;
        append(it.key(), ChangeKind::Added, previous, it.value());
      } else if (previous != it.value()) {
        ++counts.modified;
        append(it.key(), ChangeKind::Modified, previous, it.value());
      }
    }
    for (auto it = left.begin(); it != left.end(); ++it) {
      if (!right.contains(it.key())) {
        ++counts.removed;
        append(it.key(), ChangeKind::Removed, it.value(), QJsonValue::Undefined);
      }
    }
  }
  return counts;
}

void applyPatch(QJsonObject &state, const QJsonArray &patch) {
  // 每个分区只分离一次。避免每改一个文件就复制整棵 JSON 文件树。
  QHash<QString, QJsonObject> data;
  for (const auto &section : sections)
    data.insert(section, state.take(section).toObject());
  QSet<QPair<QString, QString>> seen;
  for (const auto &record : patch) {
    const auto row = record.toArray();
    require(row.size() >= 3, QCoreApplication::translate("GameInstance", "配置修订版中的操作记录不完整。"));
    const auto action = row.at(0).toString(), section = row.at(1).toString(), key = row.at(2).toString();
    require((action == "+" || action == "-" || action == "~") && sections.contains(section) &&
                !key.isEmpty() && !seen.contains({section, key}) && row.size() == (action == "-" ? 3 : 4) &&
                data[section].contains(key) == (action != "+"),
            QCoreApplication::translate("GameInstance", "配置修订版中的增删改记录无效。"));
    seen.insert({section, key});
    if (action == "-")
      data[section].remove(key);
    else
      data[section].insert(key, row.at(3));
  }
  for (const auto &section : sections)
    state.insert(section, data.value(section));
}

// 完全独立的内容对象。既不与游戏文件建立硬链接，也不信任同名的旧对象。
QString objectPath(const Location &loc, const QString &hash) {
  require(validHash(hash), QCoreApplication::translate("GameInstance", "快照内容标识无效。"));
  const auto relative = "zml/snapshots/objects/" + hash.left(2) + '/' + hash;
  checkParents(loc.root, relative);
  return loc.root.filePath(relative);
}

void verifyObject(const QString &path, qint64 bytes, const QByteArray &hash) {
  const QFileInfo file(path);
  require(!link(file) && file.isFile() && file.size() == bytes &&
              hardLinkCount(file.filesystemFilePath()) == 1u && digest(path) == hash,
          QCoreApplication::translate("GameInstance", "快照内容缺失、存在外部链接或校验失败：%1").arg(QString::fromLatin1(hash.left(16))));
}

void saveObjects(const Location &loc, const Tree &tree, const QTemporaryDir &stage) {
  QSet<QByteArray> saved;
  for (const auto &item : tree.files) {
    if (saved.contains(item.sha256))
      continue;
    const auto path = objectPath(loc, QString::fromLatin1(item.sha256));
    const QFileInfo file(path);
    if (!occupied(file)) {
      const auto tmp = stage.filePath("object");
      const QFileInfo source(item.source);
      require(QDir().mkpath(file.absolutePath()) && !link(source) && source.isFile() &&
                  QFile::copy(item.source, tmp) &&
                  QFile::setPermissions(tmp, QFile::ReadOwner | QFile::WriteOwner),
              QCoreApplication::translate("GameInstance", "无法写入快照内容，请检查磁盘空间。"));
      const QFileInfo pending(tmp);
      verifyObject(tmp, item.size, item.sha256);
      if (!moveFileNoReplace(pending.filesystemFilePath(), file.filesystemFilePath())) {
        // 另一个实例可能同时发布了相同内容。只有校验通过才允许复用。
        verifyObject(path, item.size, item.sha256);
        require(QFile::remove(tmp), QCoreApplication::translate("GameInstance", "无法删除快照临时文件。"));
      }
    } else {
      verifyObject(path, item.size, item.sha256);
    }
    saved.insert(item.sha256);
  }
}

QDir versionsDir(const Location &loc) {
  const QDir folder(loc.history().filePath("versions"));
  checkDirectory(folder, true);
  return folder;
}

QString number(int sequence) { return QStringLiteral("%1").arg(sequence, 10, 10, QChar('0')); }

QString identity(const Location &loc) { return loc.root.relativeFilePath(loc.game.absolutePath()); }

struct Record {
  Snapshot info;
  QJsonObject document;
  QString parent;
};

Record readRecord(const Location &loc, const QString &path) {
  const QFileInfo folder(path);
  const auto history = loc.history();
  const bool version = folder.dir().absolutePath() == versionsDir(loc).absolutePath();
  require(folder.isDir() && !link(folder) &&
              (version || folder.dir().absolutePath() == history.absolutePath()) &&
              !folder.fileName().startsWith('.'),
          QCoreApplication::translate("GameInstance", "只能读取本实例目录中的快照。"));
  const auto bytes = readSmall(QDir(path).filePath(manifestName), maxManifest);
  const auto doc = parseObject(bytes);
  const auto sequence = doc["sequence"].toInt(-1);
  const auto base = doc["baseline"].toBool();
  const auto restarted = doc["restarted"].toBool();
  const auto parent = doc["parent"].toString();
  const auto created = QDateTime::fromString(doc["created"].toString(), Qt::ISODateWithMs);
  const auto source = origins.indexOf(doc["source"].toString());
  const auto key =
      (version ? number(sequence) : created.toUTC().toString("yyyyMMdd-HHmmss-zzz")) + '-' + hashOf(bytes);
  const auto stats = doc["summary"].toObject();
  const ChangeCounts counts{stats["added"].toInteger(-1), stats["modified"].toInteger(-1),
                            stats["removed"].toInteger(-1)};
  require(doc["format"] == "zml-local-snapshot" && doc["version"].toInt() == 2 &&
              doc["kind"] == (version ? versionKind : fullKind) && doc["instance"] == identity(loc) &&
              created.isValid() && source >= 0 && folder.fileName() == key &&
              validHash(doc["stateHash"].toString()) &&
              (version ? sequence > 0 && base == (restarted || (sequence - 1) % checkpointInterval == 0)
                       : sequence == 0 && base) &&
              (!restarted || sequence > 1) &&
              (sequence > 1 ? (parent.startsWith(number(sequence - 1) + '-') && validHash(parent.mid(11)))
                            : parent.isEmpty()) &&
              doc["baseline"].isBool() && (base ? doc["state"].isObject() : doc["patch"].isArray()) &&
              counts.added >= 0 && counts.modified >= 0 && counts.removed >= 0,
          QCoreApplication::translate("GameInstance", "快照清单校验失败，关联的配置修订版可能已被修改。"));
  Snapshot info{folder.absoluteFilePath(),
                doc["label"].toString(),
                {},
                created,
                doc["files"].toInteger(-1),
                doc["bytes"].toInteger(-1),
                sequence,
                base,
                static_cast<SnapshotSource>(source),
                counts};
  info.restarted = restarted;
  require(info.files >= 0 && info.files <= maxEntries && info.bytes >= 0 && info.bytes <= maxBytes,
          QCoreApplication::translate("GameInstance", "快照大小或文件数无效。"));
  return {std::move(info), doc, parent};
}

QJsonObject rebuild(const Location &loc, const Record &end) {
  QList<Record> records{end};
  while (!records.front().info.baseline) {
    require(records.size() < checkpointInterval, QCoreApplication::translate("GameInstance", "此修订版依赖的历史记录过多，无法还原。"));
    const auto &parent = records.front().parent;
    records.prepend(readRecord(loc, versionsDir(loc).filePath(parent)));
  }
  auto state = records.front().document["state"].toObject();
  require(state.size() == sections.size() && state["versions"].isObject() && state["runtime"].isObject() &&
              state["files"].isObject(),
          QCoreApplication::translate("GameInstance", "快照所依赖的完整记录无效。"));
  for (const auto &record : std::as_const(records)) {
    if (!record.info.baseline)
      applyPatch(state, record.document["patch"].toArray());
    require(state["files"].toObject().size() == record.info.files &&
                hashOf(encode(state)) == record.document["stateHash"].toString(),
            QCoreApplication::translate("GameInstance", "重建配置修订版时内容校验失败。"));
  }
  return state;
}

QFileInfoList revisionFolders(const Location &loc) {
  const auto dir = versionsDir(loc);
  return dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name | QDir::Reversed);
}

QString displayName(const Tree &tree) {
  return tree.label.isEmpty() ? tree.created.toLocalTime().toString("yyyy-MM-dd HH:mm:ss") : tree.label;
}
} // namespace

Snapshot readLocalHeader(const Location &loc, const QString &path) { return readRecord(loc, path).info; }

Tree readLocalSnapshot(const Location &loc, const QString &path) {
  const auto record = readRecord(loc, path);
  const auto state = rebuild(loc, record);
  Tree tree;
  tree.kind = record.info.sequence ? versionKind : fullKind;
  tree.label = record.info.sequence ? "V" + QString::number(record.info.sequence) + " · " + record.info.label
                                    : record.info.label;
  tree.created = record.info.created;
  tree.instance = loc.name();
  tree.versions = spec(state["versions"].toObject());
  tree.caseSensitiveConfig = tree.versions.contains("mmcPatchHash") && caseSensitiveDirectory(loc.root);
  require(tree.versions == state["versions"].toObject(), QCoreApplication::translate("GameInstance", "快照版本要求无效。"));
  tree.runtime = state["runtime"].toObject();
  validateSettings(tree.runtime);
  for (const auto &protectedPath : record.document["protected"].toArray()) {
    const auto name = protectedPath.toString();
    require(safeRelative(name), QCoreApplication::translate("GameInstance", "快照排除路径无效。"));
    tree.protectedPaths.insert(name);
  }
  const auto files = state["files"].toObject();
  const auto clientName = loc.clientName();
  QSet<QByteArray> verified;
  for (auto it = files.begin(); it != files.end(); ++it) {
    const auto name = it.key();
    require(snapshotPath(name, tree.kind, clientName) && !tree.protectedPaths.contains(name),
            QCoreApplication::translate("GameInstance", "快照中包含不允许恢复的路径：%1").arg(name));
    const auto ref = it.value().toObject();
    const auto hash = ref["sha256"].toString();
    Entry item{objectPath(loc, hash), ref["bytes"].toInteger(-1), hash.toLatin1(), ref["mod"].toObject(),
               ref["modified"].toInteger(-1)};
    if (!verified.contains(item.sha256)) {
      verifyObject(item.source, item.size, item.sha256);
      verified.insert(item.sha256);
    } else {
      require(QFileInfo(item.source).size() == item.size, QCoreApplication::translate("GameInstance", "同一内容引用的大小不一致。"));
    }
    tree.add(name, std::move(item));
  }
  require(tree.bytes == record.info.bytes, QCoreApplication::translate("GameInstance", "快照大小与清单不符。"));
  return tree;
}

std::unique_ptr<QLockFile> publicationLock(const Location &loc, bool creatingInstance) {
  checkDirectory(loc.root);
  const QDir folder(loc.root.filePath("zml"));
  checkDirectory(folder, true);
  require(folder.mkpath("."), QCoreApplication::translate("GameInstance", "无法创建实例锁目录。"));
  const auto name = folder.filePath(creatingInstance ? QStringLiteral(".instance-create.lock")
                                                     : ".lifecycle-" + loc.history().dirName() + ".lock");
  require(!link(QFileInfo(name)), QCoreApplication::translate("GameInstance", "实例锁不能是链接。"));
  auto lock = std::make_unique<QLockFile>(name);
  lock->setStaleLockTime(0);
  require(lock->tryLock(0), QCoreApplication::translate("GameInstance", "另一进程正在写入实例或快照，请稍后再试。"));
  return lock;
}

QString saveSnapshot(const Location &loc, const Tree &tree, const QString &label, SnapshotSource source) {
  require(tree.localSnapshot() && int(source) >= 0 && int(source) < origins.size(),
          QCoreApplication::translate("GameInstance", "快照类型错误。"));
  const bool version = tree.kind == versionKind;
  const auto history = loc.history();
  const auto folder = version ? versionsDir(loc) : history;
  require(folder.mkpath("."), QCoreApplication::translate("GameInstance", "无法创建快照目录。"));

  int sequence = 0;
  bool restarted = false;
  QString parent;
  QJsonObject previous;
  if (version) {
    const auto dirs = revisionFolders(loc);
    sequence = 1;
    if (!dirs.isEmpty()) {
      parent = dirs.front().fileName();
      const int last = parent.left(10).toInt();
      require(!link(dirs.front()) && last > 0 && last < std::numeric_limits<int>::max() &&
                  parent.startsWith(number(last) + '-') && validHash(parent.mid(11)) &&
                  (dirs.size() == 1 || !dirs.at(1).fileName().startsWith(number(last) + '-')),
              QCoreApplication::translate("GameInstance", "配置修订版序号超限或发生冲突。"));
      sequence = last + 1;
      // 损坏的末尾不能作为增量依据，也不能阻止用户恢复更早的可用版本。
      // 保留原记录和父标识，重新以本次完整扫描为基线，不读取任何未校验的旧字段。
      const auto prior = run([&] { return rebuild(loc, readRecord(loc, dirs.front().absoluteFilePath())); });
      if (prior)
        previous = *prior;
      else
        restarted = true;
    }
  }
  const auto created = QDateTime::currentDateTimeUtc();
  const bool base = !version || restarted || (sequence - 1) % checkpointInterval == 0;
  const auto state = stateOf(tree);
  QJsonArray patch;
  const auto counts = changesBetween(previous, state, base ? nullptr : &patch);
  QJsonObject document{
      {"format", "zml-local-snapshot"},
      {"version", 2},
      {"kind", tree.kind},
      {"instance", identity(loc)},
      {"sequence", sequence},
      {"parent", parent},
      {"baseline", base},
      {"stateHash", hashOf(encode(state))},
      {"label", label.trimmed().left(128)},
      {"source", origins.at(int(source))},
      {"created", created.toString(Qt::ISODateWithMs)},
      {"files", tree.files.size()},
      {"bytes", tree.bytes},
      {"protected", QJsonArray::fromStringList(tree.protectedPaths.values())},
      {"summary",
       QJsonObject{{"added", counts.added}, {"modified", counts.modified}, {"removed", counts.removed}}}};
  if (!version)
    document.insert("id", QUuid::createUuid().toString(QUuid::Id128));
  if (restarted)
    document.insert("restarted", true);
  if (base)
    document.insert("state", state);
  else
    document.insert("patch", patch);
  const auto bytes = encode(document);
  require(bytes.size() <= maxManifest, QCoreApplication::translate("GameInstance", "快照清单超过 48 MiB。"));
  QTemporaryDir stage(folder.filePath(".pending-XXXXXX"));
  require(stage.isValid(), QCoreApplication::translate("GameInstance", "无法暂存快照。"));
  saveObjects(loc, tree, stage);
  writeNew(stage.filePath(manifestName), bytes);
  require(capture(locate(loc.game), {}, false, tree.kind).matches(tree),
          QCoreApplication::translate("GameInstance", "快照生成期间检测到外部写入，请重试。"));
  const auto key =
      (version ? number(sequence) : created.toString("yyyyMMdd-HHmmss-zzz")) + '-' + hashOf(bytes);
  const auto destination = folder.filePath(key);
  moveDirectory(stage.path(), destination);
  stage.setAutoRemove(false);
  return destination;
}

QList<Snapshot> readVersions(const Location &loc) {
  QList<Snapshot> result;
  QString previous;
  const auto dirs = revisionFolders(loc);
  for (auto it = dirs.crbegin(); it != dirs.crend(); ++it) {
    const auto current = run([&] { return readRecord(loc, it->absoluteFilePath()); });
    Snapshot info;
    if (current) {
      info = current->info;
      if (!info.baseline && previous != current->parent)
        info.error = QCoreApplication::translate("GameInstance", "依赖的上一份配置修订版缺失或损坏。");
    } else {
      info.path = it->absoluteFilePath();
      info.sequence = it->fileName().left(10).toInt();
      info.error = current.error();
    }
    previous = info.error.isEmpty() ? it->fileName() : QString{};
    result.prepend(std::move(info));
  }
  return result;
}

SnapshotDiff compare(const Location &loc, const QString &from, const QString &to) {
  const auto a = readSnapshot(loc, from);
  const auto b = to.isEmpty() ? capture(loc, a.world, false, a.kind) : readSnapshot(loc, to);
  require(a.world == b.world && a.localSnapshot() == b.localSnapshot() &&
              (!a.localSnapshot() || a.kind == b.kind),
          QCoreApplication::translate("GameInstance", "请在同一类型的快照之间比较。"));
  SnapshotDiff result;
  result.from = displayName(a);
  result.to = to.isEmpty() ? QCoreApplication::translate("GameInstance", "当前文件") : displayName(b);
  result.counts = changesBetween(stateOf(a), stateOf(b), nullptr, &result.entries);
  if (a.world.isEmpty())
    describeTextChanges(a, b, result.entries);
  return result;
}
} // namespace zml::lifecycle::detail

namespace zml::lifecycle {
Result<QString> createConfigurationVersion(const QDir &game, const QString &label, SnapshotSource source,
                                           Reservation reservation) {
  return detail::run([&] {
    const auto lock = detail::reserve(game, reservation);
    const auto loc = detail::locate(game);
    const auto publishing = detail::publicationLock(loc);
    return detail::saveSnapshot(loc, detail::capture(loc, {}, false, detail::versionKind), label, source);
  });
}

Result<QList<Snapshot>> configurationVersions(const QDir &game) {
  return detail::run([&] { return detail::readVersions(detail::locate(game)); });
}

Result<SnapshotDiff> compareSnapshots(const QDir &game, const QString &from, const QString &to,
                                      Reservation reservation) {
  return detail::run([&] {
    const auto lock = detail::reserve(game, reservation);
    return detail::compare(detail::locate(game), from, to);
  });
}
} // namespace zml::lifecycle
