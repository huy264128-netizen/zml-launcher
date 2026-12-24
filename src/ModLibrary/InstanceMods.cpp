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
  obj.insert("enabled", record.enabled);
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
  record.enabled = obj.value("enabled").toBool(true);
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

QList<InstalledModRecord> readRecordsFromDisk(const QString &configPath) {
  QFile file(configPath);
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

QString writeRecordsToDisk(const QString &configPath,
                           const QList<InstalledModRecord> &records) {
  const QFileInfo info(configPath);
  if (info.isSymLink() || info.isJunction() ||
      !QDir().mkpath(info.absolutePath()) ||
      !realDirectory(info.absolutePath()))
    return QStringLiteral("模组索引路径不可用：%1").arg(configPath);
  QJsonArray array;
  for (const auto &rec : records)
    array.append(toJson(rec));
  const auto bytes = QJsonDocument(array).toJson(QJsonDocument::Indented);
  QSaveFile out(configPath);
  if (!out.open(QIODevice::WriteOnly) || out.write(bytes) != bytes.size() ||
      !out.commit())
    return QStringLiteral("无法保存模组索引 %1：%2")
        .arg(configPath, out.errorString());
  return {};
}

void sortRecords(QList<InstalledModRecord> &records) {
  std::ranges::sort(
      records, [](const InstalledModRecord &a, const InstalledModRecord &b) {
        const auto order = a.fileName.compare(b.fileName, Qt::CaseInsensitive);
        if (order != 0)
          return order < 0;
        if (a.fileName != b.fileName)
          return a.fileName < b.fileName;
        return a.enabled > b.enabled;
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

QString instanceKey(const QDir &instance) {
  auto key = instance.canonicalPath();
  if (key.isEmpty())
    key = instance.absolutePath();
#ifdef Q_OS_WIN
  key = key.toCaseFolded();
#endif
  return key;
}

bool inScope(bool enabled, ModScope scope) {
  return scope == ModScope::All || enabled == (scope == ModScope::Enabled);
}
} // namespace

std::expected<InstanceModLock::Ptr, QString>
InstanceModLock::acquire(const QDir &instance) {
  static QMutex mutex;
  static QHash<QString, std::weak_ptr<const InstanceModLock>> active;
  const auto key = instanceKey(instance);
  QMutexLocker lock(&mutex);
  active.removeIf([](auto it) { return it.value().expired(); });
  if (active.contains(key))
    return std::unexpected(
        QStringLiteral("实例正在启动、运行或修改模组，请稍后重试。"));
  Ptr token(new InstanceModLock(key));
  active.insert(key, token);
  return token;
}

bool InstanceModLock::covers(const QDir &instance) const {
  return key == instanceKey(instance);
}

struct InstanceModIndex::Table {
  QMutex mutex;
  QString configPath;
  QList<InstalledModRecord> items;
  QString error;
  bool initialized = false;
  bool staging = false;
  void scan(const QDir &instance);
  std::expected<void, QString> save() {
    if (staging)
      return {};
    error = writeRecordsToDisk(configPath, items);
    if (!error.isEmpty())
      return std::unexpected(error);
    return {};
  }
};

struct InstanceModIndex::State {
  QMutex mutex;
  QDir instance;
  std::shared_ptr<Table> data = std::make_shared<Table>();
  QFuture<void> scan;
  void start() {
    scan =
        QtConcurrent::run([dir = instance, table = data] { table->scan(dir); });
  }
};

void InstanceModIndex::Table::scan(const QDir &instance) {
  // 重扫和增删使用同一张表、同一把锁，避免旧扫描异步覆盖新记录。
  QMutexLocker lock(&mutex);
  const QFileInfo zml(instance.filePath("zml"));
  const QFileInfo config(configPath);
  if (!realDirectory(instance.absolutePath()) || zml.isSymLink() ||
      zml.isJunction() || config.isSymLink() || config.isJunction() ||
      (config.exists() && (!config.isFile() || !config.isReadable()))) {
    error = QStringLiteral("实例或模组索引路径不可用：%1").arg(instance.path());
    items.clear();
    initialized = false;
    return;
  }

  auto saved = readRecordsFromDisk(configPath);
  sortRecords(saved);
  QHash<QPair<QString, bool>, InstalledModRecord> byFile;
  for (const auto &rec : (initialized ? items : saved))
    byFile.insert({rec.fileName, rec.enabled}, rec);

  QList<InstalledModRecord> current;
  for (const bool enabled : {true, false}) {
    const auto directory = instanceModDirectory(instance, enabled);
    if (!realDirectory(directory.path()))
      continue;
    const auto entries = directory.entryInfoList(
        QDir::Files | QDir::Hidden | QDir::NoSymLinks, QDir::NoSort);
    for (const auto &info : entries) {
      const QString name = info.fileName();
      if (!info.isFile() || info.isJunction() ||
          !name.endsWith(".jar", Qt::CaseInsensitive))
        continue;
      const auto identity = regularFileIdentity(info.filesystemFilePath());
      InstalledModRecord rec;
      rec.fileName = name;
      rec.enabled = enabled;
      rec.fileSize = info.size();
      rec.lastModifiedMs = info.lastModified().toMSecsSinceEpoch();
      if (identity)
        rec.identity = *identity;

      auto it = byFile.constFind({name, enabled});
      if (it == byFile.cend()) {
        // 外部移动只能在身份相同且原位置已消失时继承来源。
        auto other = byFile.constFind({name, !enabled});
        if (other != byFile.cend() && rec.identity &&
            other->identity == rec.identity &&
            !instanceModDirectory(instance, !enabled).exists(name))
          it = other;
      }
      if (it != byFile.cend() && it->fileSize == rec.fileSize &&
          it->lastModifiedMs == rec.lastModifiedMs &&
          (!it->identity || it->identity == rec.identity)) {
        auto cached = *it;
        cached.identity = rec.identity;
        cached.enabled = enabled;
        current.append(std::move(cached));
        continue;
      }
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
  items = std::move(current);
  initialized = true;
  error.clear();
  if (items.size() != saved.size() ||
      !std::ranges::equal(items, saved, {}, toJson, toJson))
    (void)save();
}

void InstanceModIndex::initialize(const QDir &instanceDirectory,
                                  const QString &configFilePath) {
  const auto dir = instanceDirectory.absolutePath();
  const auto cfg = configFilePath.isEmpty()
                       ? instanceDirectory.absoluteFilePath("zml/mods.json")
                       : QFileInfo(configFilePath).absoluteFilePath();
  // DotMinecraft::open 会为首页、资源下载和实例管理分别创建实例快照。
  static QMutex mutex;
  static QHash<QPair<QString, QString>, std::weak_ptr<State>> states;
  QMutexLocker lock(&mutex);
  states.removeIf([](auto it) { return it.value().expired(); });
  const auto key = qMakePair(dir, cfg);
  state = states.value(key).lock();
  if (!state) {
    state = std::make_shared<State>();
    state->instance = QDir(dir);
    state->data->configPath = cfg;
    states.insert(key, state);
  }
  QMutexLocker schedule(&state->mutex);
  if (!state->scan.isRunning())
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

bool InstanceModIndex::isFor(const QDir &directory) const {
  return state && directory.absolutePath() == state->instance.absolutePath();
}

std::shared_ptr<InstanceModIndex::Table> InstanceModIndex::table() const {
  if (!state)
    return {};
  if (!state->data->staging)
    ready().waitForFinished();
  return state->data;
}

QString InstanceModIndex::error() const {
  if (const auto data = table()) {
    QMutexLocker lock(&data->mutex);
    return data->error;
  }
  return QStringLiteral("模组索引尚未初始化。");
}

QList<InstalledModRecord> InstanceModIndex::records(ModScope scope) const {
  if (const auto data = table()) {
    QMutexLocker lock(&data->mutex);
    if (scope == ModScope::All)
      return data->items;
    QList<InstalledModRecord> result;
    for (const auto &rec : std::as_const(data->items))
      if (inScope(rec.enabled, scope))
        result.append(rec);
    return result;
  }
  return {};
}

QSet<QString> InstanceModIndex::modIds(ModScope scope) const {
  QSet<QString> ids;
  for (const auto &rec : records(scope))
    for (const auto &id : rec.modIds)
      ids.insert(id);
  return ids;
}

QList<InstalledModRecord> InstanceModIndex::findByModId(const QString &modId,
                                                        ModScope scope) const {
  const auto target = normalizeModId(modId);
  if (target.isEmpty())
    return {};
  auto matches = records(scope);
  matches.removeIf(
      [&](const auto &rec) { return !rec.modIds.contains(target); });
  return matches;
}

QList<InstalledModRecord> InstanceModIndex::findByProject(
    const QString &sourceId, const QString &projectId, ModScope scope) const {
  if (sourceId.isEmpty() || projectId.isEmpty())
    return {};
  auto matches = records(scope);
  matches.removeIf([&](const auto &rec) {
    return rec.sourceId != sourceId || rec.projectId != projectId;
  });
  return matches;
}

std::expected<void, QString> InstanceModIndex::upsert(InstalledModRecord record,
                                                      bool moved) const {
  const auto data = table();
  if (!data || record.fileName.isEmpty())
    return std::unexpected(QStringLiteral("无效的模组记录。"));
  normalizeRecord(record);
  QMutexLocker lock(&data->mutex);
  const auto path = instanceModDirectory(state->instance, record.enabled)
                        .filePath(record.fileName);
  if (auto id = regularFileIdentity(QFileInfo(path).filesystemFilePath()))
    record.identity = *id;
  data->items.removeIf([&](const auto &other) {
    return other.fileName == record.fileName &&
           (moved || other.enabled == record.enabled);
  });
  data->items.append(std::move(record));
  if (!data->staging)
    sortRecords(data->items);
  return data->save();
}

std::expected<void, QString>
InstanceModIndex::removeByFileName(const QString &fileName,
                                   bool enabled) const {
  const auto data = table();
  if (!data)
    return std::unexpected(QStringLiteral("模组索引尚未初始化。"));
  QMutexLocker lock(&data->mutex);
  if (data->items.removeIf([&](const InstalledModRecord &rec) {
        return rec.fileName == fileName && rec.enabled == enabled;
      }))
    return data->save();
  return {};
}

// 批次独占实例修改权。使用私有表，其他页面只看见完成前或完成后的记录。
// 已完成的文件操作不会因同批另一项失败而撤销。
std::expected<void, QString> InstanceModIndex::batch(
    const std::function<void(InstanceModIndex)> &edit) const {
  const auto live = table();
  if (!live)
    return std::unexpected(QStringLiteral("模组索引尚未初始化。"));
  InstanceModIndex staged;
  staged.state = std::make_shared<State>();
  staged.state->instance = state->instance;
  auto &data = *staged.state->data;
  data.staging = true;
  QMutexLocker guard(&live->mutex);
  data.items = live->items;
  edit(staged);
  sortRecords(data.items);
  if (data.items == live->items)
    return {};
  live->items = std::move(data.items);
  return live->save();
}
