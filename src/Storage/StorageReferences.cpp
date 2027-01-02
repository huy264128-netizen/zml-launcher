#include "StorageAudit_p.hpp"

#include <QCoreApplication>
#include <QDateTime>
#include <QJsonArray>
#include <QRegularExpression>
#include <QUuid>

namespace zml::storage::detail {
namespace {
const QStringList fields{"minecraftVersion",  "forgeVersion", "neoforgeVersion",
                         "fabricVersion",     "quiltVersion", "optifineVersion",
                         "liteloaderVersion", "riftVersion",  "cleanroomLoaderVersion", "mmcPatchHash"};

QByteArray cloudSpec(const QJsonObject &cloud) {
  QJsonObject converted;
  for (auto it = cloud.begin(); it != cloud.end(); ++it) {
    const QString field = it.key() == "mmcPatchHash" ? it.key() : it.key() == "cleanroom" ? "cleanroomLoaderVersion" : it.key() + "Version";
    require(fields.contains(field), QCoreApplication::translate("Storage", "本机同步副本的版本字段无法识别。"));
    converted.insert(field, it.value());
  }
  return spec(converted);
}

QString historyKey(const QString &relative) { return QString::fromLatin1(sha256(relative.toUtf8())); }
} // namespace

QByteArray spec(const QJsonObject &object) {
  QJsonObject normalized;
  for (const auto &field : fields) {
    if (!object.contains(field))
      continue;
    const auto value = object[field].toString();
    require(object[field].isString() && (value.isEmpty() || safeName(value)),
            QCoreApplication::translate("Storage", "版本要求字段无效：%1").arg(field));
    if (field == "mmcPatchHash" && !value.isEmpty())
      require(validHash(value), QCoreApplication::translate("GameInstance", "MMC 补丁哈希无效。"));
    if (!value.isEmpty())
      normalized.insert(field, value);
  }
  require(normalized.contains("minecraftVersion") && normalized.size() - normalized.contains("mmcPatchHash") <= 2,
          QCoreApplication::translate("Storage", "缺少 Minecraft 版本，或指定了多个加载器，无法判断需要保留哪个托管版本。"));
  return QJsonDocument(normalized).toJson(QJsonDocument::Compact);
}

// 可选清单缺席时，还须排除大小写不敏感文件系统、短文件名及扫描后出现的别名。
// 查到同名目录项却不在本轮清单中时只报告，不能当成没有引用。
bool Root::present(const QString &file) const {
  if (plan.entries.contains(file))
    return true;
  const QFileInfo info(file);
  require(!info.exists() && !info.isSymLink() && !info.isJunction(),
          QCoreApplication::translate("Storage", "目录项的拼写或内容已改变：%1").arg(file));
  return false;
}

QStringList Root::children(const QString &directory) const {
  QStringList paths;
  const auto &entries = std::as_const(plan.entries);
  if (!present(directory))
    return {};
  require(entries.value(directory).directory, QCoreApplication::translate("Storage", "目录类型无效：%1").arg(directory));
  const auto prefix = directory + '/';
  for (auto it = entries.lowerBound(prefix); it != entries.end() && it.key().startsWith(prefix); ++it) {
    if (it.key().indexOf('/', prefix.size()) < 0)
      paths << it.key();
  }
  return paths;
}

QStringList Root::files(const QString &directory) const {
  if (!present(directory))
    return {};
  (void)entry(directory, true);
  QStringList paths;
  const auto &entries = std::as_const(plan.entries);
  const auto prefix = directory + '/';
  for (auto it = entries.lowerBound(prefix); it != entries.end() && it.key().startsWith(prefix); ++it)
    if (!it->directory)
      paths << it.key();
  return paths;
}

const Stamp &Root::entry(const QString &file, bool directory) const {
  const auto it = plan.entries.constFind(file);
  require(it != plan.entries.cend() && it->directory == directory,
          QCoreApplication::translate("Storage", "缺少文件、目录或类型不符：%1").arg(file));
  return it.value();
}

QByteArray Root::read(const QString &file, qsizetype limit) {
  verifyParents(plan.entries, file);
  const auto &stamp = entry(file);
  require(stamp.links == 1, QCoreApplication::translate("Storage", "引用清单还存在其他硬链接：%1").arg(file));
  const auto bytes = readFile(file, stamp, stop, limit);
  const auto digest = sha256(bytes);
  require(!plan.hashes.contains(file) || plan.hashes.value(file) == digest,
          QCoreApplication::translate("Storage", "清单在扫描期间改变：%1").arg(file));
  plan.hashes.insert(file, digest);
  return bytes;
}

QJsonObject Root::json(const QString &file, qsizetype limit) {
  const auto doc = QJsonDocument::fromJson(read(file, limit));
  require(doc.isObject(), QCoreApplication::translate("Storage", "无法完整解析清单：%1").arg(file));
  return doc.object();
}

QByteArray Root::hash(const QString &file) {
  if (!plan.hashes.contains(file)) {
    verifyParents(plan.entries, file);
    plan.hashes.insert(file, readFile(file, entry(file), stop));
  }
  return plan.hashes.value(file);
}

void Root::recordLibrary(const QJsonObject &object) {
  if (!object.contains("libraryEntry"))
    return;
  const auto name = object["libraryEntry"].toString();
  require(object["libraryEntry"].isString() && (name.isEmpty() || safeName(name)),
          QCoreApplication::translate("Storage", "模组记录中有无效的共享资源标识。"));
  if (!name.isEmpty()) {
    (void)present(path(".modlib/" + name));
    libraries.insert(key(name));
  }
}

void Root::recordMods(const QString &file) {
  if (readIndexes.contains(file))
    return;
  const auto document = QJsonDocument::fromJson(read(file));
  require(document.isArray(), QCoreApplication::translate("Storage", "模组索引损坏：%1").arg(file));
  for (const auto &value : document.array()) {
    require(value.isObject(), QCoreApplication::translate("Storage", "模组索引内容不完整：%1").arg(file));
    recordLibrary(value.toObject());
  }
  readIndexes.insert(file);
}

void Root::versionLinks(const QJsonObject &doc, const QString &name) {
  require(safeName(doc["id"].toString()), QCoreApplication::translate("Storage", "版本标识无效：%1").arg(name));
  for (const auto *field : {"inheritsFrom", "jar"}) {
    if (!doc.contains(field))
      continue;
    const auto target = doc[field].toString();
    require(safeName(target) && (field == QLatin1StringView("jar") || key(target) != key(name)),
            QCoreApplication::translate("Storage", "版本的父级或客户端路径无效：%1").arg(name));
    // 展平后的加载器常带 jar=<自身>，不是外部引用。
    if (target != name) {
      (void)present(path("versions/" + target));
      namedVersions.insert(key(target));
    }
  }
}

void Root::instance(const QString &game, const QString &name, bool version, bool live) {
  checkCancel(stop);
  (void)entry(game, true);
  const auto relative = (version ? QStringLiteral("versions/") : QStringLiteral("instances/")) + name;
  historyKeys.insert(historyKey(relative));
  const auto zml = game + "/zml/";
  bool managed = false;
  if (version) {
    const auto client = game + '/' + name + ".json";
    versionLinks(json(client, 16 * 1024 * 1024), name);
    const auto metadata = zml + "version.json";
    if (present(metadata)) {
      const auto config = json(metadata, 64 * 1024);
      require(!config.contains("managed") || config["managed"].isBool(),
              QCoreApplication::translate("Storage", "版本托管标志无效：%1").arg(metadata));
      managed = config["managed"].toBool();
      if (!managed && !config["minecraftVersion"].toString().isEmpty())
        requirements.insert(spec(config));
      if (managed)
        (void)spec(config);
    }
    require(live || !managed, QCoreApplication::translate("Storage", "版本绑定实例被错误标记为托管版本：%1").arg(game));
  }
  const auto settings = zml + "config.json";
  if (!version || present(settings)) {
    const auto config = json(settings, 1024 * 1024);
    if (!version || !config["minecraftVersion"].toString().isEmpty())
      requirements.insert(spec(config));
  }
  if (live) {
    plan.games.insert(game);
    if (!managed && present(game + "/zml"))
      plan.locks.insert(zml + "cloud-sync.lock");
    require(children(zml + "natives").isEmpty(), QCoreApplication::translate("Storage", "启动时使用的临时目录仍被占用：%1").arg(game));
  }
  if (present(zml + "mods.json"))
    recordMods(zml + "mods.json");
  const auto undo = zml + "last-mod-update.json";
  if (present(undo)) {
    const auto receipt = json(undo);
    const auto changes = receipt["files"].toObject();
    require(receipt["schema"].toInt() == 1 && !changes.isEmpty(),
            QCoreApplication::translate("Storage", "无法识别上次更新的撤销记录：%1").arg(undo));
    for (auto it = changes.begin(); it != changes.end(); ++it) {
      const auto change = it.value().toObject();
      require(safeRelative(it.key()) && (change["before"].isObject() || change["after"].isObject()),
              QCoreApplication::translate("Storage", "撤销更新所需的路径或记录不完整：%1").arg(undo));
      recordLibrary(change["before"].toObject());
      recordLibrary(change["after"].toObject());
    }
  }

  // 云端历史没有本地完备引用。已收到的本机版本副本只增加保留项。
  const auto cloud = zml + "cloud-sync";
  if (present(cloud)) {
    const auto data = files(cloud);
    for (const auto &file : data) {
      const auto filename = QFileInfo(file).fileName();
      if ((filename.startsWith("received-") && filename.endsWith(".json")) ||
          file.endsWith("/cloud/instance.json"))
        requirements.insert(cloudSpec(json(file, 1024 * 1024)));
    }
    add(Kind::CloudHistory, cloud, State::ReportOnly, QCoreApplication::translate("Storage", "只统计本地同步副本。云端历史记录不会删除。"),
        data);
  }
}

void Root::collectReferences() {
  const auto zml = path("zml");
  (void)entry(zml, true);
  plan.locks << path("zml/.storage-management.lock") << path("zml/.instance-create.lock")
             << path("zml/install.lock");
  if (present(path(".modlib")))
    plan.locks.insert(path(".modlib/.lock"));
  for (const auto &rel : external.retainedPaths) {
    require(safeRelative(rel), QCoreApplication::translate("Storage", "外部保留路径无效。"));
    retained.insert(key(path(rel)));
  }
  for (const auto &version : external.versionRequirements)
    requirements.insert(spec(version));
  for (const auto &name : external.libraryEntries) {
    require(safeName(name), QCoreApplication::translate("Storage", "其他任务要求保留的共享资源标识无效。"));
    libraries.insert(key(name));
  }
  for (const auto &digest : external.snapshotHashes) {
    require(validHash(digest), QCoreApplication::translate("Storage", "其他任务要求保留的快照文件校验值无效。"));
    objects.insert(digest);
  }
  for (const auto &file : children(base)) {
    const auto name = QFileInfo(file).fileName();
    require(!name.startsWith(".zml-"), QCoreApplication::translate("Storage", "游戏目录中有需要检查的临时目录或恢复目录：%1").arg(file));
  }
  const QSet<QString> known{
      "snapshots",          "instance-trash", "pack-migrations", "instanceSelection.json",
      "instanceNodes.json", "downloads",      "cloud-sync"};
  for (const auto &file : children(zml)) {
    const auto name = QFileInfo(file).fileName();
    require(!name.startsWith(".instance-operation-") && !name.endsWith(".lock") &&
                (known.contains(name) ||
                 (plan.request.reserve && external.coveredMetadata.contains("zml/" + name))),
            QCoreApplication::translate("Storage", "存在活动锁、未完成的操作或未知保留策略：%1").arg(file));
  }

  const auto selection = path("zml/instanceSelection.json");
  if (present(selection)) {
    const auto selected = json(selection).value("selectedInstance");
    require(selected.isString(), QCoreApplication::translate("Storage", "无法读取实例选择。"));
    namedVersions.insert(key(selected.toString()));
  }
  const auto tree = path("zml/instanceNodes.json");
  if (present(tree)) {
    const auto nodes = QJsonDocument::fromJson(read(tree));
    require(nodes.isArray(), QCoreApplication::translate("Storage", "无法读取实例分组。"));
    for (const auto &node : nodes.array()) {
      require(node.isObject() && node.toObject()["child"].isString(), QCoreApplication::translate("Storage", "实例分组损坏。"));
      namedVersions.insert(key(node.toObject()["child"].toString()));
    }
  }
  for (const auto *folder : {"instances", "versions"}) {
    QSet<QString> spellings;
    for (const auto &game : children(path(folder))) {
      if (!plan.entries.value(game).directory)
        continue;
      const auto name = QFileInfo(game).fileName();
      require(!spellings.contains(key(name)), QCoreApplication::translate("Storage", "存在同名或大小写冲突的实例：%1").arg(name));
      spellings.insert(key(name));
      instance(game, name, QLatin1StringView(folder) == "versions", true);
    }
  }

  for (const auto &dir : children(path("zml/instance-trash"))) {
    const auto entryId = QFileInfo(dir).fileName();
    const auto record = json(dir + "/entry.json");
    const auto name = record["name"].toString();
    const bool version = record["versionAsInstance"].toBool();
    const bool history = present(dir + "/history");
    const auto identity = json(dir + "/game/zml/instance-id.json", 4096);
    const auto validId = [](const QString &id) {
      static const QRegularExpression compact(QStringLiteral(R"(\A[0-9a-f]{32}\z)"));
      return id.contains(compact) && id != QString(32, QLatin1Char('0'));
    };
    require(record["format"] == "zml-instance-trash" && record["version"].toInt() == 1 &&
                record.size() == 11 && validId(entryId) && record["id"] == entryId && safeName(name) &&
                !name.startsWith('.') && name == name.trimmed() && record["parent"].isString() &&
                record["wasSelected"].isBool() && record["versionAsInstance"].isBool() &&
                validId(record["instanceId"].toString()) && identity["format"] == "zml-instance-identity" &&
                identity["version"].toInt() == 1 && identity["id"] == record["instanceId"] &&
                QDateTime::fromString(record["deleted"].toString(), Qt::ISODateWithMs).isValid() &&
                children(dir).size() == (history ? 3 : 2) && record["purging"] == false &&
                record["hadHistory"].isBool() && record["hadHistory"].toBool() == history,
            QCoreApplication::translate("Storage", "回收站条目损坏或尚未处理完：%1").arg(dir));
    instance(dir + "/game", name, version, false);
    if (history)
      collectHistory(dir + "/history", (version ? "versions/" : "instances/") + name);
  }

  for (const auto &dir : children(path("zml/pack-migrations"))) {
    require(!QUuid::fromString(QFileInfo(dir).fileName()).isNull(),
            QCoreApplication::translate("Storage", "未知的整合包保留目录：%1").arg(dir));
    const auto games = children(dir + "/instances");
    require(!games.isEmpty(), QCoreApplication::translate("Storage", "用于撤销整合包更新的备份目录不完整：%1").arg(dir));
    for (const auto &game : games)
      instance(game, QFileInfo(game).fileName(), false, false);
  }

  for (const auto &history : children(path("zml/snapshots"))) {
    const auto id = QFileInfo(history).fileName();
    if (id == "objects")
      continue;
    require(validHash(id), QCoreApplication::translate("Storage", "未知的快照历史目录：%1").arg(history));
    historyKeys.insert(id);
    collectHistory(history);
  }
  for (const auto &id : std::as_const(historyKeys))
    plan.locks.insert(path("zml/.lifecycle-" + id + ".lock"));
  if (present(path("zml/cloud-sync")))
    add(Kind::CloudHistory, path("zml/cloud-sync"), State::ReportOnly,
        QCoreApplication::translate("Storage", "本机同步记录，保留全部历史。"), files(path("zml/cloud-sync")));
}
} // namespace zml::storage::detail
