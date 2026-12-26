#include "ModLibrary/ModHashIndex.hpp"
#include <QCoreApplication>
#include "File/HardLink.hpp"
#include <QCryptographicHash>
#include <QDebug>
#include <QFile>
#include <QFileInfo>
#include <QMutex>
#include <QSet>
#include <QtConcurrent/QtConcurrentRun>

struct ModHashIndex::Table {
  QMutex mutex;
  QString library;
  QSet<QString> modDirectories;
  QSet<QString> disabledDirectories;
  QHash<QString, Hashes> byPath;
  QHash<QString, QSet<QString>> byHash;

  void remove(const QString &path) {
    const auto previous = byPath.take(path);
    for (const auto &digest : previous) {
      auto it = byHash.find(digest);
      it->remove(path);
      if (it->isEmpty())
        byHash.erase(it);
    }
  }

  void insert(const QString &path, const Hashes &hashes) {
    remove(path);
    byPath.insert(path, hashes);
    for (const auto &digest : hashes)
      byHash[digest].insert(path);
  }
};

struct ModHashIndex::State {
  QMutex mutex;
  QString root;
  QStringList instances;
  QFuture<std::shared_ptr<Table>> scan;
  void start();
};

std::expected<ModHashIndex::Hashes, QString>
ModHashIndex::hashFile(const QString &path) {
  QFile input(path);
  if (!input.open(QIODevice::ReadOnly))
    return std::unexpected(input.errorString());

  QCryptographicHash sha512(QCryptographicHash::Sha512);
  QCryptographicHash sha256(QCryptographicHash::Sha256);
  QCryptographicHash sha1(QCryptographicHash::Sha1);
  QCryptographicHash md5(QCryptographicHash::Md5);
  QByteArray buffer(256 * 1024, Qt::Uninitialized);
  const auto size = input.size();
  qint64 total = 0;
  while (true) {
    const auto n = input.read(buffer.data(), buffer.size());
    if (n < 0)
      return std::unexpected(input.errorString());
    if (n == 0)
      break;
    total += n;
    const QByteArrayView chunk(buffer.constData(), n);
    for (auto *hash : {&sha512, &sha256, &sha1, &md5})
      hash->addData(chunk);
  }
  if (!total || total != size)
    return std::unexpected(QCoreApplication::translate("ModLibrary", "模组文件为空或不完整。"));
  return Hashes{{"sha512", sha512.result().toHex()},
                {"sha256", sha256.result().toHex()},
                {"sha1", sha1.result().toHex()},
                {"md5", md5.result().toHex()}};
}

namespace {
bool realDirectory(const QString &path) {
  const QFileInfo info(path);
  return info.isDir() && !info.isSymLink() && !info.isJunction();
}

bool indexableName(const QString &name) {
  return name != ".lock" && !name.endsWith(".aria2");
}
} // namespace

void ModHashIndex::initialize(const QDir &root,
                              const QStringList &instanceDirectories) {
  const auto base = root.absolutePath();
  if (!state || state->root != base) {
    state = std::make_shared<State>();
    state->root = base;
  }
  QMutexLocker lock(&state->mutex);
  // 启动时多个页面可能同时打开同一个根目录。
  if (state->scan.isRunning() && state->instances == instanceDirectories)
    return;
  state->instances = instanceDirectories;
  state->start();
}

void ModHashIndex::rebuild() {
  if (state) {
    QMutexLocker lock(&state->mutex);
    state->start();
  }
}

