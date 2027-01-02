#include "File/ResourceZip.hpp"
#include "ModLibrary/ModLibrary.hpp"
#include "PackExport_p.hpp"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>

namespace zml::packexport {
namespace {
constexpr auto entries = QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System;
constexpr qint64 maxText = 1024 * 1024;
constexpr qint64 maxPreview = 32 * maxText;
constexpr qint64 maxMetadata = 32 * maxText;

bool link(const QFileInfo &info) { return info.isSymLink() || info.isJunction(); }

bool directory(const QFileInfo &info) {
  return !link(info) && info.isDir() && info.isReadable() &&
         info.canonicalFilePath() == info.absoluteFilePath() &&
         directoryIdentity(info.filesystemFilePath()).has_value();
}

bool safePath(const QString &path) {
  static const QRegularExpression invisible(R"([\p{Cf}\p{Zl}\p{Zp}\x7f])");
  return ResourceZip::validPath(path) && path.size() <= 1000 && path.count('/') <= 24 &&
         !path.contains(invisible);
}

Result<QByteArray> readSmall(const QFileInfo &file, qint64 limit) {
  const auto identity = regularFileIdentity(file.filesystemFilePath());
  QFile input(file.absoluteFilePath());
  if (!identity || link(file) || file.canonicalFilePath() != file.absoluteFilePath() || file.size() < 0 ||
      file.size() > limit || !input.open(QIODevice::ReadOnly) || input.size() != file.size())
    return std::unexpected(QCoreApplication::translate("InstallVersion", "文件不可用、含链接或过大：%1").arg(file.fileName()));
  auto bytes = input.read(file.size() + 1);
  if (input.error() != QFile::NoError || bytes.size() != file.size() ||
      regularFileIdentity(file.filesystemFilePath()) != identity)
    return std::unexpected(QCoreApplication::translate("InstallVersion", "文件读取失败或已发生变化：%1").arg(file.fileName()));
  return bytes;
}

Result<QJsonDocument> metadata(const QDir &game, const QString &path, bool optional = false) {
  const QFileInfo info(game.filePath(path));
  if (optional && !info.exists() && !link(info))
    return QJsonDocument{};
  const auto bytes = readSmall(info, maxMetadata);
  if (!bytes)
    return std::unexpected(bytes.error());
  const auto doc = QJsonDocument::fromJson(*bytes);
  if (doc.isNull())
    return std::unexpected(QCoreApplication::translate("InstallVersion", "实例记录不是有效的 JSON：%1").arg(path));
  return doc;
}

Result<QJsonObject> dependencies(const QDir &game, bool version) {
  if (version) {
    const auto entry = metadata(game, game.dirName() + ".json");
    if (!entry || !entry->isObject() || entry->object()["id"] != game.dirName())
      return std::unexpected(QCoreApplication::translate("InstallVersion", "无法确认版本绑定实例的入口 JSON。"));
  }
  const auto config = metadata(game, version ? "zml/version.json" : "zml/config.json");
  if (!config || !config->isObject())
    return std::unexpected(QCoreApplication::translate("InstallVersion", "找不到有效的 ZML 实例配置，无法确认 Minecraft 和加载器版本。"));
  const auto fields = config->object();
  if (version && fields.contains("managed") && fields.value("managed") != false)
    return std::unexpected(QCoreApplication::translate("InstallVersion", "不能导出共享托管版本。"));
  for (const auto *key : {"mmcPatchHash", "optifineVersion", "liteloaderVersion", "riftVersion", "cleanroomLoaderVersion"})
    if (fields.contains(key) && fields.value(key) != "")
      return std::unexpected(QCoreApplication::translate("InstallVersion", "此加载器无法用标准 .mrpack 依赖表达：%1").arg(key));

  const QMap<QString, QString> supported{{"minecraftVersion", "minecraft"},
                                         {"forgeVersion", "forge"},
                                         {"neoforgeVersion", "neoforge"},
                                         {"fabricVersion", "fabric-loader"},
                                         {"quiltVersion", "quilt-loader"}};
  static const QRegularExpression exact(R"(\A[A-Za-z0-9][A-Za-z0-9._+-]{0,127}\z)");
  static const QRegularExpression digit("[0-9]");
  static const QRegularExpression range(R"((?:^|[._-])x(?:$|[._-])|(?:latest|recommended|stable))",
                                        QRegularExpression::CaseInsensitiveOption);
  QJsonObject result;
  for (auto it = supported.cbegin(); it != supported.cend(); ++it) {
    const auto value = fields.value(it.key());
    if (value.isUndefined() || value == "")
      continue;
    const auto number = value.toString();
    if (!number.contains(exact) || !number.contains(digit) || number.contains(range) ||
        number.endsWith('.') || number.endsWith('+') || number.contains(".."))
      return std::unexpected(QCoreApplication::translate("InstallVersion", "请指定具体版本号：%1").arg(it.value()));
    result.insert(it.value(), number);
  }
  if (!result.contains("minecraft") || result.size() > 2)
    return std::unexpected(QCoreApplication::translate("InstallVersion", "必须指定 Minecraft 版本，且最多使用一个加载器。"));
  return result;
}

struct Origins {
  QMap<QString, QJsonObject> mods;
  QSet<QString> disabled;
  QJsonObject imported;
  QString platform;
};

Result<Origins> origins(const QDir &game) {
  const auto mods = metadata(game, "zml/mods.json", true);
  const auto pack = metadata(game, "zml/modpack.json", true);
  if (!mods || !pack || (!mods->isNull() && !mods->isArray()) || (!pack->isNull() && !pack->isObject()))
    return std::unexpected(QCoreApplication::translate("InstallVersion", "模组或整合包来源记录不可读，请先检查实例。"));
  Origins result;
  for (const auto &value : mods->array()) {
    const auto item = value.toObject();
    const auto name = item.value("fileName").toString();
    if (item.value("enabled") == false) {
      result.disabled.insert("mods/" + name);
      continue;
    }
    if (!ResourceZip::validName(name) || result.mods.contains(name))
      return std::unexpected(QCoreApplication::translate("InstallVersion", "模组索引的文件名不安全或重复。"));
    result.mods.insert(name, item);
  }
  result.platform = pack->object()["source"].toString();
  result.imported = pack->object()["files"].toObject();
  if (!pack->isNull() && (!pack->object()["files"].isObject() ||
                          (result.platform != "modrinth" && result.platform != "curseforge")))
    return std::unexpected(QCoreApplication::translate("InstallVersion", "整合包来源记录无效，无法区分文件分发限制。"));
  return result;
}

Result<Artifact> inspect(const QFileInfo &file, const QString &path, const Origins &source,
                         const ModLibrary &library, std::stop_token cancel) {
  const auto identity = regularFileIdentity(file.filesystemFilePath());
  const auto links = hardLinkCount(file.filesystemFilePath());
  if (!identity || !links || link(file) || file.canonicalFilePath() != file.absoluteFilePath() ||
      file.size() <= 0 || file.size() > 4LL * 1024 * 1024 * 1024)
    return std::unexpected(QCoreApplication::translate("InstallVersion", "不是可读取的普通文件，含链接、为空或超过 4 GiB。"));
  const auto index = path.startsWith("mods/") ? source.mods.value(file.fileName()) : QJsonObject{};
  const auto imported = source.imported.value(path).toObject();
  const auto platform = index.value("sourceId").toString().toLower();
  const auto claimed = index.value("libraryEntry").toString();
  if (platform == "curseforge" || claimed.startsWith("curseforge--") ||
      (source.platform == "curseforge" && source.imported.contains(path))) {
    const auto &record = platform == "curseforge" ? index : imported;
    const auto project = record.value("projectId").toString();
    const auto release = record.value("releaseId").toString();
    static const QRegularExpression numeric(R"(\A[1-9][0-9]{0,9}\z)");
    if (project.contains(numeric) && release.contains(numeric)) {
      const auto reason = QCoreApplication::translate(
          "InstallVersion", "CurseForge 文件（项目 %1，文件 %2）不随包分发，请从原项目按许可安装。");
      return std::unexpected(reason.arg(project, release));
    }
    return std::unexpected(QCoreApplication::translate(
        "InstallVersion", "CurseForge 文件不随包分发，请从原项目按许可安装。"));
  }
  if (!platform.isEmpty() && platform != "modrinth" && platform != "local")
    return std::unexpected(QCoreApplication::translate("InstallVersion", "此来源不支持自动分发，请向原项目确认许可。"));

  const auto entry = library.linkedEntry(file.absoluteFilePath(), claimed);
  if (!entry || (*links > 1 && entry->isEmpty()))
    return std::unexpected(QCoreApplication::translate("InstallVersion", "共享资源库中的文件已被替换或含有无法识别的硬链接。"));
  if (!entry->isEmpty() && !entry->startsWith("modrinth--") && !entry->startsWith("local--"))
    return std::unexpected(QCoreApplication::translate("InstallVersion", "CurseForge 或其他受限共享资源库文件，请按原项目许可安装。"));

  Artifact item;
  item.path = path;
  item.size = file.size();
  if (platform == "modrinth") {
    item.project = index.value("projectId").toString();
    item.release = index.value("releaseId").toString();
    static const QRegularExpression base62(R"(\A[A-Za-z0-9]{1,32}\z)");
    if (!item.project.contains(base62) || !item.release.contains(base62) ||
        index.value("fileSize").toInteger(-1) != item.size ||
        (index.contains("lastModifiedMs") &&
         index.value("lastModifiedMs").toInteger(-1) != file.lastModified().toMSecsSinceEpoch()))
      return std::unexpected(QCoreApplication::translate("InstallVersion", "Modrinth 发布记录不完整或文件已改变，请先刷新模组索引。"));
    item.known = true;
  } else if (entry->startsWith("modrinth--")) {
    item.known = true;
  }

  QFile input(file.absoluteFilePath());
  if (!input.open(QIODevice::ReadOnly) || input.size() != item.size)
    return std::unexpected(QCoreApplication::translate("InstallVersion", "无法读取文件。"));
  QCryptographicHash sha1(QCryptographicHash::Sha1), sha512(QCryptographicHash::Sha512);
  QByteArray buffer(256 * 1024, Qt::Uninitialized);
  qint64 remaining = item.size;
  while (remaining > 0) {
    if (cancel.stop_requested())
      return cancelled();
    const auto count = input.read(buffer.data(), qMin<qint64>(buffer.size(), remaining));
    if (count <= 0)
      return std::unexpected(QCoreApplication::translate("InstallVersion", "读取文件失败。"));
    remaining -= count;
    const QByteArrayView block(buffer.constData(), count);
    sha1.addData(block);
    sha512.addData(block);
  }
  if (input.size() != item.size || regularFileIdentity(file.filesystemFilePath()) != identity)
    return std::unexpected(QCoreApplication::translate("InstallVersion", "文件在检查时发生了变化。"));
  item.sha1 = QString::fromLatin1(sha1.result().toHex());
  item.sha512 = QString::fromLatin1(sha512.result().toHex());
  // 原 mrpack 下载项必有 SHA-1；仅有 SHA-512 的 overrides 不能据此推断平台来源。
  if (source.platform == "modrinth" && !imported.value("sha1").toString().isEmpty()) {
    const auto strong = imported.value("sha512").toString().toLower();
    if (imported.value("size").toInteger(-1) != item.size ||
        imported.value("sha1").toString().toLower() != item.sha1 ||
        (!strong.isEmpty() && strong != item.sha512))
      return std::unexpected(QCoreApplication::translate("InstallVersion", "文件已偏离导入时的清单，请检查本地修改。"));
    item.known = true;
  }
  return item;
}

bool privatePath(const QString &path) {
  static const QRegularExpression sensitive(
      R"((?:^|/)(?:\.|(?:zml|saves?|logs?|screenshots?|backups?|servers?|auth|login|msal|cache|keys?)(?:[./_-]|$)|options[^/]*\.|usercache|usernamecache)|account|profile|session|oauth|authlib|authenticat|password|passwd|token|credential|secret|cookie|keychain|keyring|(?:api|private|access)[_-]?key|webhook|\.log\.|(?:^|/)[^/]*\.(?:bak|old|key|pem|exe|jar|zip)\.)",
      QRegularExpression::CaseInsensitiveOption);
  return path.contains(sensitive);
}

bool safeText(const QByteArray &bytes) {
  if (bytes.isEmpty() || !bytes.isValidUtf8())
    return false;
  static const QRegularExpression sensitive(
      R"priv([\x00-\x08\x0b\x0c\x0e-\x1f\x7f]|\p{Cf}|\\u[0-9a-f]{4}|password|passphrase|passwd|secret|token|credentials?|cookies?|api[\s_-]?key|private[\s_-]?key|access[\s_-]?key|auth(?:orization|entication)?["'\s]*[:=]|bearer\s+|webhook|-----BEGIN|://|(?:^|[ "'=])(?:/[Hh]ome/|/Users/|[A-Z]:[\\/])|(?:user(?:name|id)?|uuid|email|server(?:ip|address)?|proxy|account|session|key|client[_-]?id|device[_-]?id|login|pass|pwd)["'\s]*[:=]|@)priv",
      QRegularExpression::CaseInsensitiveOption);
  return !QString::fromUtf8(bytes).contains(sensitive) && !bytes.contains("PK\x03\x04");
}

struct Scanner {
  Snapshot result;
  QSet<QString> spellings;
  qsizetype count = 0;
  qint64 textBytes = 0;
  std::stop_token cancel;

