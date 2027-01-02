#include "File/HardLink.hpp"
#include "InstanceLifecycle_p.hpp"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QRegularExpression>
#include <QSet>
#include <algorithm>
#ifdef Q_OS_WIN
#include <io.h>
#include <windows.h>
#else
#include <cstdio>
#include <fcntl.h>
#endif

namespace zml::lifecycle::detail {
namespace {
const QStringList dataDirs{"mods",        "config",    "defaultconfigs",  "resourcepacks",
                           "shaderpacks", "saves",     "screenshots",     "kubejs",
                           "scripts",     "datapacks", "patchouli_books", "texturepacks"};
const QStringList dataFiles{"options.txt", "optionsof.txt", "optionsshaders.txt"};
const QStringList managedDirs{"zml/disabled-mods", "zml/disabled-resources/resourcepacks",
                              "zml/disabled-resources/shaderpacks", "zml/disabled-resources/saves",
                              "zml/map-archives"};
const QStringList versionFields{"minecraftVersion",  "forgeVersion", "neoforgeVersion",
                                "fabricVersion",     "quiltVersion", "optifineVersion",
                                "liteloaderVersion", "riftVersion",  "cleanroomLoaderVersion", "mmcPatchHash"};
const auto allEntries = QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System;

bool sameName(const QString &a, const QString &b) {
  return a.normalized(QString::NormalizationForm_C).toCaseFolded() ==
         b.normalized(QString::NormalizationForm_C).toCaseFolded();
}

void requireFree(const QDir &parent, const QString &name) {
  checkDirectory(parent, true);
  for (const auto &other : parent.entryList(allEntries))
    require(!sameName(name, other), QCoreApplication::translate("GameInstance", "已有同名文件或文件夹：%1").arg(name));
}

bool regular(const QFileInfo &file) {
  return file.isFile() && !link(file) && regularFileIdentity(file.filesystemFilePath()).has_value();
}

// Java 版以独占文件锁标记使用中的世界。旧的 session.lock 文件本身不代表正在运行。
void checkWorldLock(const QFileInfo &marker) {
  if (!occupied(marker))
    return;
  QFile file(marker.absoluteFilePath());
  require(regular(marker) && file.open(QIODevice::ReadOnly),
          QCoreApplication::translate("GameInstance", "无法检查存档是否正在使用：%1").arg(marker.absolutePath()));
#ifdef Q_OS_WIN
  OVERLAPPED offset{};
  auto handle = reinterpret_cast<HANDLE>(_get_osfhandle(file.handle()));
  const bool available =
      LockFileEx(handle, LOCKFILE_FAIL_IMMEDIATELY | LOCKFILE_EXCLUSIVE_LOCK, 0, 1, 0, &offset);
  if (available)
    UnlockFileEx(handle, 0, 1, 0, &offset);
#else
  struct flock request{};
  request.l_type = F_WRLCK;
  request.l_whence = SEEK_SET;
  const bool available = ::fcntl(file.handle(), F_GETLK, &request) == 0 && request.l_type == F_UNLCK;
#endif
  require(available, QCoreApplication::translate("GameInstance", "存档可能正在使用中，请先关闭游戏：%1").arg(marker.absolutePath()));
}

void checkRoot(const QDir &root) {
  checkDirectory(root);
  for (const auto *part : {"instances", "versions", "zml"})
    checkDirectory(QDir(root.filePath(part)), true);
}

void addFile(Tree &tree, const QString &relative, const QFileInfo &source, bool hashes) {
  require(regular(source) && source.size() >= 0 && source.size() <= maxBytes - tree.bytes,
          QCoreApplication::translate("GameInstance", "文件不可用或超出备份大小限制：%1").arg(relative));
  tree.add(relative, {source.absoluteFilePath(), source.size(),
                      hashes ? digest(source.absoluteFilePath()) : QByteArray{}});
}

// 根据操作范围决定是否递归，始终避开启动器私有文件和共享目录。
void scan(Tree &tree, const QDir &base, const QString &relative, bool world, bool portable, bool prism,
          bool hashes, qsizetype &count, const QString &clientName = {}) {
  const QDir here(base.filePath(relative));
  checkDirectory(here);
  for (const auto &file : here.entryInfoList(allEntries, QDir::Name)) {
    require(++count <= maxEntries, QCoreApplication::translate("GameInstance", "目录条目过多。"));
    auto path = relative.isEmpty() ? file.fileName() : relative + '/' + file.fileName();
    require(safeRelative(path) && !link(file), QCoreApplication::translate("GameInstance", "拒绝链接或不安全的路径：%1").arg(path));
    if (file.fileName() == "session.lock")
      checkWorldLock(file);
    const bool allowed = tree.localSnapshot() ? snapshotPath(path, tree.kind, clientName, file.isDir())
                                              : included(path, world, portable, file.isDir());
    if (!allowed) {
      if (path != "session.lock")
        tree.excluded = true;
      continue;
    }
    if (file.isDir()) {
      scan(tree, base, path, world, portable, prism, hashes, count, clientName);
      continue;
    }
    if (prism)
      path = prismPath(path);
    addFile(tree, path, file, hashes);
  }
}

void scanInstance(Tree &tree, const QDir &game, bool portable, bool prism) {
  qsizetype count = 0;
  auto directories = dataDirs;
  if (!prism)
    directories << managedDirs;
  for (const auto &part : directories) {
    if (!included(part, false, portable, true))
      continue;
    checkParents(game, part);
    const QFileInfo dir(game.filePath(part));
    if (occupied(dir))
      scan(tree, game, part, false, portable, prism, true, count);
  }
  if (!portable) {
    auto files = dataFiles;
    if (!prism)
      files << "zml/mods.json" << "zml/modpack.json";
    for (const auto &path : files) {
      const QFileInfo file(game.filePath(path));
      if (occupied(file))
        addFile(tree, path, file, true);
    }
  }
}

// 早期的版本绑定实例可能没有 zml/version.json。只解析本地继承链中的版本标识，
// 不导入父目录内容或自定义启动参数。预览后更换版本 JSON 也会使计划失效。
void captureVersion(const Location &loc, Tree &tree, QJsonObject &config) {
  QDir directory = loc.game;
  QSet<QString> seen;
  for (;;) {
    const auto name = directory.dirName();
    require(seen.size() < 64 && !seen.contains(name), QCoreApplication::translate("GameInstance", "版本继承循环或层级过多。"));
    seen.insert(name);
    const auto bytes = readSmall(directory.filePath(name + ".json"), 16 * 1024 * 1024);
    tree.configHash += QCryptographicHash::hash(bytes, QCryptographicHash::Sha256);
    if (!config["minecraftVersion"].toString().isEmpty())
      return;
    const auto json = parseObject(bytes);
    if (!json.contains("inheritsFrom")) {
      config["minecraftVersion"] = json["id"].toString();
      return;
    }
    const auto parent = json["inheritsFrom"].toString();
    require(safeName(parent), QCoreApplication::translate("GameInstance", "版本继承目标无效。"));
    directory = QDir(loc.root.filePath("versions/" + parent));
    checkDirectory(directory, true);
    if (!directory.exists()) {
      config["minecraftVersion"] = parent;
      return;
    }
  }
}

const QHash<QString, QString> components{
    {"net.minecraft", "minecraftVersion"},        {"net.minecraftforge", "forgeVersion"},
    {"net.neoforged", "neoforgeVersion"},         {"net.fabricmc.fabric-loader", "fabricVersion"},
    {"org.quiltmc.quilt-loader", "quiltVersion"}, {"com.mumfrey.liteloader", "liteloaderVersion"}};
} // namespace

QString prismPath(const QString &relative) {
  if (relative.section('/', 0, -2) == "mods" && relative.endsWith(".jar.disabled", Qt::CaseInsensitive))
    return "zml/disabled-mods/" + relative.section('/', -1).chopped(9);
  return relative;
}

QJsonObject prismManifest(const QJsonObject &versions) {
  QJsonArray list;
  const auto mc = versions.value("minecraftVersion").toString();
  list.append(QJsonObject{{"uid", "net.minecraft"}, {"version", mc}, {"important", true}});
  for (auto it = versions.begin(); it != versions.end(); ++it) {
    if (it.key() == "minecraftVersion")
      continue;
    const auto uid = components.key(it.key());
    require(!uid.isEmpty(), QCoreApplication::translate("GameInstance", "此加载器无法导出为 Prism 实例，请使用 ZML 便携导出。"));
    if (it.key() == "fabricVersion" || it.key() == "quiltVersion")
      list.append(
          QJsonObject{{"uid", "net.fabricmc.intermediary"}, {"version", mc}, {"dependencyOnly", true}});
    list.append(QJsonObject{{"uid", uid}, {"version", it.value()}, {"important", true}});
  }
  return {{"formatVersion", 1}, {"components", list}};
}

void parsePrism(Tree &tree, const QJsonObject &doc) {
  require(doc["formatVersion"].toInt() == 1 && doc["components"].isArray(),
          QCoreApplication::translate("GameInstance", "仅支持 mmc-pack.json 格式 1。"));
  tree.prismDocument = doc;
  QSet<QString> seen;
  QJsonObject output;
  const bool complete = tree.files.contains("patches/net.minecraft.json");
  for (const auto &component : doc["components"].toArray()) {
    const auto object = component.toObject();
    const auto uid = object["uid"].toString();
    static const QRegularExpression validUid(R"(\A[a-zA-Z0-9_-]+(?:\.[a-zA-Z0-9_-]+)*\z)");
    const bool patch = tree.files.contains("patches/" + uid + ".json");
    require(uid.contains(validUid) && safeName(uid + ".json") && !seen.contains(uid) &&
                (!object.contains("disabled") || object["disabled"] == false) &&
                (!object.contains("custom") || object["custom"] == false || (patch && object["custom"] == true)),
            QCoreApplication::translate("GameInstance", "组件标识无效、重复、已禁用或缺少自定义补丁：%1").arg(uid));
    seen.insert(uid);
    if (complete) {
      require(patch, QCoreApplication::translate("GameInstance", "完整运行时必须包含每个组件的补丁。"));
      if (!components.contains(uid)) continue;
    } else if (patch) {
      require(!components.contains(uid) && uid != "org.lwjgl" && uid != "org.lwjgl3" &&
                  uid != "net.fabricmc.intermediary",
              QCoreApplication::translate("GameInstance", "无法将替换内置组件的补丁作为增量应用：%1").arg(uid));
      continue;
    }
    if (uid == "org.lwjgl" || uid == "org.lwjgl3" || uid == "net.fabricmc.intermediary")
      continue;
    const auto key = components.value(uid);
    const auto version = object["version"].toString();
    require(!key.isEmpty() && !version.isEmpty() && !output.contains(key) && !object["disabled"].toBool(),
            QCoreApplication::translate("GameInstance", "不支持自定义、禁用、重复或未锁定版本的组件：%1").arg(uid));
    output.insert(key, version);
  }
  const auto prefix = output.value("minecraftVersion").toString() + '-';
  const auto forge = output.value("forgeVersion").toString();
  if (forge.startsWith(prefix))
    output["forgeVersion"] = forge.mid(prefix.size());
  tree.versions = spec(output);
}

namespace {
bool immutablePath(const QString &path) {
  const auto parent = path.section('/', 0, -2);
  return ((parent == "mods" || parent == "zml/disabled-mods") &&
          path.endsWith(".jar", Qt::CaseInsensitive)) ||
         ((parent == "resourcepacks" || parent == "shaderpacks" ||
           parent == "zml/disabled-resources/resourcepacks" ||
           parent == "zml/disabled-resources/shaderpacks" ||
           (parent.startsWith("zml/map-archives/") && parent.count('/') == 2)) &&
          path.endsWith(".zip", Qt::CaseInsensitive));
}
} // namespace

bool link(const QFileInfo &file) { return file.isSymLink() || file.isJunction(); }
bool occupied(const QFileInfo &file) { return link(file) || file.exists(); }

bool safeName(const QString &name) {
  static const QRegularExpression invalid(
      QStringLiteral(R"rx([\x00-\x1f<>:"/\\|?*]|[. ]\z|\A(?:con|prn|aux|nul|com[1-9]|lpt[1-9])(?:\.|\z))rx"),
      QRegularExpression::CaseInsensitiveOption);
  return !name.isEmpty() && name.toUtf8().size() <= 255 && !name.contains(invalid) &&
         !name.contains(QChar::ReplacementCharacter);
}

