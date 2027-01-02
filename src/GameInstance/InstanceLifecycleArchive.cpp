#include "InstanceLifecycle_p.hpp"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QRegularExpression>
#include <QTemporaryFile>
#include <archive.h>
#include <archive_entry.h>

namespace zml::lifecycle::detail {
namespace {
using Reader = std::unique_ptr<archive, decltype(&archive_read_free)>;
using Writer = std::unique_ptr<archive, decltype(&archive_write_free)>;
using Header = std::unique_ptr<archive_entry, decltype(&archive_entry_free)>;

Tree parseManifest(const QByteArray &bytes, bool snapshot) {
  require(bytes.size() <= maxManifest, QCoreApplication::translate("GameInstance", "备份清单过大。"));
  const auto json = parseObject(bytes);
  Tree tree;
  tree.instance = json["instance"].toString();
  tree.world = json["world"].toString();
  tree.kind = json["kind"].toString();
  tree.label = json["label"].toString();
  tree.created = QDateTime::fromString(json["created"].toString(), Qt::ISODateWithMs);
  require(json["format"] == "zml-instance" && json["version"].toInt() == 1 && json["files"].isArray() &&
              safeName(tree.instance) && tree.created.isValid() &&
              (snapshot ? tree.kind == "snapshot" : tree.kind == "backup" || tree.kind == "export") &&
              (tree.world.isEmpty() || (snapshot && safeName(tree.world))),
          QCoreApplication::translate("GameInstance", "无法识别 ZML 备份格式。"));
  if (tree.world.isEmpty()) {
    tree.versions = spec(json["versions"].toObject());
    tree.caseSensitiveConfig = tree.versions.contains("mmcPatchHash");
    require(tree.versions == json["versions"].toObject(), QCoreApplication::translate("GameInstance", "备份包含未知版本字段。"));
  }
  static const QRegularExpression sha256(QStringLiteral(R"(\A[0-9a-f]{64}\z)"));
  for (const auto &record : json["files"].toArray()) {
    const auto item = record.toObject();
    const auto name = item["path"].toString();
    const auto hash = item["sha256"].toString();
    require(included(name, !tree.world.isEmpty(), tree.kind == "export") &&
                (snapshot || !localMetadata(name)) && hash.contains(sha256),
            QCoreApplication::translate("GameInstance", "备份路径或摘要不受支持：%1").arg(name));
    tree.add(name, {{}, item["size"].toInteger(-1), hash.toLatin1()});
  }
  if (snapshot) {
    for (const auto &value : json["protected"].toArray()) {
      const auto path = value.toString();
      require(safeRelative(path) && !tree.files.contains(path), QCoreApplication::translate("GameInstance", "快照排除路径无效。"));
      tree.protectedPaths.insert(path);
    }
  }
  require(tree.world.isEmpty() || tree.files.value("level.dat").size > 0,
          QCoreApplication::translate("GameInstance", "世界快照缺少 level.dat。"));
  return tree;
}

QByteArray encode(const Tree &tree) {
  const auto raw = QJsonDocument(manifest(tree)).toJson(QJsonDocument::Compact);
  require(raw.size() <= maxManifest, QCoreApplication::translate("GameInstance", "备份清单超过 48 MiB。"));
  return raw;
}

la_ssize_t writeData(archive *, void *target, const void *data, size_t size) {
  return static_cast<QFile *>(target)->write(static_cast<const char *>(data), qint64(size));
}

void writeHeader(archive *writer, const QString &path, qint64 size) {
  Header header(archive_entry_new(), archive_entry_free);
  const auto name = path.toUtf8();
  archive_entry_set_pathname_utf8(header.get(), name.constData());
  archive_entry_set_size(header.get(), size);
  archive_entry_set_filetype(header.get(), AE_IFREG);
  archive_entry_set_perm(header.get(), 0600);
  require(archive_write_header(writer, header.get()) == ARCHIVE_OK,
          QCoreApplication::translate("GameInstance", "无法写入 ZIP 条目：%1").arg(path));
}

void append(archive *writer, QByteArrayView bytes) {
  require(archive_write_data(writer, bytes.data(), bytes.size()) == bytes.size(),
          QCoreApplication::translate("GameInstance", "写入 ZIP 失败，可能没有足够的磁盘空间。"));
}

void writeFile(archive *writer, const QString &name, const Entry &item) {
  QFile input(item.source);
  require(!link(QFileInfo(item.source)) && input.open(QIODevice::ReadOnly) && input.size() == item.size,
          QCoreApplication::translate("GameInstance", "打包前文件已变化：%1").arg(name));
  writeHeader(writer, name, item.size);
  QCryptographicHash hash(QCryptographicHash::Sha256);
  QByteArray buffer(chunkSize, Qt::Uninitialized);
  while (input.pos() < item.size) {
    const auto count = input.read(buffer.data(), qMin<qint64>(buffer.size(), item.size - input.pos()));
    require(count > 0, QCoreApplication::translate("GameInstance", "读取文件失败：%1").arg(name));
    const QByteArrayView chunk(buffer.constData(), count);
    hash.addData(chunk);
    append(writer, chunk);
  }
  require(input.size() == item.size && hash.result().toHex() == item.sha256 &&
              archive_write_finish_entry(writer) == ARCHIVE_OK,
          QCoreApplication::translate("GameInstance", "打包过程中文件已更改或写入失败：%1").arg(name));
}

Reader openZip(const QString &path) {
  Reader reader(archive_read_new(), archive_read_free);
  archive_read_support_format_zip(reader.get());
#ifdef Q_OS_WIN
  const auto result = archive_read_open_filename_w(reader.get(), path.toStdWString().c_str(), chunkSize);
#else
  const auto result =
      archive_read_open_filename(reader.get(), QFile::encodeName(path).constData(), chunkSize);
#endif
  require(result == ARCHIVE_OK, QCoreApplication::translate("GameInstance", "无法打开 ZIP 文件。"));
  return reader;
}

// ZML 清单位于根目录，Prism 可在根目录或一个外层文件夹中。拒绝混装多个实例。
QString findManifest(const QString &path, bool includeModpacks = false) {
  auto reader = openZip(path);
  archive_entry *header = nullptr;
  QString result;
  int code = 0;
  qsizetype count = 0;
  while ((code = archive_read_next_header(reader.get(), &header)) == ARCHIVE_OK) {
    require(++count <= maxEntries + 2, QCoreApplication::translate("GameInstance", "ZIP 条目过多。"));
    const auto name = QString::fromUtf8(archive_entry_pathname_utf8(header));
    if ((includeModpacks && (name == "manifest.json" || name == "modrinth.index.json")) ||
        name == manifestName || name == "mmc-pack.json" ||
        (name.count('/') == 1 && name.endsWith("/mmc-pack.json"))) {
      require(result.isEmpty(), QCoreApplication::translate("GameInstance", "ZIP 包含多个导入清单，无法确定格式。"));
      result = name;
    }
  }
  require(code == ARCHIVE_EOF, QCoreApplication::translate("GameInstance", "无法读取 ZIP 目录。"));
  require(!result.isEmpty(), includeModpacks
      ? QCoreApplication::translate("GameInstance", "未找到 Prism、MultiMC、Modrinth、CurseForge 或 ZML 清单。")
      : QCoreApplication::translate("GameInstance", "未找到 ZML 或 Prism / MultiMC 实例清单。"));
  return result;
}

Tree prismFiles(const Tree &tree) {
  Tree result;
  for (auto it = tree.files.cbegin(); it != tree.files.cend(); ++it) {
    auto path = it.key();
    if (path.startsWith("zml/")) {
      if (path.section('/', 0, -2) != "zml/disabled-mods" || !path.endsWith(".jar", Qt::CaseInsensitive))
        continue;
      path = "mods/" + path.section('/', -1) + ".disabled";
    }
    result.add(".minecraft/" + path, it.value());
  }
  return result;
}

Entry extract(archive *reader, qint64 limit, const QString &path, QByteArray *bytes) {
  QFile file(path);
  if (!bytes)
    require(file.open(QFile::WriteOnly | QFile::NewOnly), QCoreApplication::translate("GameInstance", "无法写入暂存目录。"));
  QCryptographicHash hash(QCryptographicHash::Sha256);
  QByteArray buffer(chunkSize, Qt::Uninitialized);
  qint64 total = 0;
  while (true) {
    const auto count = archive_read_data(reader, buffer.data(), buffer.size());
    if (!count)
      break;
    require(count > 0 && count <= limit - total, QCoreApplication::translate("GameInstance", "ZIP 内容损坏或超过解压限制。"));
    total += count;
    hash.addData(QByteArrayView(buffer.constData(), count));
    if (bytes)
      bytes->append(buffer.constData(), count);
    else
      require(file.write(buffer.constData(), count) == count, QCoreApplication::translate("GameInstance", "解压时磁盘写入失败。"));
  }
  require(bytes || file.flush(), QCoreApplication::translate("GameInstance", "保存解压文件失败。"));
  return {path, total, hash.result().toHex()};
}

Tree unpackWorld(const Tree &raw) {
  require(!raw.files.isEmpty(), QCoreApplication::translate("GameInstance", "存档 ZIP 为空。"));
  const auto prefix =
      raw.files.contains("level.dat") ? QString{} : raw.files.firstKey().section('/', 0, 0) + '/';
  Tree result;
  for (auto it = raw.files.cbegin(); it != raw.files.cend(); ++it) {
    const auto relative = it.key().mid(prefix.size());
    require(it.key().startsWith(prefix) && included(relative, true),
            QCoreApplication::translate("GameInstance", "存档 ZIP 只能包含一个世界。"));
    result.add(relative, it.value());
  }
  require(result.files.value("level.dat").size > 0, QCoreApplication::translate("GameInstance", "存档 ZIP 中找不到 level.dat。"));
  result.kind = "world-zip";
  return result;
}

struct JarReader {
  const QString error = QCoreApplication::translate("GameInstance", "客户端或 JAR 模组损坏、含不安全条目或超过合并限制。");
  QSet<QString> written;
  qsizetype count = 0;
  qint64 remaining = 1024LL * 1024 * 1024;
  QByteArray buffer = QByteArray(chunkSize, Qt::Uninitialized);
  void process(const QString &path, archive *writer = nullptr, bool original = false) {
    auto reader = openZip(path);
    QSet<QString> seen;
    archive_entry *header = nullptr;
    int code;
    bool hasFiles = false;
    while ((code = archive_read_next_header(reader.get(), &header)) == ARCHIVE_OK) {
      auto name = QString::fromUtf8(archive_entry_pathname_utf8(header));
      const bool dir = archive_entry_filetype(header) == AE_IFDIR;
      if (dir && name.endsWith('/'))
        name.chop(1);
      const auto size = archive_entry_size(header);
      require(++count <= maxEntries && safeRelative(name) && included(name, true) && !seen.contains(name) &&
                  !archive_entry_hardlink(header) && !archive_entry_symlink(header) &&
                  archive_entry_is_encrypted(header) == 0 && archive_entry_size_is_set(header) &&
                  size >= 0 && size <= remaining && (dir ? size == 0 : archive_entry_filetype(header) == AE_IFREG),
              error);
      seen.insert(name);
      if (dir)
        continue;
      hasFiles = true;
      remaining -= size;
      const bool keep = writer && !written.contains(name) && !(original && name.contains("META-INF"));
      if (keep) {
        written.insert(name);
        writeHeader(writer, name, size);
      }
      qint64 total = 0;
      while (const auto n = archive_read_data(reader.get(), buffer.data(), buffer.size())) {
        require(n > 0 && n <= size - total, error);
        total += n;
        if (keep)
          append(writer, QByteArrayView(buffer.constData(), n));
      }
      require(total == size && (!keep || archive_write_finish_entry(writer) == ARCHIVE_OK), error);
    }
    require(hasFiles && code == ARCHIVE_EOF && archive_read_close(reader.get()) == ARCHIVE_OK, error);
  }
};
} // namespace

void validatePrismJar(const QString &path) {
  JarReader reader;
  reader.process(path);
}

// Prism 按组件逆序取首次出现的条目，最后补入原客户端并去掉其 META-INF。
// 只向新归档写数据，不把内部路径解压到磁盘。被覆盖的条目同样读完并校验。
void mergePrismJar(const QString &base, const QStringList &mods, const QString &output) {
  QFile file(output);
  Writer writer(archive_write_new(), archive_write_free);
  JarReader reader;
  const auto &error = reader.error;
  require(file.open(QIODevice::NewOnly | QIODevice::WriteOnly) &&
              archive_write_set_format_zip(writer.get()) == ARCHIVE_OK &&
              archive_write_set_bytes_per_block(writer.get(), 0) == ARCHIVE_OK &&
              archive_write_open(writer.get(), &file, nullptr, writeData, nullptr) == ARCHIVE_OK, error);
  for (auto it = mods.crbegin(); it != mods.crend(); ++it)
    reader.process(*it, writer.get());
  reader.process(base, writer.get(), true);
  require(!reader.written.isEmpty() && archive_write_close(writer.get()) == ARCHIVE_OK && file.flush(), error);
}

QJsonObject manifest(const Tree &tree) {
  QJsonArray files;
  for (auto it = tree.files.cbegin(); it != tree.files.cend(); ++it)
    files.append(
        QJsonObject{{"path", it.key()}, {"size", it->size}, {"sha256", QString::fromLatin1(it->sha256)}});
  QJsonObject document{{"format", "zml-instance"},
                       {"version", 1},
                       {"kind", tree.kind},
                       {"instance", tree.instance},
                       {"world", tree.world},
                       {"label", tree.label},
                       {"created", tree.created.toUTC().toString(Qt::ISODateWithMs)},
                       {"versions", tree.versions},
                       {"files", files}};
  if (tree.kind == "snapshot" && !tree.protectedPaths.isEmpty())
    document.insert("protected", QJsonArray::fromStringList(tree.protectedPaths.values()));
  return document;
}

Tree readSnapshot(const Location &loc, const QString &path) {
  const QFileInfo source(path);
  if (source.fileName().section('-', -1).size() == 64)
    return readLocalSnapshot(loc, path);
  const auto history = loc.history();
  checkDirectory(history);
  require(source.isDir() && !link(source) && source.dir().canonicalPath() == history.canonicalPath() &&
              !source.fileName().startsWith('.'),
          QCoreApplication::translate("GameInstance", "只能恢复当前实例快照目录中的快照。"));
  const QDir folder(source.absoluteFilePath());
  auto tree = parseManifest(readSmall(folder.filePath(manifestName), maxManifest), true);
  require(tree.instance == loc.name(), QCoreApplication::translate("GameInstance", "快照与当前实例不匹配。"));
  const QDir game(folder.filePath("game"));
  checkDirectory(game);
  for (auto it = tree.files.begin(); it != tree.files.end(); ++it) {
    checkParents(game, it.key());
    it->source = game.filePath(it.key());
    require(QFileInfo(it->source).size() == it->size && digest(it->source) == it->sha256,
            QCoreApplication::translate("GameInstance", "快照文件缺失或校验失败：%1").arg(it.key()));
  }
  excludePrivateText(tree);
  return tree;
}

void writeZip(const Tree &tree, const QString &path, const QDir &game) {
  const QFileInfo destination(path);
  const auto directory = destination.dir();
  checkDirectory(directory);
  const auto folder = directory.canonicalPath() + '/';
  const auto source = game.canonicalPath() + '/';
  require(!occupied(destination) && safeName(destination.fileName()) &&
              !folder.startsWith(source, Qt::CaseInsensitive),
          QCoreApplication::translate("GameInstance", "请选择实例目录以外的全新备份文件，不会覆盖已有文件。"));
  QTemporaryFile output(directory.filePath(".zml-archive-XXXXXX"));
  require(output.open(), QCoreApplication::translate("GameInstance", "无法创建临时 ZIP。"));
  Writer writer(archive_write_new(), archive_write_free);
  require(archive_write_set_format_zip(writer.get()) == ARCHIVE_OK &&
              archive_write_set_bytes_per_block(writer.get(), 0) == ARCHIVE_OK &&
              archive_write_open(writer.get(), static_cast<QFile *>(&output), nullptr, writeData, nullptr) ==
                  ARCHIVE_OK,
          QCoreApplication::translate("GameInstance", "无法创建 ZIP。"));
  const bool world = !tree.world.isEmpty();
  const auto textEntry = [&](const QString &name, const QByteArray &bytes) {
    writeHeader(writer.get(), name, bytes.size());
    append(writer.get(), bytes);
    require(archive_write_finish_entry(writer.get()) == ARCHIVE_OK, QCoreApplication::translate("GameInstance", "写入备份清单失败。"));
  };
  if (tree.kind == "prism") {
    const auto payload = prismFiles(tree);
    textEntry("instance.cfg", "InstanceType=OneSix\nname=" + tree.instance.toUtf8() + "\n");
    textEntry("mmc-pack.json", QJsonDocument(prismManifest(tree.versions)).toJson());
    for (auto it = payload.files.cbegin(); it != payload.files.cend(); ++it)
      writeFile(writer.get(), it.key(), it.value());
  } else {
    if (!world)
      textEntry(manifestName, encode(tree));
    for (auto it = tree.files.cbegin(); it != tree.files.cend(); ++it)
      writeFile(writer.get(), world ? it.key() : "game/" + it.key(), it.value());
  }
  require(archive_write_close(writer.get()) == ARCHIVE_OK && output.flush(),
          QCoreApplication::translate("GameInstance", "完成 ZIP 写入失败。"));
  writer.reset();
  const auto tmp = output.fileName();
  output.close();
  require(
      moveFileNoReplace(QFileInfo(tmp).filesystemFilePath(), destination.filesystemFilePath()).has_value(),
      QCoreApplication::translate("GameInstance", "发布 ZIP 失败，请检查目录权限或同名文件。"));
  output.setAutoRemove(false);
}

Tree readZip(const QString &path, const QDir &output, bool world) {
  const auto index = world ? QString{} : findManifest(path);
  const bool prism = !world && index != manifestName;
  const auto prefix = index.left(index.lastIndexOf('/') + 1);
  QString prismRoot;
  auto reader = openZip(path);
  QByteArray document, settings;
  Tree raw;
  raw.caseSensitiveConfig = !world && caseSensitiveDirectory(output);
  archive_entry *header = nullptr;
  QSet<QString> seen;
  int code = 0;
  while ((code = archive_read_next_header(reader.get(), &header)) == ARCHIVE_OK) {
    auto name = QString::fromUtf8(archive_entry_pathname_utf8(header));
    const bool dir = archive_entry_filetype(header) == AE_IFDIR;
    if (dir && name.endsWith('/'))
      name.chop(1);
    const auto normalized = name.normalized(QString::NormalizationForm_C);
    const auto key = raw.caseSensitiveConfig && (name.startsWith("game/config/") || name.startsWith(prefix + "minecraft/config/") ||
        name.startsWith(prefix + ".minecraft/config/")) ? normalized : normalized.toCaseFolded();
    require(!archive_entry_symlink(header) && !archive_entry_hardlink(header) &&
                archive_entry_is_encrypted(header) == 0 &&
                (dir || archive_entry_filetype(header) == AE_IFREG) && safeRelative(name) &&
                !seen.contains(key) && seen.size() < maxEntries + 2,
            QCoreApplication::translate("GameInstance", "ZIP 包含链接、重复路径、加密条目或不支持的文件。"));
    seen.insert(key);
    if (dir)
      continue;
    // 原版存档打包时常带有旧的 session.lock。和文件夹导入一样，
    // 不把会话文件或已知私密文件解压到本机，也不据此判断游戏是否在运行。
    if (world && !included(name, true))
      continue;
    const bool config = prism && name == prefix + "instance.cfg";
    const bool metadata = config || (!world && name == index);
    if (prism && !metadata) {
      if (!name.startsWith(prefix))
        continue;
      name.remove(0, prefix.size());
      const auto top = name.section('/', 0, 0);
      if (top == "minecraft" || top == ".minecraft") {
        require(prismRoot.isEmpty() || prismRoot == top, QCoreApplication::translate("GameInstance", "Prism 游戏目录不唯一。"));
        prismRoot = top;
        name = name.section('/', 1);
        if (name.startsWith("zml/") || !included(name, false))
          continue;
        name = prismPath(name);
      } else if (prismComponentFile(name)) {
        require(name.count('/') == 1 && included(name, true),
                QCoreApplication::translate("GameInstance", "自定义组件目录仅支持非私密的直接子文件。"));
      } else {
        continue;
      }
    } else if (!world && !metadata) {
      require(name.startsWith("game/"), QCoreApplication::translate("GameInstance", "ZIP 不符合 ZML 备份格式。"));
      name.remove(0, 5);
      require(included(name, false) && !localMetadata(name),
              QCoreApplication::translate("GameInstance", "不允许覆盖启动器配置或共享目录：%1").arg(name));
    }
    const auto remaining = metadata ? (prism ? 1024 * 1024 : maxManifest) : maxBytes - raw.bytes;
    const auto declared = archive_entry_size(header);
    require(!archive_entry_size_is_set(header) || (declared >= 0 && declared <= remaining),
            QCoreApplication::translate("GameInstance", "ZIP 声明的文件大小超出限制。"));
    // 解压时始终使用内部编号，不把 ZIP 中的路径交给文件系统。
    const auto item = extract(reader.get(), remaining, output.filePath(QString::number(seen.size())),
                              config ? &settings : metadata ? &document : nullptr);
    require(!archive_entry_size_is_set(header) || declared == item.size,
            QCoreApplication::translate("GameInstance", "ZIP 文件长度不符。"));
    if (!metadata)
      raw.add(name, item);
  }
  require(code == ARCHIVE_EOF && archive_read_close(reader.get()) == ARCHIVE_OK,
          QCoreApplication::translate("GameInstance", "ZIP 未正常结束。"));
  if (world)
    return unpackWorld(raw);
  if (prism) {
    raw.kind = "prism";
    parsePrism(raw, parseObject(document));
    parsePrismSettings(raw, settings);
    return raw;
  }
  auto tree = parseManifest(document, false);
  require(tree.files == raw.files, QCoreApplication::translate("GameInstance", "备份文件清单、大小或 SHA-256 校验不符。"));
  tree.files = std::move(raw.files);
  return tree;
}

QList<Snapshot> readHistory(const Location &loc) {
  const auto dir = loc.history();
  QList<Snapshot> result;
  for (const auto &entry :
       dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks, QDir::Name | QDir::Reversed)) {
    if (link(entry) || entry.fileName() == "versions")
      continue;
    const QDir folder(entry.absoluteFilePath());
    try {
      if (entry.fileName().section('-', -1).size() == 64) {
        result.append(readLocalHeader(loc, folder.absolutePath()));
        continue;
      }
      const auto info = parseManifest(readSmall(folder.filePath(manifestName), maxManifest), true);
      if (info.instance == loc.name())
        result.append(
            {folder.absolutePath(), info.label, info.world, info.created, info.files.size(), info.bytes});
    } catch (const Failure &error) {
      // 损坏的清单不妨碍恢复其他历史版本，也不能让用户误以为历史已被删除。
      if (entry.fileName().section('-', -1).size() == 64 ||
          occupied(QFileInfo(folder.filePath(manifestName)))) {
        Snapshot broken;
        broken.path = entry.absoluteFilePath();
        broken.error = error.message;
        result.append(std::move(broken));
      }
    }
  }
  return result;
}
} // namespace zml::lifecycle::detail

namespace zml::lifecycle {
Result<bool> isInstanceImport(const QString &path) {
  return detail::run([&] {
    const QFileInfo file(path);
    if (file.isDir() || file.fileName() == "mmc-pack.json")
      return true;
    if (file.suffix().compare("json", Qt::CaseInsensitive) == 0)
      return false;
    const auto manifest = detail::findManifest(path, true);
    return manifest != "manifest.json" && manifest != "modrinth.index.json";
  });
}
} // namespace zml::lifecycle
