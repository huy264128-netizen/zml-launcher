#include "ModLibrary/ModMetadata.hpp"
#include <QCoreApplication>

#include <QByteArray>
#include <QFile>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QSet>
#include <archive.h>
#include <archive_entry.h>
#include <memory>
#include <utility>

namespace {
constexpr qsizetype kMaxManifestBytes = 2 * 1024 * 1024;

int openArchiveFile(archive *handle, const QString &path) {
#ifdef Q_OS_WIN
  return archive_read_open_filename_w(handle, path.toStdWString().c_str(),
                                      65536);
#else
  return archive_read_open_filename(handle, QFile::encodeName(path).constData(),
                                    65536);
#endif
}

QString normalizeEntryPath(QString path) {
  path.replace('\\', '/');
  while (path.startsWith("./"))
    path.remove(0, 2);
  while (path.startsWith('/'))
    path.remove(0, 1);
  return path;
}

void addIcon(QStringList &paths, const QString &raw) {
  if (paths.size() >= 8 || raw.isEmpty() || raw.size() > 1024)
    return;
  const auto path = normalizeEntryPath(raw.trimmed());
  if (!path.isEmpty() && !path.contains(':') && !path.contains(QChar::Null) &&
      !path.split('/').contains("..") && !paths.contains(path))
    paths.append(path);
}

void addJsonIcons(QStringList &paths, const QJsonValue &icon) {
  if (icon.isString()) {
    addIcon(paths, icon.toString());
    return;
  }
  // 尺寸表优先选择足够高分屏使用的最小规格，其次从大到小尝试其余规格。
  QMap<QPair<bool, int>, QString> sizes;
  const auto entries = icon.toObject();
  for (auto it = entries.begin(); it != entries.end() && sizes.size() < 32; ++it) {
    const int size = it.key().toInt();
    if (size > 0 && it.value().isString())
      sizes.insert({size < 96, size < 96 ? -size : size}, it.value().toString());
  }
  for (const auto &path : std::as_const(sizes))
    addIcon(paths, path);
}

bool isPlaceholderVersion(const QString &version) {
  const auto trimmed = version.trimmed();
  return trimmed.isEmpty() ||
         (trimmed.startsWith("${") && trimmed.endsWith('}'));
}

QString parseManifestVersion(const QByteArray &bytes) {
  const QString text = QString::fromUtf8(bytes);
  const QStringList rawLines = text.split('\n');
  QStringList unfolded;
  for (QString line : rawLines) {
    if (line.endsWith('\r'))
      line.chop(1);
    if (line.startsWith(' ') && !unfolded.isEmpty())
      unfolded.last() += line.mid(1);
    else
      unfolded.append(line);
  }
  QString specification;
  for (const auto &line : unfolded) {
    if (line.isEmpty())
      break;
    const int colon = line.indexOf(':');
    if (colon <= 0)
      continue;
    const QString key = line.left(colon).trimmed();
    const QString val = line.mid(colon + 1).trimmed();
    if (key.compare("Implementation-Version", Qt::CaseInsensitive) == 0 &&
        !val.isEmpty())
      return val;
    if (key.compare("Specification-Version", Qt::CaseInsensitive) == 0)
      specification = val;
  }
  return specification;
}

void addModId(QStringList &ids, const QString &raw) {
  const QString id = normalizeModId(raw);
  if (!id.isEmpty() && !ids.contains(id))
    ids.append(id);
}

void mergeInfo(ModMetadata &target, const ModMetadata &incoming) {
  target.relations.append(incoming.relations);
  for (const auto &path : incoming.iconPaths)
    addIcon(target.iconPaths, path);
  for (const auto &id : incoming.modIds)
    addModId(target.modIds, id);
  if (target.loader.isEmpty() && !incoming.loader.isEmpty())
    target.loader = incoming.loader;
  if (target.displayName.isEmpty() && !incoming.displayName.isEmpty())
    target.displayName = incoming.displayName;
  if (isPlaceholderVersion(target.version) &&
      !isPlaceholderVersion(incoming.version))
    target.version = incoming.version;
  else if (target.version.isEmpty() && !incoming.version.isEmpty())
    target.version = incoming.version;
}

QString relationRange(const QJsonValue &value) {
  if (value.isString())
    return value.toString().left(96);
  QStringList values;
  for (const auto &entry : value.toArray()) {
    if (values.size() >= 4)
      break;
    if (entry.isString())
      values.append(entry.toString().left(48));
  }
  return values.join(" | ").left(96);
}

ModMetadata parseFabricJson(const QByteArray &bytes) {
  ModMetadata result;
  QJsonParseError err;
  const auto doc = QJsonDocument::fromJson(bytes, &err);
  if (err.error != QJsonParseError::NoError || !doc.isObject())
    return result;
  const auto obj = doc.object();
  addModId(result.modIds, obj.value("id").toString());
  for (const auto &item : obj.value("provides").toArray()) {
    if (item.isString())
      addModId(result.modIds, item.toString());
  }
  if (!result.modIds.isEmpty()) {
    result.loader = QStringLiteral("fabric");
    addJsonIcons(result.iconPaths, obj.value("icon"));
    result.displayName = obj.value("name").toString().trimmed();
    result.version = obj.value("version").toString().trimmed();
    for (const auto field :
         {"depends", "breaks", "conflicts", "recommends", "suggests"}) {
      const auto deps = obj.value(field).toObject();
      const auto kind = QByteArrayView(field) == "depends" ? "required"
                        : QByteArrayView(field) == "breaks" ||
                                QByteArrayView(field) == "conflicts"
                            ? "incompatible"
                            : "optional";
      for (auto it = deps.begin();
           it != deps.end() && result.relations.size() < 128; ++it)
        result.relations.append({it.key().left(96).toLower(), kind,
                                 relationRange(it.value()),
                                 QByteArrayView(field) == "conflicts"});
    }
  }
  return result;
}

ModMetadata parseQuiltJson(const QByteArray &bytes) {
  ModMetadata result;
  QJsonParseError err;
  const auto doc = QJsonDocument::fromJson(bytes, &err);
  if (err.error != QJsonParseError::NoError || !doc.isObject())
    return result;
  const auto loader = doc.object().value("quilt_loader").toObject();
  addModId(result.modIds, loader.value("id").toString());
  for (const auto &item : loader.value("provides").toArray()) {
    if (item.isString())
      addModId(result.modIds, item.toString());
    else if (item.isObject())
      addModId(result.modIds, item.toObject().value("id").toString());
  }
  if (!result.modIds.isEmpty()) {
    result.loader = QStringLiteral("quilt");
    addJsonIcons(result.iconPaths, loader.value("metadata").toObject().value("icon"));
    result.displayName =
        loader.value("metadata").toObject().value("name").toString().trimmed();
    result.version = loader.value("version").toString().trimmed();
    for (const auto field : {"depends", "breaks"}) {
      for (const auto &entry : loader.value(field).toArray()) {
        if (result.relations.size() >= 128)
          break;
        const auto value = entry.toObject();
        const auto id =
            entry.isString() ? entry.toString() : value["id"].toString();
        if (!id.isEmpty())
          result.relations.append({id.left(96).toLower(),
                                   QByteArrayView(field) == "breaks"
                                       ? "incompatible"
                                   : value["optional"].toBool() ? "optional"
                                                                : "required",
                                   relationRange(value["versions"])});
      }
    }
  }
  return result;
}

ModMetadata parseMcmodInfo(const QByteArray &bytes) {
  ModMetadata result;
  QJsonParseError err;
  const auto doc = QJsonDocument::fromJson(bytes, &err);
  if (err.error != QJsonParseError::NoError)
    return result;
  QJsonArray list;
  if (doc.isArray())
    list = doc.array();
  else if (doc.isObject())
    list = doc.object().value("modList").toArray();
  for (const auto &item : list) {
    if (!item.isObject())
      continue;
    const auto obj = item.toObject();
    addModId(result.modIds, obj.value("modid").toString());
    addIcon(result.iconPaths, obj.value("logoFile").toString());
    if (result.displayName.isEmpty())
      result.displayName = obj.value("name").toString().trimmed();
    if (result.version.isEmpty())
      result.version = obj.value("version").toString().trimmed();
  }
  if (!result.modIds.isEmpty())
    result.loader = QStringLiteral("legacy_forge");
  return result;
}

// 去除一行中的 TOML 注释（忽略位于单/双引号内的 '#'）。
QString stripTomlComment(const QString &line) {
  bool inSingle = false;
  bool inDouble = false;
  bool escaped = false;
  for (qsizetype i = 0; i < line.size(); ++i) {
    const QChar c = line.at(i);
    if (inDouble) {
      if (escaped)
        escaped = false;
      else if (c == '\\')
        escaped = true;
      else if (c == '"')
        inDouble = false;
    } else if (inSingle) {
      if (c == '\'')
        inSingle = false;
    } else {
      if (c == '"')
        inDouble = true;
      else if (c == '\'')
        inSingle = true;
      else if (c == '#')
        return line.left(i);
    }
  }
  return line;
}

QString parseTomlStringValue(const QString &raw) {
  const QString s = raw.trimmed();
  if (s.size() >= 2 && s.startsWith('\'') && s.endsWith('\''))
    return s.mid(1, s.size() - 2);
  if (s.size() >= 2 && s.startsWith('"') && s.endsWith('"')) {
    QString out;
    out.reserve(s.size() - 2);
    bool escaped = false;
    for (qsizetype i = 1; i + 1 < s.size(); ++i) {
      const QChar c = s.at(i);
      if (escaped) {
        if (c == 'n')
          out.append('\n');
        else if (c == 't')
          out.append('\t');
        else if (c == 'r')
          out.append('\r');
        else
          out.append(c);
        escaped = false;
      } else if (c == '\\') {
        escaped = true;
      } else {
        out.append(c);
      }
    }
    return out;
  }
  return {};
}

// 依赖段的 modId 只记录为关系，不作为此 JAR 提供的模组。
ModMetadata parseModsToml(const QByteArray &bytes, const QString &loaderName) {
  ModMetadata result;
  const QString text = QString::fromUtf8(bytes);
  const QStringList lines = text.split('\n');
  bool inModsSection = false;
  ModRelation *dependency = nullptr;
  QString multilineQuote; // "\"\"\"" 或 "'''"

  for (QString line : lines) {
    if (line.endsWith('\r'))
      line.chop(1);

    if (!multilineQuote.isEmpty()) {
      const qsizetype closeIdx = line.indexOf(multilineQuote);
      if (closeIdx >= 0)
        multilineQuote.clear();
      continue;
    }

    const QString cleaned = stripTomlComment(line).trimmed();
    if (cleaned.isEmpty())
      continue;

    if (cleaned.startsWith("[[") && cleaned.endsWith("]]")) {
      const QString section =
          cleaned.mid(2, cleaned.size() - 4).trimmed().toLower();
      inModsSection = (section == "mods");
      dependency = nullptr;
      if (section.startsWith("dependencies.") &&
          result.relations.size() < 128) {
        result.relations.append(ModRelation{{}, "unknown", {}});
        dependency = &result.relations.last();
      }
      continue;
    }
    if (cleaned.startsWith('[') && cleaned.endsWith(']')) {
      inModsSection = false;
      dependency = nullptr;
      continue;
    }

    const qsizetype eq = cleaned.indexOf('=');
    if (eq <= 0)
      continue;
    const QString key = cleaned.left(eq).trimmed();
    const QString value = cleaned.mid(eq + 1).trimmed();

    // 处理三引号多行字符串的起始（跨多行描述可能包含 '[' 或 'modId ='）。
    if (value.startsWith("\"\"\"") || value.startsWith("'''")) {
      const QString delim = value.left(3);
      if (value.indexOf(delim, 3) < 0)
        multilineQuote = delim;
      continue;
    }

    if (dependency) {
      const auto parsed = parseTomlStringValue(value).left(96);
      if (key == "side" && parsed == "SERVER")
        dependency->warningOnly = true;
      else if (key == "modId")
        dependency->id = parsed.toLower();
      else if (key == "versionRange")
        dependency->versionRange = parsed;
      else if (key == "mandatory" && (value == "true" || value == "false"))
        dependency->kind = value == "true" ? "required" : "optional";
      else if (key == "type" && (parsed == "required" || parsed == "optional" ||
                                 parsed == "incompatible"))
        dependency->kind = parsed;
      continue;
    }
    if (!inModsSection)
      continue;

    const QString parsed = parseTomlStringValue(value);
    if (parsed.isEmpty())
      continue;
    if (key == "modId")
      addModId(result.modIds, parsed);
    else if (key == "logoFile")
      addIcon(result.iconPaths, parsed);
    else if (key == "displayName" && result.displayName.isEmpty())
      result.displayName = parsed.trimmed();
    else if (key == "version" && result.version.isEmpty())
      result.version = parsed.trimmed();
  }

  result.relations.removeIf(
      [](const ModRelation &item) { return item.id.isEmpty(); });
  if (!result.modIds.isEmpty())
    result.loader = loaderName;
  return result;
}
} // namespace