bool safeRelative(const QString &relative) {
  if (relative.size() > 1024 || relative.count('/') > 48)
    return false;
  const auto parts = relative.split('/');
  return std::ranges::all_of(parts, safeName);
}

bool snapshotPath(const QString &path, const QString &kind, const QString &clientName, bool directory) {
  if (!safeRelative(path) || !included(path, true))
    return false;
  const auto first = path.section('/', 0, 0).toLower();
  if (first == "zml") {
    if (directory && (path == "zml" || path == "zml/disabled-resources"))
      return true;
    if (kind == versionKind &&
        (path.startsWith("zml/map-archives") || path.startsWith("zml/disabled-resources/saves")))
      return false;
    return included(path, false, false, directory);
  }
  if (kind == versionKind)
    return dataFiles.contains(path) || included(path, false, true, directory);
  if (kind != fullKind || first.startsWith('.') ||
      (!clientName.isEmpty() &&
       (sameName(first, clientName + ".json") || sameName(first, clientName + ".jar"))))
    return false;
  // 除共享依赖、启动器状态、缓存和诊断产物外，纳入外部程序创建的模组数据目录。
  static const QSet<QString> ignored{"assets",
                                     "libraries",
                                     "versions",
                                     "instances",
                                     "logs",
                                     "crash-reports",
                                     "natives",
                                     "runtime",
                                     "runtimes",
                                     "cache",
                                     "caches",
                                     "downloads",
                                     "temp",
                                     "tmp",
                                     "webcache",
                                     "launcher_log.txt",
                                     "launcher_settings.json",
                                     "launcher_msa_credentials.bin",
                                     "instance.cfg",
                                     "mmc-pack.json",
                                     "usercache.json",
                                     "usernamecache.json",
                                     "realms_persistence.json"};
  if (ignored.contains(first) || first.startsWith("hs_err_pid") || first.startsWith("replay_pid"))
    return false;
  static const QRegularExpression temporary(
      QStringLiteral(R"(\.(?:log(?:\.gz)?|tmp|part|lock|lck|dmp|hprof)\z)"),
      QRegularExpression::CaseInsensitiveOption);
  return !path.contains(temporary);
}