  Result<void> addPath(const QString &path) {
    if (cancel.stop_requested())
      return cancelled();
    if (++count > 20000)
      return std::unexpected(QCoreApplication::translate("InstallVersion", "导出范围内的目录条目超过 20000 个。"));
    const auto key = path.normalized(QString::NormalizationForm_C).toCaseFolded();
    if (!safePath(path) || spellings.contains(key))
      return std::unexpected(QCoreApplication::translate("InstallVersion", "存在不安全、过长或大小写冲突的文件路径。"));
    spellings.insert(key);
    return {};
  }

  Result<void> configs(const QDir &dir, const QString &prefix) {
    static const QSet<QString> formats{"cfg",  "conf",  "properties", "toml", "ini",
                                       "json", "json5", "jsonc",      "yml",  "yaml"};
    for (const auto &file : dir.entryInfoList(entries, QDir::Name)) {
      const auto path = prefix + '/' + file.fileName();
      if (auto check = addPath(path); !check)
        return check;
      if (link(file) || file.isHidden() || privatePath(path)) {
        result.excluded.append({path, QCoreApplication::translate("InstallVersion", "隐藏项、链接或隐私相关路径。")});
      } else if (file.isDir()) {
        if (!directory(file))
          return std::unexpected(QCoreApplication::translate("InstallVersion", "配置目录不可读或已被替换：%1").arg(path));
        if (auto next = configs(QDir(file.absoluteFilePath()), path); !next)
          return next;
      } else if (!formats.contains(file.suffix().toLower()) || !file.isFile() ||
                 hardLinkCount(file.filesystemFilePath()) != 1 || file.size() > maxText) {
        result.excluded.append({path, QCoreApplication::translate("InstallVersion", "只允许不含硬链接、至多 1 MiB 的文本配置。")});
      } else {
        const auto bytes = readSmall(file, maxText);
        if (!bytes || !safeText(*bytes)) {
          result.excluded.append({path, QCoreApplication::translate("InstallVersion", "无法确认是安全文本，可能含凭据或本机信息。")});
          continue;
        }
        if ((textBytes += bytes->size()) > maxPreview)
          return std::unexpected(QCoreApplication::translate("InstallVersion", "待预览的文本配置合计超过 32 MiB。"));
        result.candidates.append({path, *bytes});
      }
    }
    return {};
  }
};
} // namespace

