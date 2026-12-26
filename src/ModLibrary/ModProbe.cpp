#include "ModLibrary/ModProbe.hpp"
#include "Download/DownloadManager.hpp"
#include "Download/MirrorSources.hpp"
#include <QCborMap>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QFileInfo>
#include <QNetworkAccessManager>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QtConcurrent/QtConcurrentRun>
#include <QtEndian>
#include <atomic>
#include <zlib.h>

namespace {
constexpr qint64 limit = 2 * 1024 * 1024;
using Bytes = std::expected<QByteArray, QString>;
auto invalid() {
  return std::unexpected(QCoreApplication::translate(
      "ModLibrary", "无法验证 JAR 的目录或清单分段。"));
}

quint16 word(QByteArrayView data, qsizetype at) {
  return qFromLittleEndian<quint16>(data.data() + at);
}
quint32 dword(QByteArrayView data, qsizetype at) {
  return qFromLittleEndian<quint32>(data.data() + at);
}

// 只持久化已解析成功的顶层清单。每次命中仍用当前解析器，避免序列化
// ModMetadata 的内部结构。缓存校验和只用于发现损坏，不能验证 JAR。
class ManifestCache {
public:
  explicit ManifestCache(const ModFile &file) {
    static const QRegularExpression hex(QStringLiteral(R"(\A[0-9a-f]+\z)"));
    static constexpr std::pair<const char *, int> digests[] = {
        {"sha512", 128}, {"sha256", 64}, {"sha1", 40}};
    for (const auto &[alg, length] : digests) {
      const auto digest = file.hashes.value(alg).toLower();
      if (digest.size() != length || !hex.match(digest).hasMatch())
        continue;
      const auto base =
          QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
      if (!base.isEmpty()) {
        key = QString::fromLatin1(alg) + "-" + digest;
        path = QDir(base).filePath("mod-manifests/v1/" + key + ".cbor");
      }
      break;
    }
  }

  std::optional<ModProbe> load(qint64 expected) const {
    if (path.isEmpty())
      return {};
    const QFileInfo info(path);
    QFile f(path);
    if (!info.isFile() || info.isSymLink() || info.size() > maxBytes ||
        !f.open(QIODevice::ReadOnly))
      return {};
    const auto sum = f.read(32);
    const auto bytes = f.read(maxBytes);
    if (sum != QCryptographicHash::hash(bytes, QCryptographicHash::Sha256))
      return {};
    QCborParserError error;
    const auto record = QCborValue::fromCbor(bytes, &error).toMap();
    const auto size = record.value(1).toInteger();
    if (error.error != QCborError::NoError ||
        record.value(0).toString() != key || size < 22 || size > 0xffffffffLL ||
        (expected >= 0 && size != expected))
      return {};
    QHash<QString, QByteArray> manifests;
    const auto data = record.value(2).toMap();
    for (auto it = data.cbegin(); it != data.cend(); ++it) {
      if (!it.key().isString() || !it.value().isByteArray() ||
          it.value().toByteArray().size() > limit)
        return {};
      manifests.insert(it.key().toString(), it.value().toByteArray());
    }
    auto metadata = parseModManifests(manifests);
    if (metadata.modIds.isEmpty())
      return {};
    return ModProbe{std::move(metadata), size, false};
  }

  void save(qint64 size, const QHash<QString, QByteArray> &manifests) const {
    if (path.isEmpty())
      return;
    QCborMap data;
    for (auto it = manifests.cbegin(); it != manifests.cend(); ++it)
      data.insert(it.key(), it.value());
    const auto bytes =
        QCborValue(QCborMap{{0, key}, {1, size}, {2, data}}).toCbor();
    const auto dir = QFileInfo(path).dir();
    if (bytes.size() + 32 > maxBytes || !dir.mkpath("."))
      return;
    QSaveFile out(path);
    if (!out.open(QIODevice::WriteOnly) ||
        out.write(QCryptographicHash::hash(bytes,
                                           QCryptographicHash::Sha256)) != 32 ||
        out.write(bytes) != bytes.size())
      return;
    if (!out.commit())
      return;
    // 按写入时间定期回收。只扫描自己的缓存目录，不在每次命中时更新文件。
    static std::atomic_uint writes{};
    if (writes.fetch_add(1, std::memory_order_relaxed) % 64 == 0 ||
        bytes.size() >= 1024 * 1024)
      trim(dir);
  }

private:
  static void trim(const QDir &dir) {
    const QFileInfo root(dir.absolutePath());
    if (root.isSymLink() || root.isJunction())
      return;
    const auto files =
        dir.entryInfoList({"sha512-*.cbor", "sha256-*.cbor", "sha1-*.cbor"},
                          QDir::Files | QDir::NoSymLinks, QDir::Time);
    qint64 remaining = 64 * 1024 * 1024;
    for (const auto &file : files) {
      remaining -= file.size();
      if (remaining < 0)
        QFile::remove(file.absoluteFilePath());
    }
  }