QString normalizeModId(const QString &id) {
  const QString normalized = id.trimmed().toLower();
  if (normalized.isEmpty())
    return {};
  static const QSet<QString> builtins{
      QStringLiteral("minecraft"),    QStringLiteral("java"),
      QStringLiteral("forge"),        QStringLiteral("neoforge"),
      QStringLiteral("fabricloader"), QStringLiteral("quilt_loader"),
      QStringLiteral("fml"),          QStringLiteral("mcp")};
  if (builtins.contains(normalized))
    return {};
  return normalized;
}

std::expected<ModMetadata, QString> readModMetadata(const QString &jarPath,
                                                    bool allowUnknown) {
  std::unique_ptr<archive, decltype(&archive_read_free)> reader(
      archive_read_new(), &archive_read_free);
  if (!reader)
    return std::unexpected(QCoreApplication::translate("ModLibrary", "无法读取模组压缩包。"));
  archive_read_support_format_zip(reader.get());
  if (openArchiveFile(reader.get(), jarPath) != ARCHIVE_OK) {
    return std::unexpected(
        QString::fromUtf8(archive_error_string(reader.get())));
  }

  QHash<QString, QByteArray> manifests;
  static const QSet<QString> wanted{
      QStringLiteral("fabric.mod.json"),
      QStringLiteral("quilt.mod.json"),
      QStringLiteral("META-INF/neoforge.mods.toml"),
      QStringLiteral("META-INF/mods.toml"),
      QStringLiteral("mcmod.info"),
      QStringLiteral("META-INF/MANIFEST.MF")};

  archive_entry *entry = nullptr;
  int status = ARCHIVE_OK;
  while ((status = archive_read_next_header(reader.get(), &entry)) ==
         ARCHIVE_OK) {
    const char *rawName = archive_entry_pathname(entry);
    const QString name =
        rawName ? normalizeEntryPath(QString::fromUtf8(rawName)) : QString{};
    if (!wanted.contains(name)) {
      if (archive_read_data_skip(reader.get()) != ARCHIVE_OK)
        break;
      continue;
    }
    QByteArray data;
    char buffer[16384];
    la_ssize_t n = 0;
    while ((n = archive_read_data(reader.get(), buffer, sizeof(buffer))) > 0) {
      if (data.size() + n > kMaxManifestBytes) {
        data.clear();
        break;
      }
      data.append(buffer, static_cast<qsizetype>(n));
    }
    if (!data.isEmpty())
      manifests.insert(name, std::move(data));
  }

  if (status != ARCHIVE_EOF && (allowUnknown || manifests.isEmpty())) {
    return std::unexpected(
        QString::fromUtf8(archive_error_string(reader.get())));
  }

  auto result = parseModManifests(manifests);
  if (!allowUnknown && result.modIds.isEmpty()) {
    return std::unexpected(
        QCoreApplication::translate("ModLibrary",
                                    "在 %1 中未找到可识别的模组说明文件。")
            .arg(jarPath));
  }
  return result;
}