bool localMetadata(const QString &path) {
  return path == "zml/mods.json" || path == "zml/modpack.json" || path == "zml/map-archives" ||
         path.startsWith("zml/map-archives/");
}

bool included(const QString &path, bool world, bool portable, bool directory) {
  static const QRegularExpression privateName(
      QStringLiteral(
          R"((?:^|/)(?:\.git|\.ssh|\.aws|\.env(?:\.[^/]*)?|session\.lock|servers\.dat(?:_old)?|(?:launcher_accounts|launcher_profiles|launcher_msa_credentials|onlineProfiles|offlineProfiles|storageAccounts|accounts?|usercache|authentication|auth|oauth|passwords?|credentials?|secrets?|cookies?|tokens?|(?:client|refresh|access)[_-]?token|authlib-injector|assistant|servers)(?:\.(?:json[5c]?|dat|bin|db|sqlite3?|txt|toml|cfg|properties|ini|conf|ya?ml|xml)(?:\.(?:old|bak))?)?|[^/]*\.(?:pem|key|p12|pfx|keystore|keyring|keychain(?:-db)?|jks|kdbx))(?:/|$))"),
      QRegularExpression::CaseInsensitiveOption);
  if (path.contains(privateName))
    return false;
  if (world)
    return true;
  const auto first = path.section('/', 0, 0);
  if (first == "zml") {
    if (localMetadata(path))
      return !portable && (directory || path != "zml/map-archives");
    for (const auto &dir : managedDirs)
      if ((directory && path == dir) || path.startsWith(dir + '/'))
        return !portable || dir != "zml/disabled-resources/saves";
    return false;
  }
  if (dataDirs.contains(first))
    return (directory || path != first) && (!portable || (first != "saves" && first != "screenshots"));
  return !portable && dataFiles.contains(path);
}