  static constexpr qint64 maxBytes = 4 * 1024 * 1024;
  QString key, path;
};

struct Entry {
  QByteArray name;
  qint64 offset, packed, plain;
  quint32 crc;
  quint16 method;
};

class RemoteZip {
public:
  RemoteZip(const RangeLookup &get, QUrl url, qint64 size)
      : get(get), url(std::move(url)), size(size) {}

  ModProbeResult probe(const ManifestCache &cache) {
    if (size < 0) {
      // CDN 不一定接受负偏移。先从前缀的 Content-Range 取得整个文件长度。
      if (auto prefix = fetch(0, 1); !prefix)
        return std::unexpected(prefix.error());
    }
    if (size < 22 || size > 0xffffffffLL)
      return invalid();
    tailAt = qMax<qint64>(0, size - 4096);
    auto end = fetch(tailAt, size - tailAt);
    if (!end)
      return std::unexpected(end.error());
    tail = std::move(*end);
    auto pos = findEnd();
    if (pos < 0 && tailAt) {
      const auto start = qMax<qint64>(0, size - 65557);
      auto more = fetch(start, tailAt - start);
      if (!more)
        return std::unexpected(more.error());
      tail.prepend(*more);
      tailAt = start;
      pos = findEnd();
    }
    if (pos < 0 || dword(tail, pos + 4) != 0 ||
        word(tail, pos + 8) != word(tail, pos + 10))
      return invalid();
    const int count = word(tail, pos + 10);
    const qint64 length = dword(tail, pos + 12);
    directory = dword(tail, pos + 16);
    if (count == 0xffff || length > 2 * limit ||
        directory + length != tailAt + pos)
      return invalid();
    auto cd = read(directory, length);
    if (!cd)
      return std::unexpected(cd.error());
    QHash<QString, Entry> entries;
    qsizetype i = 0;
    for (int j = 0; j < count; ++j) {
      if (i + 46 > cd->size() || dword(*cd, i) != 0x02014b50)
        return invalid();
      const auto n = word(*cd, i + 28);
      const auto next = i + 46 + n + word(*cd, i + 30) + word(*cd, i + 32);
      if (next > cd->size())
        return invalid();
      const auto name = cd->mid(i + 46, n);
      if (name == "fabric.mod.json" || name == "quilt.mod.json" ||
          name == "META-INF/mods.toml" ||
          name == "META-INF/neoforge.mods.toml" || name == "mcmod.info" ||
          name == "META-INF/MANIFEST.MF") {
        const auto key = QString::fromLatin1(name);
        if (entries.contains(key) || (word(*cd, i + 8) & 1) ||
            word(*cd, i + 34))
          return invalid();
        entries.insert(key, Entry{name, dword(*cd, i + 42), dword(*cd, i + 20),
                                  dword(*cd, i + 24), dword(*cd, i + 16),
                                  word(*cd, i + 10)});
      }
      i = next;
    }
    if (i != length)
      return invalid();
    QHash<QString, QByteArray> manifests;
    const auto mf = QStringLiteral("META-INF/MANIFEST.MF");
    const auto manifest = entries.take(mf);
    for (auto it = entries.cbegin(); it != entries.cend(); ++it) {
      auto data = extract(it.value());
      if (!data)
        return std::unexpected(data.error());
      manifests.insert(it.key(), std::move(*data));
    }
    auto meta = parseModManifests(manifests);
    if (meta.modIds.isEmpty())
      return invalid();
    if ((meta.version.isEmpty() || meta.version.startsWith("${")) &&
        !manifest.name.isEmpty()) {
      auto data = extract(manifest);
      if (!data)
        return std::unexpected(data.error());
      manifests.insert(mf, std::move(*data));
      meta = parseModManifests(manifests);
    }
    cache.save(size, manifests);
    return ModProbe{std::move(meta), size, false};
  }

private:
  qsizetype findEnd() const {
    for (qsizetype i = tail.size() - 22; i >= 0; --i)
      if (dword(tail, i) == 0x06054b50 &&
          i + 22 + word(tail, i + 20) == tail.size())
        return i;
    return -1;
  }

  Bytes fetch(qint64 offset, qint64 length) {
    if (length < 1 || length > budget || offset < 0 ||
        (size >= 0 && offset > size - length))
      return invalid();
    budget -= length;
    auto part = get(url, offset, offset + length - 1);
    if (!part)
      return std::unexpected(part.error());
    if (part->bytes.size() != length || part->total < offset + length ||
        (size >= 0 && part->total != size) || (etag && *etag != part->etag))
      return invalid();
    etag = part->etag;
    size = part->total;
    return std::move(part->bytes);
  }

