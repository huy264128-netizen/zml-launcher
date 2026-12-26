#include "AppContext/ConfigManager.hpp"
#include <QCoreApplication>
#include <QFileInfo>
#include <utility>

namespace {
bool matchesFile(const QString &path, const std::optional<QByteArray> &expected) {
  QFile file(path);
  if (!expected) return !file.exists();
  return file.open(QIODevice::ReadOnly) && file.size() == expected->size()
      && file.read(expected->size()) == *expected && file.error() == QFileDevice::NoError;
}
}

std::expected<void, QString> ConfigWriteBatch::stage(const QString &path, QByteArray json) {
  const QFileInfo info(path);
  if (path.isEmpty() || !info.absoluteDir().mkpath("."))
    return std::unexpected(QCoreApplication::translate("AppContext", "无法创建配置目录 %1").arg(info.absolutePath()));
  const QString target = info.absoluteFilePath();
  for (const auto &entry : files)
    if (entry.file->fileName() == target)
      return std::unexpected(QCoreApplication::translate("AppContext", "重复的配置文件 %1").arg(target));
  std::optional<QByteArray> previous;
  if (info.exists()) {
    QFile source(target);
    if (!info.isFile() || info.size() > 16 * 1024 * 1024 || !source.open(QIODevice::ReadOnly))
      return std::unexpected(QCoreApplication::translate("AppContext", "无法读取原配置 %1").arg(target));
    previous = source.readAll();
    if (source.error() != QFileDevice::NoError)
      return std::unexpected(QCoreApplication::translate("AppContext", "读取原配置失败 %1").arg(target));
    if (*previous == json) return {};
  }
  auto file = std::make_unique<QSaveFile>(target);
  if (!file->open(QIODevice::WriteOnly) || file->write(json) != json.size() || !file->flush())
    return std::unexpected(QObject::tr("%1，%2").arg(target, file->errorString()));
  files.push_back({std::move(file), std::move(previous), std::move(json)});
  return {};
}

std::expected<void, QString> ConfigWriteBatch::commit(const std::atomic_bool *cancelled) {
  auto pending = std::exchange(files, {});
  for (auto it = pending.begin(); it != pending.end(); ++it) {
    const auto path = it->file->fileName();
    QString error;
    if (cancelled && *cancelled)
      error = QCoreApplication::translate("AppContext", "已取消保存 %1").arg(path);
    else if (!matchesFile(path, it->previous))
      error = QCoreApplication::translate("AppContext", "配置文件已被其他操作更改，请重新加载 %1").arg(path);
    else if (!it->file->commit())
      error = QObject::tr("%1，%2").arg(path, it->file->errorString());
    else
      continue;
    // 仅恢复本批次刚写入的内容，保留意外发生的其他修改。
    while (it != pending.begin()) {
      --it;
      const auto name = it->file->fileName();
      if (matchesFile(name, it->replacement)) {
        if (!it->previous && QFile::remove(name)) continue;
        QSaveFile restore(name);
        if (it->previous && restore.open(QIODevice::WriteOnly)
            && restore.write(*it->previous) == it->previous->size() && restore.commit())
          continue;
      }
      error += restoreFailurePrefix() + name;
    }
    return std::unexpected(error);
  }
  return {};
}

KVConfigManager::KVConfigManager(QString configFilePath)
    : File{std::move(configFilePath)} {}

void KVConfigManager::bind(QString key, int &value) {
  bind(std::move(key), value, value);
}

void KVConfigManager::bind(QString key, int &value, int defaultValue) {
  intDefaults.emplace(key, defaultValue);
  intConfigs.emplace(std::move(key), std::ref(value));
}

void KVConfigManager::bind(QString key, QString &value) {
  bind(std::move(key), value, value);
}

void KVConfigManager::bind(QString key, QString &value, QString defaultValue) {
  stringDefaults.emplace(key, std::move(defaultValue));
  stringConfigs.emplace(std::move(key), std::ref(value));
}

void KVConfigManager::bind(QString key, bool &value) {
  bind(std::move(key), value, value);
}

void KVConfigManager::bind(QString key, bool &value, bool defaultValue) {
  boolDefaults.emplace(key, defaultValue);
  boolConfigs.emplace(std::move(key), std::ref(value));
}

void KVConfigManager::read() {
  // 每次读取都先重置，避免缺失的键沿用上一次读取的旧值。
  for (const auto &[key, binding] : intConfigs) {
    binding.get() = intDefaults.at(key);
  }
  for (const auto &[key, binding] : stringConfigs) {
    binding.get() = stringDefaults.at(key);
  }
  for (const auto &[key, binding] : boolConfigs) {
    binding.get() = boolDefaults.at(key);
  }

  // 首次运行没有配置文件时，绑定值保持上面设置的默认值。
  if (!QFile::exists(File))
    return;

  QFile file(File);
  if (!file.open(QIODevice::ReadOnly)) {
    qWarning() << "Failed to open config file" << File << file.errorString();
    return;
  }

  QJsonParseError parseError;
  const QJsonDocument doc =
      QJsonDocument::fromJson(file.readAll(), &parseError);
  if (parseError.error != QJsonParseError::NoError) {
    qWarning() << "Failed to parse config file" << File
               << parseError.errorString();
    return;
  }
  if (!doc.isObject()) {
    qWarning() << "Expected a JSON object in config file" << File;
    return;
  }

  const QJsonObject object = doc.object();
  // 只处理已绑定的键；类型不匹配时使用对应的默认值。
  for (auto field = object.constBegin(); field != object.constEnd(); ++field) {
    const auto &key = field.key();
    const QJsonValue &jsonValue = field.value();

    if (const auto binding = intConfigs.find(key); binding != intConfigs.end()) {
      binding->second.get() = jsonValue.toInt(intDefaults.at(key));
    } else if (const auto binding = stringConfigs.find(key);
               binding != stringConfigs.end()) {
      binding->second.get() = jsonValue.toString(stringDefaults.at(key));
    } else if (const auto binding = boolConfigs.find(key);
               binding != boolConfigs.end()) {
      binding->second.get() = jsonValue.toBool(boolDefaults.at(key));
    }
  }
}

void KVConfigManager::initialize() {
  const bool missing = !QFile::exists(File);
  read();
  if (missing)
    write();
}

void KVConfigManager::write() {
  if (const auto result = save(); !result)
    qWarning() << "Failed to save config file" << File << result.error();
}

QByteArray KVConfigManager::makeJson() const {
  // 按当前变量值重建整个 JSON 对象，旧文件中的未绑定键不会保留。
  QJsonObject object;
  for (const auto &[key, value] : intConfigs) {
    object.insert(key, value.get());
  }
  for (const auto &[key, value] : stringConfigs) {
    object.insert(key, value.get());
  }
  for (const auto &[key, value] : boolConfigs) {
    object.insert(key, value.get());
  }

  return QJsonDocument(object).toJson();
}

std::expected<void, QString> KVConfigManager::stage(ConfigWriteBatch &batch) const {
  return batch.stage(File, makeJson());
}

std::expected<void, QString> KVConfigManager::save() const {
  const QDir parent = QFileInfo(File).absoluteDir();
  if (File.isEmpty() || !parent.mkpath("."))
    return std::unexpected(QStringLiteral("Cannot create configuration directory: %1").arg(parent.absolutePath()));
  QSaveFile file(File);
  const auto bytes = makeJson();
  if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
    return std::unexpected(file.errorString());
  return {};
}
