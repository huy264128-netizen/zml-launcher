#include "ModLibrary/InstanceMods.hpp"
#include "ModLibrary/ModMetadata.hpp"

#include <QDateTime>
#include <QDebug>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QSaveFile>
#include <QtConcurrent/QtConcurrentRun>
#include <algorithm>

namespace {
bool realDirectory(const QString &path) {
  const QFileInfo info(path);
  return info.isDir() && !info.isSymLink() && !info.isJunction();
}

QJsonObject toJson(const InstalledModRecord &record) {
  QJsonObject obj;
  obj.insert(QStringLiteral("fileName"), record.fileName);
  obj.insert(QStringLiteral("fileSize"), record.fileSize);
  obj.insert(QStringLiteral("lastModifiedMs"), record.lastModifiedMs);
  QJsonArray ids;
  for (const auto &id : record.modIds)
    ids.append(id);
  obj.insert(QStringLiteral("modIds"), ids);
  if (!record.loader.isEmpty())
    obj.insert(QStringLiteral("loader"), record.loader);
  if (!record.displayName.isEmpty())
    obj.insert(QStringLiteral("displayName"), record.displayName);
  if (!record.version.isEmpty())
    obj.insert(QStringLiteral("version"), record.version);
  if (!record.sourceId.isEmpty())
    obj.insert(QStringLiteral("sourceId"), record.sourceId);
  if (!record.projectId.isEmpty())
    obj.insert(QStringLiteral("projectId"), record.projectId);
  if (!record.releaseId.isEmpty())
    obj.insert(QStringLiteral("releaseId"), record.releaseId);
  if (!record.libraryEntry.isEmpty())
    obj.insert(QStringLiteral("libraryEntry"), record.libraryEntry);
  return obj;
}

InstalledModRecord fromJson(const QJsonObject &obj) {
  InstalledModRecord record;
  record.fileName = obj.value(QStringLiteral("fileName")).toString();
  record.fileSize = obj.value(QStringLiteral("fileSize")).toInteger(0);
  record.lastModifiedMs =
      obj.value(QStringLiteral("lastModifiedMs")).toInteger(0);
  for (const auto &item : obj.value(QStringLiteral("modIds")).toArray()) {
    const QString id = normalizeModId(item.toString());
    if (!id.isEmpty() && !record.modIds.contains(id))
      record.modIds.append(id);
  }
  record.loader = obj.value(QStringLiteral("loader")).toString();
  record.displayName = obj.value(QStringLiteral("displayName")).toString();
  record.version = obj.value(QStringLiteral("version")).toString();
  record.sourceId = obj.value(QStringLiteral("sourceId")).toString();
  record.projectId = obj.value(QStringLiteral("projectId")).toString();
  record.releaseId = obj.value(QStringLiteral("releaseId")).toString();
  record.libraryEntry = obj.value(QStringLiteral("libraryEntry")).toString();
  return record;
}

QList<InstalledModRecord> readRecordsFromDisk(const QString &configPath,
                                              bool *existed = nullptr) {
  QFile file(configPath);
  if (existed)
    *existed = file.exists();
  if (!file.exists() || !file.open(QIODevice::ReadOnly))
    return {};
  QJsonParseError err;
  const auto doc = QJsonDocument::fromJson(file.readAll(), &err);
  if (err.error != QJsonParseError::NoError || !doc.isArray())
    return {};
  QList<InstalledModRecord> list;
  for (const auto &value : doc.array()) {
    if (!value.isObject())
      continue;
    auto rec = fromJson(value.toObject());
    if (!rec.fileName.isEmpty())
      list.append(std::move(rec));
  }
  return list;
}

void writeRecordsToDisk(const QString &configPath,
                        const QList<InstalledModRecord> &records) {
  if (configPath.isEmpty())
    return;
  const QFileInfo info(configPath);
  if (!QDir().mkpath(info.absolutePath())) {
    qWarning() << "Cannot create mod index directory for" << configPath;
    return;
  }
  QJsonArray array;
  for (const auto &rec : records)
    array.append(toJson(rec));
  QSaveFile out(configPath);
  if (!out.open(QIODevice::WriteOnly)) {
    qWarning() << "Cannot open mod index for writing:" << configPath
               << out.errorString();
    return;
  }
  out.write(QJsonDocument(array).toJson(QJsonDocument::Indented));
  if (!out.commit()) {
    qWarning() << "Cannot commit mod index:" << configPath << out.errorString();
  }
}

void sortRecords(QList<InstalledModRecord> &records) {
  std::ranges::sort(records, [](const InstalledModRecord &a,
                                const InstalledModRecord &b) {
    return a.fileName.compare(b.fileName, Qt::CaseInsensitive) < 0;
  });
}

void normalizeRecord(InstalledModRecord &record) {
  QStringList normalized;
  for (const auto &raw : std::as_const(record.modIds)) {
    const QString id = normalizeModId(raw);
    if (!id.isEmpty() && !normalized.contains(id))
      normalized.append(id);
  }
  record.modIds = std::move(normalized);
}
} // namespace

struct InstanceModIndex::Table {
  QMutex mutex;
  QString configPath;
  QList<InstalledModRecord> items;
};

struct InstanceModIndex::State {
  QMutex mutex;
  QString instanceDir;
  QString configPath;
  QFuture<std::shared_ptr<Table>> scan;
  void start();
};