void checkDirectory(const QDir &directory, bool optional) {
  const QFileInfo info(directory.absolutePath());
  require(!link(info) && ((optional && !info.exists()) || (info.isDir() && info.isReadable())),
          QCoreApplication::translate("GameInstance", "目录不可读或包含链接：%1").arg(info.absoluteFilePath()));
}

void checkParents(const QDir &base, const QString &relative) {
  require(safeRelative(relative), QCoreApplication::translate("GameInstance", "路径不安全：%1").arg(relative));
  checkDirectory(base);
  auto parent = base;
  const auto parts = relative.split('/');
  for (qsizetype i = 0; i + 1 < parts.size(); ++i) {
    parent = QDir(parent.filePath(parts[i]));
    checkDirectory(parent, true);
  }
}

Location locate(const QDir &game) {
  const QFileInfo entry(game.absolutePath());
  const auto parent = entry.dir();
  const bool version = parent.dirName() == "versions";
  require((version || parent.dirName() == "instances") && safeName(entry.fileName()),
          QCoreApplication::translate("GameInstance", "需要可管理的非托管实例目录。"));
  const auto root = QFileInfo(parent.absolutePath()).dir();
  checkRoot(root);
  checkDirectory(game);
  checkDirectory(QDir(game.filePath("zml")), true);
  const QFileInfo identifier(game.filePath(version ? entry.fileName() + ".json" : configName));
  require(regular(identifier), QCoreApplication::translate("GameInstance", "找不到有效的实例配置或版本文件。"));
  if (version) {
    const auto metadata = game.filePath("zml/version.json");
    if (occupied(QFileInfo(metadata))) {
      const auto managed = parseObject(readSmall(metadata)).value("managed");
      require(managed.isUndefined() || managed == false,
              QCoreApplication::translate("GameInstance", "托管版本或版本配置无效，不能修改。"));
    }
  }
  return {QDir(root.absolutePath()), QDir(game.absolutePath()), version};
}