void ModHashIndex::State::start() {
  scan = QtConcurrent::run([base = root, instanceDirectories = instances] {
    auto result = std::make_shared<Table>();
    result->library = QDir(base).filePath(".modlib");
    const auto rootMods = QDir(base).filePath("mods");
    result->modDirectories.insert(rootMods);
    QStringList paths{result->library, rootMods};
    for (const auto &instance : instanceDirectories) {
      if (realDirectory(QFileInfo(instance).absolutePath()) &&
          realDirectory(instance)) {
        const auto mods = QDir(instance).absoluteFilePath("mods");
        result->modDirectories.insert(mods);
        paths.append(mods);
        const auto disabled =
            QDir(instance).absoluteFilePath("zml/disabled-mods");
        result->disabledDirectories.insert(disabled);
        if (realDirectory(QDir(instance).filePath("zml")))
          paths.append(disabled);
      }
    }
    paths.removeDuplicates();

    // 大小只用于缩小候选范围。仅文件身份相同时复用已有摘要。
    QMultiHash<qint64, QString> linked;
    for (const auto &path : std::as_const(paths)) {
      if (!realDirectory(path))
        continue;
      const auto entries = QDir(path).entryInfoList(
          QDir::Files | QDir::Hidden | QDir::NoSymLinks, QDir::NoSort);
      for (const auto &info : entries) {
        if (!info.isFile() || info.isJunction() || info.size() <= 0 ||
            !indexableName(info.fileName()))
          continue;
        const auto file = info.absoluteFilePath();
        const auto native = info.filesystemFilePath();
        const bool multiple = hardLinkCount(native).value_or(1) > 1;
        Hashes hashes;
        if (multiple) {
          for (const auto &candidate : linked.values(info.size())) {
            if (isSameFile(native, QFileInfo(candidate).filesystemFilePath()) ==
                true) {
              hashes = result->byPath.value(candidate);
              break;
            }
          }
        }
        if (hashes.isEmpty()) {
          const auto calculated = hashFile(file);
          if (!calculated) {
            qWarning() << "Cannot index mod:" << file << calculated.error();
            continue;
          }
          hashes = *calculated;
          if (multiple)
            linked.insert(info.size(), file);
        }
        result->insert(file, hashes);
      }
    }
    return result;
  });
}

QFuture<void> ModHashIndex::ready() const {
  if (!state)
    return {};
  QMutexLocker lock(&state->mutex);
  return state->scan;
}

std::shared_ptr<ModHashIndex::Table> ModHashIndex::table() const {
  if (!state)
    return {};
  QMutexLocker lock(&state->mutex);
  auto scan = state->scan;
  lock.unlock();
  scan.waitForFinished();
  return scan.resultCount() ? scan.result() : nullptr;
}

ModHashIndex::Locations ModHashIndex::find(const QString &hexDigest) const {
  Locations result;
  if (const auto data = table()) {
    QMutexLocker lock(&data->mutex);
    const auto paths = data->byHash.value(hexDigest.toLower());
    for (const auto &path : paths) {
      const auto dir = QFileInfo(path).absolutePath();
      if (dir == data->library)
        result.libraryFiles.append(path);
      else if (data->disabledDirectories.contains(dir))
        result.disabledFiles.append(path);
      else
        result.modFiles.append(path);
    }
  }
  result.libraryFiles.sort();
  result.modFiles.sort();
  result.disabledFiles.sort();
  return result;
}

ModHashIndex::Hashes ModHashIndex::hashes(const QString &path) const {
  if (const auto data = table()) {
    QMutexLocker lock(&data->mutex);
    return data->byPath.value(QFileInfo(path).absoluteFilePath());
  }
  return {};
}

void ModHashIndex::record(const QString &stored, const QString &target,
                          const Hashes &hashes) const {
  if (const auto data = table()) {
    const QFileInfo entry(stored);
    if (entry.absolutePath() != data->library)
      return;
    const QFileInfo mod(target);
    QMutexLocker lock(&data->mutex);
    if (indexableName(entry.fileName()))
      data->insert(entry.absoluteFilePath(), hashes);
    if (data->modDirectories.contains(mod.absolutePath()) &&
        indexableName(mod.fileName()))
      data->insert(mod.absoluteFilePath(), hashes);
  }
}

void ModHashIndex::recordMod(const QString &path, const Hashes &hashes) const {
  if (const auto data = table()) {
    const QFileInfo file(path);
    QMutexLocker lock(&data->mutex);
    if (!hashes.isEmpty() &&
        (data->modDirectories.contains(file.absolutePath()) ||
         data->disabledDirectories.contains(file.absolutePath())))
      data->insert(file.absoluteFilePath(), hashes);
  }
}

void ModHashIndex::forget(const QString &path) const {
  if (const auto data = table()) {
    QMutexLocker lock(&data->mutex);
    data->remove(QFileInfo(path).absoluteFilePath());
  }
}