Result<Snapshot> scan(const QDir &game, std::stop_token cancel) {
  if (cancel.stop_requested())
    return cancelled();
  const QFileInfo here(game.absolutePath());
  const auto parent = here.dir();
  const auto root = QFileInfo(parent.absolutePath()).dir();
  const bool version = parent.dirName() == "versions";
  if ((!version && parent.dirName() != "instances") || !safePath(game.dirName()) || !directory(here) ||
      !directory(QFileInfo(parent.path())) || !directory(QFileInfo(root.path())) ||
      !directory(QFileInfo(game.filePath("zml"))))
    return std::unexpected(QCoreApplication::translate("InstallVersion", "需要位于 instances 或 versions 下的有效实例，路径不能包含链接。"));
  const auto identity = directoryIdentity(here.filesystemFilePath());
  if (!identity)
    return std::unexpected(QCoreApplication::translate("InstallVersion", "无法确认实例目录身份。"));
  auto spec = dependencies(game, version);
  if (!spec)
    return std::unexpected(spec.error());
  const auto source = origins(game);
  if (!source)
    return std::unexpected(source.error());
  const ModLibrary library(root);
  Scanner scanner;
  scanner.cancel = cancel;
  auto &result = scanner.result;
  result.identity = *identity;
  result.dependencies = *spec;
  for (const auto &folder : QStringList{"mods", "resourcepacks", "shaderpacks", "config", "defaultconfigs"}) {
    const QFileInfo dir(game.filePath(folder));
    if (!dir.exists() && !link(dir))
      continue;
    if (!directory(dir))
      return std::unexpected(QCoreApplication::translate("InstallVersion", "目录不可读或包含链接：%1").arg(folder));
    if (folder == "config" || folder == "defaultconfigs") {
      if (auto found = scanner.configs(QDir(dir.absoluteFilePath()), folder); !found)
        return std::unexpected(found.error());
      continue;
    }
    const auto suffix = folder == "mods" ? ".jar" : ".zip";
    for (const auto &file : QDir(dir.absoluteFilePath()).entryInfoList(entries, QDir::Name)) {
      const auto path = folder + '/' + file.fileName();
      if (auto check = scanner.addPath(path); !check)
        return std::unexpected(check.error());
      if (file.fileName().endsWith(".disabled", Qt::CaseInsensitive) || file.isHidden() ||
          (folder == "shaderpacks" && path.endsWith(".txt", Qt::CaseInsensitive))) {
        result.excluded.append({path, QCoreApplication::translate("InstallVersion", "禁用项、隐藏项或本机设置。")});
        continue;
      }
      if (link(file) || !file.isFile() || !path.endsWith(suffix, Qt::CaseInsensitive)) {
        result.unresolved.append({path, QCoreApplication::translate("InstallVersion", "不支持链接、子目录或其他文件类型，请手动检查。")});
        continue;
      }
      auto item = inspect(file, path, *source, library, cancel);
      if (cancel.stop_requested())
        return cancelled();
      if (item)
        result.artifacts.append(std::move(*item));
      else
        result.unresolved.append({path, item.error()});
    }
  }
  // 清单或已启用索引仍然声明，但目录中已不存在的资源不能悄然消失。
  QSet<QString> expected;
  for (auto it = source->mods.cbegin(); it != source->mods.cend(); ++it)
    expected.insert("mods/" + it.key());
  for (auto it = source->imported.constBegin(); it != source->imported.constEnd(); ++it) {
    const auto &path = it.key();
    if ((path.startsWith("mods/") || path.startsWith("resourcepacks/") || path.startsWith("shaderpacks/")) &&
        safePath(path) && !source->disabled.contains(path))
      expected.insert(path);
  }
  if (expected.size() > 20000)
    return std::unexpected(QCoreApplication::translate("InstallVersion", "来源记录中的文件数超出导出限制。"));
  auto paths = expected.values();
  paths.sort();
  for (const auto &path : paths) {
    const auto key = path.normalized(QString::NormalizationForm_C).toCaseFolded();
    if (!scanner.spellings.contains(key) && !scanner.spellings.contains(key + ".disabled"))
      result.unresolved.append({path, QCoreApplication::translate("InstallVersion", "来源记录中的文件缺失，请检查实例或刷新索引。")});
  }
  for (const auto &folder :
       QStringList{"kubejs", "scripts", "datapacks", "patchouli_books", "texturepacks"}) {
    const QFileInfo info(game.filePath(folder));
    if (info.exists() || link(info))
      result.unresolved.append({folder, QCoreApplication::translate("InstallVersion", "此目录不在自动导出范围，请核对依赖和分发许可。")});
  }
  if (cancel.stop_requested())
    return cancelled();
  return std::move(result);
}
} // namespace zml::packexport