Location newLocation(const QDir &root, const QString &name) {
  checkRoot(root);
  require(safeName(name) && name == name.trimmed() && !name.startsWith('.'),
          QCoreApplication::translate("GameInstance", "实例名称无效。"));
  for (const auto *part : {"instances", "versions"})
    requireFree(QDir(root.filePath(part)), name);
  const auto nodes = root.filePath("zml/instanceNodes.json");
  if (occupied(QFileInfo(nodes))) {
    const auto document = QJsonDocument::fromJson(readSmall(nodes, 16 * 1024 * 1024));
    require(document.isArray(), QCoreApplication::translate("GameInstance", "无法校验实例分组。"));
    for (const auto &item : document.array()) {
      const auto node = item.toObject();
      require(node["child"].isString() && node["parent"].isString() &&
                  !sameName(node["parent"].toString(), name) && !sameName(node["child"].toString(), name),
              QCoreApplication::translate("GameInstance", "实例名称与分组冲突或分组无效。"));
    }
  }
  return {QDir(root.absolutePath()), QDir(root.absoluteFilePath("instances/" + name)), false};
}

QDir Location::history() const {
  const auto key = QCryptographicHash::hash(root.relativeFilePath(game.absolutePath()).toUtf8(),
                                            QCryptographicHash::Sha256)
                       .toHex();
  const auto folder = "zml/snapshots/" + QString::fromLatin1(key);
  checkParents(root, folder + "/entry");
  return QDir(root.filePath(folder));
}

Reservation reserve(const QDir &game, Reservation existing) {
  if (existing) {
    require(existing->covers(game), QCoreApplication::translate("GameInstance", "实例锁与目标不匹配。"));
    return existing;
  }
  auto lock = InstanceModLock::acquire(game);
  if (!lock)
    throw Failure{lock.error()};
  return std::move(*lock);
}

QByteArray readSmall(const QString &path, qint64 maxSize) {
  QFile file(path);
  require(regular(QFileInfo(path)) && file.open(QIODevice::ReadOnly) && file.size() <= maxSize,
          QCoreApplication::translate("GameInstance", "文件不可读或过大：%1").arg(path));
  const auto bytes = file.read(maxSize + 1);
  require(bytes.size() <= maxSize && bytes.size() == file.size() && file.error() == QFile::NoError,
          QCoreApplication::translate("GameInstance", "读取文件失败：%1").arg(path));
  return bytes;
}