ModMetadata parseModManifests(const QHash<QString, QByteArray> &manifests) {
  ModMetadata result;
  if (manifests.contains(QStringLiteral("META-INF/neoforge.mods.toml"))) {
    mergeInfo(result,
              parseModsToml(
                  manifests.value(QStringLiteral("META-INF/neoforge.mods.toml")),
                  QStringLiteral("neoforge")));
  }
  if (manifests.contains(QStringLiteral("fabric.mod.json"))) {
    mergeInfo(result,
              parseFabricJson(manifests.value(QStringLiteral("fabric.mod.json"))));
  }
  if (manifests.contains(QStringLiteral("quilt.mod.json"))) {
    mergeInfo(result,
              parseQuiltJson(manifests.value(QStringLiteral("quilt.mod.json"))));
  }
  if (manifests.contains(QStringLiteral("META-INF/mods.toml"))) {
    mergeInfo(result,
              parseModsToml(manifests.value(QStringLiteral("META-INF/mods.toml")),
                            QStringLiteral("forge")));
  }
  if (manifests.contains(QStringLiteral("mcmod.info"))) {
    mergeInfo(result,
              parseMcmodInfo(manifests.value(QStringLiteral("mcmod.info"))));
  }

  if (isPlaceholderVersion(result.version) &&
      manifests.contains(QStringLiteral("META-INF/MANIFEST.MF"))) {
    const QString manifestVersion =
        parseManifestVersion(manifests.value(QStringLiteral("META-INF/MANIFEST.MF")));
    if (!manifestVersion.isEmpty())
      result.version = manifestVersion;
  }

  return result;
}