  Bytes read(qint64 offset, qint64 length) {
    if (length <= 0 || offset < 0 || offset > size - length)
      return invalid();
    if (offset >= tailAt)
      return tail.mid(offset - tailAt, length);
    const auto first = qMin(length, tailAt - offset);
    auto bytes = fetch(offset, first);
    if (bytes && first < length)
      bytes->append(tail.constData(), length - first);
    return bytes;
  }

  Bytes extract(const Entry &e) {
    if (e.plain <= 0 || e.plain > limit || e.packed <= 0 || e.packed > limit ||
        (e.method != 0 && e.method != 8) || e.offset + 30 > directory)
      return invalid();
    // 中央目录和本地头的 extra 长度可以不同。多读少量前缀，必要时再补齐。
    auto block = read(e.offset, qMin(directory - e.offset,
                                     30 + e.name.size() + e.packed + 128));
    if (!block)
      return std::unexpected(block.error());
    if (dword(*block, 0) != 0x04034b50 || (word(*block, 6) & 1) ||
        word(*block, 8) != e.method || word(*block, 26) != e.name.size() ||
        block->mid(30, e.name.size()) != e.name)
      return invalid();
    const qint64 prefix = 30 + e.name.size() + word(*block, 28);
    const auto need = prefix + e.packed;
    if (e.offset + need > directory)
      return invalid();
    if (need > block->size()) {
      auto more = read(e.offset + block->size(), need - block->size());
      if (!more)
        return std::unexpected(more.error());
      block->append(*more);
    }
    QByteArray out;
    if (e.method == 0) {
      if (e.packed != e.plain)
        return invalid();
      out = block->mid(prefix, e.plain);
    } else {
      out.resize(e.plain + 1);
      z_stream stream{};
      stream.next_in = reinterpret_cast<Bytef *>(block->data() + prefix);
      stream.avail_in = e.packed;
      stream.next_out = reinterpret_cast<Bytef *>(out.data());
      stream.avail_out = out.size();
      if (inflateInit2(&stream, -MAX_WBITS) != Z_OK)
        return invalid();
      const auto status = inflate(&stream, Z_FINISH);
      inflateEnd(&stream);
      if (status != Z_STREAM_END || stream.total_in != e.packed ||
          stream.total_out != e.plain)
        return invalid();
      out.resize(e.plain);
    }
    if (crc32(0, reinterpret_cast<const Bytef *>(out.constData()),
              out.size()) != e.crc)
      return invalid();
    return out;
  }
  const RangeLookup &get;
  QUrl url;
  qint64 size, directory = 0, tailAt = 0, budget = 4 * limit;
  QByteArray tail;
  std::optional<QByteArray> etag;
};
} // namespace

ModProbeResult probeMod(const ModFile &file, const ModHashIndex &index,
                        const RangeLookup &lookup) {
  QSet<QString> seen;
  for (const auto &hash : file.hashes) {
    const auto hits = index.find(hash);
    for (const auto &path :
         hits.modFiles + hits.disabledFiles + hits.libraryFiles) {
      if (seen.contains(path))
        continue;
      seen.insert(path);
      const QFileInfo info(path);
      const auto local = index.hashes(path);
      if (!info.isFile() || info.isSymLink() ||
          (file.size >= 0 && info.size() != file.size))
        continue;
      bool matched = false, conflict = false;
      for (auto it = file.hashes.cbegin(); it != file.hashes.cend(); ++it) {
        if (local.contains(it.key())) {
          matched = true;
          conflict |= local.value(it.key()) != it.value().toLower();
        }
      }
      if (matched && !conflict)
        if (auto meta = readModMetadata(path))
          return ModProbe{std::move(*meta), info.size(), true};
    }
  }
  const ManifestCache cache(file);
  if (auto hit = cache.load(file.size))
    return std::move(*hit);
  ModProbeResult result = invalid();
  if (lookup) {
    QStringList urls;
    for (const auto &url : file.urls)
      urls.append(url.toString(QUrl::FullyEncoded));
    for (const auto &url : zml::sources::fileUrls(urls)) {
      result = RemoteZip(lookup, QUrl(url), file.size).probe(cache);
      if (result)
        break;
    }
  }
  return result;
}

QFuture<ModProbeResult> probeModAsync(ModFile file, ModHashIndex index,
                                      RangeLookup lookup) {
  return QtConcurrent::run([file = std::move(file), index = std::move(index),
                            lookup = std::move(lookup)] {
    QNetworkAccessManager network;
    if (lookup)
      return probeMod(file, index, lookup);
    return probeMod(
        file, index, [&network](const QUrl &url, qint64 first, qint64 last) {
          return DownloadManager::readRange(network, url, first, last);
        });
  });
}