QJsonObject parseObject(const QByteArray &json) {
  const auto doc = QJsonDocument::fromJson(json);
  require(doc.isObject(), QCoreApplication::translate("GameInstance", "无效的 JSON 文件。"));
  return doc.object();
}

QJsonObject spec(const QJsonObject &input) {
  static const QRegularExpression valid(QStringLiteral(R"(\A[A-Za-z0-9_][A-Za-z0-9._+-]{0,127}\z)"));
  QJsonObject result;
  for (const auto &field : versionFields) {
    if (!input.contains(field))
      continue;
    const auto value = input[field].toString();
    require(input[field].isString() && (value.isEmpty() || (value.contains(valid) && safeName(value))),
            QCoreApplication::translate("GameInstance", "实例版本无效：%1").arg(field));
    if (field == "mmcPatchHash" && !value.isEmpty())
      require(value.size() == 64 && std::ranges::all_of(value, [](QChar c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
      }), QCoreApplication::translate("GameInstance", "MMC 补丁哈希无效。"));
    if (!value.isEmpty())
      result.insert(field, value);
  }
  require(result.contains("minecraftVersion") && result.size() - result.contains("mmcPatchHash") <= 2,
          QCoreApplication::translate("GameInstance", "缺少 Minecraft 版本或指定了多个加载器。"));
  return result;
}

QByteArray digest(const QString &path) {
  const QFileInfo source(path);
  QFile input(path);
  require(regular(source) && input.open(QIODevice::ReadOnly) && input.size() <= maxBytes,
          QCoreApplication::translate("GameInstance", "无法读取文件：%1").arg(path));
  QCryptographicHash hash(QCryptographicHash::Sha256);
  require(hash.addData(&input) && input.error() == QFile::NoError && input.pos() == source.size() &&
              QFileInfo(path).lastModified() == source.lastModified(),
          QCoreApplication::translate("GameInstance", "读取失败或文件正在改动：%1").arg(path));
  return hash.result().toHex();
}

void writeNew(const QString &path, const QByteArray &data) {
  QFile file(path);
  require(QDir().mkpath(QFileInfo(path).absolutePath()) &&
              file.open(QIODevice::WriteOnly | QIODevice::NewOnly) && file.write(data) == data.size() &&
              file.flush(),
          QCoreApplication::translate("GameInstance", "无法写入新文件：%1").arg(path));
}

void moveDirectory(const QString &from, const QString &to) {
#ifdef Q_OS_WIN
  const bool ok = ::MoveFileExW(QDir::toNativeSeparators(from).toStdWString().c_str(),
                                QDir::toNativeSeparators(to).toStdWString().c_str(), 0);
#else
  const bool ok = ::renameat2(AT_FDCWD, QFile::encodeName(from).constData(), AT_FDCWD,
                              QFile::encodeName(to).constData(), RENAME_NOREPLACE) == 0;
#endif
  require(ok, QCoreApplication::translate("GameInstance", "无法将文件夹移到目标位置。请检查写入权限、同名文件和文件系统：%1").arg(to));
}

void verifyWorldName(const Location &loc, const QString &name, bool mustExist) {
  require(safeName(name) && !name.startsWith('.') && name == name.trimmed(),
          QCoreApplication::translate("GameInstance", "存档文件夹名称无效。"));
  checkDirectory(loc.saves(), !mustExist);
  if (!mustExist) {
    requireFree(loc.saves(), name);
    checkParents(loc.game, "zml/disabled-resources/saves/" + name);
    requireFree(QDir(loc.game.filePath("zml/disabled-resources/saves")), name);
    return;
  }
  const QDir dir(loc.saves().filePath(name));
  checkDirectory(dir);
  require(regular(QFileInfo(dir.filePath("level.dat"))), QCoreApplication::translate("GameInstance", "找不到存档的 level.dat。"));
  checkWorldLock(QFileInfo(dir.filePath("session.lock")));
}