QList<QByteArray> readModIcons(const QString &jarPath) {
  const auto metadata = readModMetadata(jarPath, true);
  if (!metadata)
    return {};
  auto paths = metadata->iconPaths;
  if (!metadata->modIds.isEmpty() &&
      (metadata->loader == "fabric" || metadata->loader == "quilt"))
    addIcon(paths, QStringLiteral("assets/%1/icon.png").arg(metadata->modIds.first()));
  if (paths.isEmpty())
    return {};

  // ZIP 条目顺序不固定，图标可能位于清单之前。
  std::unique_ptr<archive, decltype(&archive_read_free)> reader(
      archive_read_new(), archive_read_free);
  auto *zip = reader.get();
  if (!zip || archive_read_support_format_zip(zip) != ARCHIVE_OK ||
      openArchiveFile(zip, jarPath) != ARCHIVE_OK)
    return {};

  QMap<int, QByteArray> found;
  qsizetype remaining = 2 * 1024 * 1024;
  archive_entry *entry = nullptr;
  while (remaining > 0 && found.size() < paths.size() &&
         archive_read_next_header(zip, &entry) == ARCHIVE_OK) {
    const auto *name = archive_entry_pathname_utf8(entry);
    if (!name || archive_entry_filetype(entry) != AE_IFREG ||
        archive_entry_is_encrypted(entry) || archive_entry_hardlink(entry) ||
        archive_entry_symlink(entry))
      continue;
    const int rank = paths.indexOf(normalizeEntryPath(QString::fromUtf8(name)));
    const auto size = archive_entry_size(entry);
    if (rank < 0 || found.contains(rank) || size <= 0 || size > remaining)
      continue;
    remaining -= size;
    QByteArray bytes(size, Qt::Uninitialized);
    char extra;
    if (archive_read_data(zip, bytes.data(), size) == size &&
        archive_read_data(zip, &extra, 1) == 0)
      found.insert(rank, std::move(bytes));
  }
  return found.values();
}