void InstanceModIndex::State::start() {
  scan = QtConcurrent::run([dir = instanceDir, cfg = configPath] {
    auto result = std::make_shared<Table>();
    result->configPath = cfg;

    bool hadFile = false;
    auto saved = readRecordsFromDisk(cfg, &hadFile);
    QHash<QString, InstalledModRecord> byFile;
    for (const auto &rec : std::as_const(saved))
      byFile.insert(rec.fileName, rec);

    QList<InstalledModRecord> current;
    const QString modsPath = QDir(dir).absoluteFilePath(QStringLiteral("mods"));
    if (realDirectory(dir) && realDirectory(modsPath)) {
      const auto entries = QDir(modsPath).entryInfoList(
          QDir::Files | QDir::Hidden | QDir::NoSymLinks, QDir::NoSort);
      for (const auto &info : entries) {
        if (!info.isFile() || info.isJunction() || info.size() <= 0)
          continue;
        const QString name = info.fileName();
        if (!name.endsWith(QStringLiteral(".jar"), Qt::CaseInsensitive))
          continue;
        const qint64 size = info.size();
        const qint64 mtime = info.lastModified().toMSecsSinceEpoch();
        if (const auto it = byFile.constFind(name);
            it != byFile.cend() && it->fileSize == size &&
            it->lastModifiedMs == mtime) {
          current.append(*it);
          continue;
        }
        InstalledModRecord rec;
        rec.fileName = name;
        rec.fileSize = size;
        rec.lastModifiedMs = mtime;
        if (const auto meta = readModMetadata(info.absoluteFilePath())) {
          rec.modIds = meta->modIds;
          rec.loader = meta->loader;
          rec.displayName = meta->displayName;
          rec.version = meta->version;
        }
        current.append(std::move(rec));
      }
    }

    sortRecords(current);
    sortRecords(saved);
    if (current != saved && (hadFile || !current.isEmpty()))
      writeRecordsToDisk(cfg, current);

    result->items = std::move(current);
    return result;
  });
}

void InstanceModIndex::initialize(const QDir &instanceDirectory,
                                  const QString &configFilePath) {
  const QString dir = instanceDirectory.absolutePath();
  const QString cfg = configFilePath.isEmpty()
                          ? QDir(dir).filePath(QStringLiteral("zml/mods.json"))
                          : configFilePath;
  if (!state || state->instanceDir != dir || state->configPath != cfg) {
    state = std::make_shared<State>();
    state->instanceDir = dir;
    state->configPath = cfg;
  }
  QMutexLocker lock(&state->mutex);
  if (state->scan.isRunning())
    return;
  state->start();
}

void InstanceModIndex::rebuild() {
  if (!state)
    return;
  QMutexLocker lock(&state->mutex);
  state->start();
}

QFuture<void> InstanceModIndex::ready() const {
  if (!state)
    return {};
  QMutexLocker lock(&state->mutex);
  return state->scan;
}

std::shared_ptr<InstanceModIndex::Table> InstanceModIndex::table() const {
  if (!state)
    return {};
  QMutexLocker lock(&state->mutex);
  auto scan = state->scan;
  lock.unlock();
  scan.waitForFinished();
  return scan.resultCount() ? scan.result() : nullptr;
}

QList<InstalledModRecord> InstanceModIndex::records() const {
  if (const auto data = table()) {
    QMutexLocker lock(&data->mutex);
    return data->items;
  }
  return {};
}

QSet<QString> InstanceModIndex::modIds() const {
  QSet<QString> ids;
  if (const auto data = table()) {
    QMutexLocker lock(&data->mutex);
    for (const auto &rec : data->items) {
      for (const auto &id : rec.modIds) {
        const QString normalized = normalizeModId(id);
        if (!normalized.isEmpty())
          ids.insert(normalized);
      }
    }
  }
  return ids;
}

QList<InstalledModRecord>
InstanceModIndex::findByModId(const QString &modId) const {
  QList<InstalledModRecord> matches;
  const QString target = normalizeModId(modId);
  if (target.isEmpty())
    return matches;
  if (const auto data = table()) {
    QMutexLocker lock(&data->mutex);
    for (const auto &rec : data->items) {
      if (rec.modIds.contains(target))
        matches.append(rec);
    }
  }
  return matches;
}

QList<InstalledModRecord>
InstanceModIndex::findByProject(const QString &sourceId,
                                const QString &projectId) const {
  QList<InstalledModRecord> matches;
  if (sourceId.isEmpty() || projectId.isEmpty())
    return matches;
  if (const auto data = table()) {
    QMutexLocker lock(&data->mutex);
    for (const auto &rec : data->items) {
      if (rec.sourceId == sourceId && rec.projectId == projectId)
        matches.append(rec);
    }
  }
  return matches;
}

void InstanceModIndex::upsert(InstalledModRecord record) const {
  if (record.fileName.isEmpty())
    return;
  normalizeRecord(record);
  if (const auto data = table()) {
    QMutexLocker lock(&data->mutex);
    bool updated = false;
    for (auto &existing : data->items) {
      if (existing.fileName == record.fileName) {
        existing = std::move(record);
        updated = true;
        break;
      }
    }
    if (!updated)
      data->items.append(std::move(record));
    sortRecords(data->items);
    writeRecordsToDisk(data->configPath, data->items);
  }
}

void InstanceModIndex::removeByFileName(const QString &fileName) const {
  if (fileName.isEmpty())
    return;
  if (const auto data = table()) {
    QMutexLocker lock(&data->mutex);
    const auto removed = data->items.removeIf(
        [&](const InstalledModRecord &rec) { return rec.fileName == fileName; });
    if (removed > 0)
      writeRecordsToDisk(data->configPath, data->items);
  }
}