void Tree::add(const QString &relative, Entry entry) {
  require(safeRelative(relative) && files.size() < maxEntries && entry.size >= 0 &&
              entry.size <= maxBytes - bytes,
          QCoreApplication::translate("GameInstance", "路径、文件数量或大小超出限制。"));
  const auto parts = relative.split('/');
  QString prefix;
  for (qsizetype i = 0; i < parts.size(); ++i) {
    if (i)
      prefix += '/';
    prefix += parts[i];
    const auto normalized = prefix.normalized(QString::NormalizationForm_C);
    const auto folded = caseSensitiveConfig && prefix.startsWith("config/") ? normalized : normalized.toCaseFolded();
    const auto existing = spellings.constFind(folded);
    require(existing == spellings.cend() ||
                (*existing == prefix && i + 1 < parts.size() && !files.contains(prefix)),
            QCoreApplication::translate("GameInstance", "存在重名文件或目录冲突：%1").arg(relative));
    if (existing == spellings.cend())
      spellings.insert(folded, prefix);
  }
  bytes += entry.size;
  files.insert(relative, std::move(entry));
}

bool Tree::matches(const Tree &other) const {
  return prismDocument == other.prismDocument && files == other.files && versions == other.versions && configHash == other.configHash &&
         protectedPaths == other.protectedPaths && runtime == other.runtime &&
         runtimeHash == other.runtimeHash && jvmHash == other.jvmHash;
}

Tree scanWorld(const QDir &directory, bool withHashes) {
  checkDirectory(directory);
  require(regular(QFileInfo(directory.filePath("level.dat"))), QCoreApplication::translate("GameInstance", "存档目录缺少 level.dat。"));
  Tree result;
  qsizetype count = 0;
  scan(result, directory, {}, true, false, false, withHashes, count);
  if (withHashes)
    excludePrivateText(result);
  require(result.files.contains("level.dat") && result.files.value("level.dat").size > 0,
          QCoreApplication::translate("GameInstance", "存档缺少有效的 level.dat。"));
  result.world = directory.dirName();
  return result;
}

Tree capture(const Location &loc, const QString &world, bool portable, const QString &snapshotKind) {
  Tree result;
  if (!world.isEmpty()) {
    verifyWorldName(loc, world, true);
    result = scanWorld(QDir(loc.saves().filePath(world)));
  } else {
    const auto metadata = loc.game.filePath(loc.version ? "zml/version.json" : configName);
    QJsonObject config;
    if (occupied(QFileInfo(metadata))) {
      const auto bytes = readSmall(metadata);
      result.configHash = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256);
      config = parseObject(bytes);
    }
    if (loc.version)
      captureVersion(loc, result, config);
    result.versions = spec(config);
    result.caseSensitiveConfig = result.versions.contains("mmcPatchHash") && caseSensitiveDirectory(loc.root);
    if (snapshotKind == fullKind || snapshotKind == versionKind) {
      result.kind = snapshotKind;
      if (snapshotKind == versionKind) {
        const auto saves = loc.saves();
        checkDirectory(saves, true);
        for (const auto &item : saves.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden)) {
          require(!link(item), QCoreApplication::translate("GameInstance", "存档路径包含链接。"));
          checkWorldLock(QFileInfo(QDir(item.absoluteFilePath()).filePath("session.lock")));
        }
      }
      qsizetype count = 0;
      scan(result, loc.game, {}, false, false, false, true, count, loc.clientName());
      excludePrivateText(result);
      captureSettings(loc, result);
    } else {
      scanInstance(result, loc.game, portable, false);
      excludePrivateText(result);
    }
  }
  result.instance = loc.name();
  result.created = QDateTime::currentDateTimeUtc();
  return result;
}

bool caseSensitiveDirectory(const QDir &directory) {
  QTemporaryDir probe(directory.filePath(".zml-case-XXXXXX"));
  if (!probe.isValid()) return false;
  QFile lower(probe.filePath("a"));
  return lower.open(QIODevice::WriteOnly | QIODevice::NewOnly) && !QFileInfo::exists(probe.filePath("A"));
}

Tree readPrism(const QDir &directory, bool sensitive) {
  checkDirectory(directory);
  Tree tree;
  tree.caseSensitiveConfig = sensitive;
  for (const auto *part : {"patches", "jarmods", "libraries"}) {
    const QDir folder(directory.filePath(part));
    checkDirectory(folder, true);
    if (folder.exists())
      for (const auto &file : folder.entryInfoList(allEntries)) {
        const auto name = QString(part) + '/' + file.fileName();
        require(included(name, true), QCoreApplication::translate("GameInstance", "自定义组件目录包含私密文件。"));
        addFile(tree, name, file, true);
      }
  }
  const QDir hidden(directory.filePath(".minecraft"));
  const QDir visible(directory.filePath("minecraft"));
  checkDirectory(hidden, true);
  checkDirectory(visible, true);
  require(hidden.exists() != visible.exists() || (!hidden.exists() && !tree.files.isEmpty()),
          QCoreApplication::translate("GameInstance", "需要一个 .minecraft 或 minecraft 游戏目录。"));
  parsePrism(tree, parseObject(readSmall(directory.filePath("mmc-pack.json"))));
  const QFileInfo config(directory.filePath("instance.cfg"));
  if (occupied(config))
    parsePrismSettings(tree, readSmall(config.filePath()));
  tree.instance = directory.dirName();
  tree.kind = "prism";
  if (hidden.exists() || visible.exists())
    scanInstance(tree, hidden.exists() ? hidden : visible, false, true);
  excludePrivateText(tree);
  return tree;
}

void copyFiles(const QDir &root, const Tree &tree, const QStringList &names, const QDir &output,
               bool matchLibraryByContent) {
  // 本机复制只复用原有共享关系。外部迁入可按内容匹配，但硬链接源始终来自共享资源库。
  const QDir library(root.filePath(".modlib"));
  QMultiHash<QString, QFileInfo> entries;
  static const QRegularExpression key(QStringLiteral(R"(\A[a-zA-Z0-9_.-]+?--[0-9a-f]{64}--(.+)\z)"));
  if (tree.world.isEmpty() && std::ranges::any_of(names, immutablePath)) {
    checkDirectory(library, true);
    for (const auto &item : library.entryInfoList(QDir::Files | QDir::NoSymLinks | QDir::Hidden)) {
      const auto match = key.match(item.fileName());
      if (match.hasMatch() && regular(item))
        entries.insert(match.captured(1), item);
    }
  }
  for (const auto &name : names) {
    const auto item = tree.files.value(name);
    const auto target = output.filePath(name);
    const QFileInfo dest(target);
    const QFileInfo source(item.source);
    require(regular(source) && source.size() == item.size && !occupied(dest) &&
                QDir().mkpath(dest.absolutePath()),
            QCoreApplication::translate("GameInstance", "文件已变化，或无法创建临时文件：%1").arg(name));
    bool linked = false;
    if (tree.world.isEmpty() && immutablePath(name)) {
      for (const auto &candidate : entries.values(dest.fileName())) {
        if (candidate.size() != item.size ||
            (item.modified >= 0 && candidate.lastModified().toMSecsSinceEpoch() != item.modified))
          continue;
        if (matchLibraryByContent
                ? digest(candidate.absoluteFilePath()) != item.sha256
                : isSameFile(source.filesystemFilePath(), candidate.filesystemFilePath()) != true)
          continue;
        const auto result = createHardLink(candidate.filesystemFilePath(), dest.filesystemFilePath());
        require(bool(result), QCoreApplication::translate("GameInstance", "无法复用共享资源：%1").arg(name));
        linked = true;
        break;
      }
    }
    if (!linked) {
      require(QFile::copy(item.source, target), QCoreApplication::translate("GameInstance", "无法复制文件：%1").arg(name));
      // 本地模组索引用大小和修改时间识别原始文件，副本保留时间但不共享 inode。
      QFile copy(target);
      if (copy.open(QIODevice::ReadWrite | QIODevice::ExistingOnly) || copy.open(QIODevice::ReadOnly))
        copy.setFileTime(item.modified >= 0 ? QDateTime::fromMSecsSinceEpoch(item.modified)
                                            : source.lastModified(),
                         QFileDevice::FileModificationTime);
    }
    require(digest(target) == item.sha256 &&
                (item.modified < 0 || QFileInfo(target).lastModified().toMSecsSinceEpoch() == item.modified),
            QCoreApplication::translate("GameInstance", "文件已改变或复制校验失败：%1").arg(name));
  }
}
} // namespace zml::lifecycle::detail
