#include "StorageAudit_p.hpp"

#include <QCoreApplication>
#include <QDateTime>
#include <QJsonArray>
#include <QRegularExpression>

namespace zml::storage::detail {
namespace {
constexpr auto maxBytes = 32LL * 1024 * 1024 * 1024;
constexpr int maxFiles = 200000;
const QStringList sections{"versions", "runtime", "files"};

void applyDelta(QJsonObject &state, const QJsonArray &patch) {
  QMap<QString, QJsonObject> parts;
  for (const auto &section : sections)
    parts.insert(section, state.take(section).toObject());
  QSet<QPair<QString, QString>> seen;
  for (const auto &value : patch) {
    const auto row = value.toArray();
    require(row.size() >= 3, QCoreApplication::translate("Storage", "快照的变更记录不完整。"));
    const auto op = row[0].toString();
    const auto section = row[1].toString();
    const auto field = row[2].toString();
    require((op == "+" || op == "~" || op == "-") && parts.contains(section) &&
                row.size() == (op == "-" ? 3 : 4) && !field.isEmpty() &&
                parts[section].contains(field) == (op != "+") && !seen.contains({section, field}),
            QCoreApplication::translate("Storage", "快照中的变更与原有文件或操作记录不符。"));
    seen.insert({section, field});
    if (op == "-")
      parts[section].remove(field);
    else
      parts[section].insert(field, row[3]);
  }
  for (const auto &section : sections)
    state.insert(section, parts.value(section));
}

void recordState(Root &root, const QJsonObject &state, const QJsonObject &doc) {
  const auto files = state["files"].toObject();
  require(state.size() == 3 && state["versions"].isObject() && state["runtime"].isObject() &&
              state["files"].isObject() && files.size() <= maxFiles &&
              files.size() == doc["files"].toInteger(-1) &&
              sha256(QJsonDocument(state).toJson(QJsonDocument::Compact)) ==
                  doc["stateHash"].toString().toLatin1(),
          QCoreApplication::translate("Storage", "按记录还原的快照内容与清单校验值不符。"));

  const auto versions = state["versions"].toObject();
  const auto requirement = spec(versions);
  require(requirement == QJsonDocument(versions).toJson(QJsonDocument::Compact),
          QCoreApplication::translate("Storage", "快照包含未知的版本要求。"));
  root.requirements.insert(requirement);

  qint64 bytes = 0;
  for (auto it = files.begin(); it != files.end(); ++it) {
    checkCancel(root.stop);
    const auto ref = it.value().toObject();
    const auto digest = ref["sha256"].toString();
    const auto size = ref["bytes"].toInteger(-1);
    require(safeRelative(it.key()) && validHash(digest) && size >= 0 && size <= maxBytes - bytes &&
                (!ref.contains("mod") || ref["mod"].isObject()),
            QCoreApplication::translate("Storage", "快照中有不安全的路径或损坏的内容记录。"));
    const auto file = root.path("zml/snapshots/objects/" + digest.first(2) + '/' + digest);
    const auto &stamp = root.entry(file);
    require(stamp.size == size && stamp.links == 1,
            QCoreApplication::translate("Storage", "快照文件缺失、大小不符或存在外部链接：%1").arg(file));
    bytes += size;
    if (root.countedObjects.contains(digest)) {
      root.plan.report.byRoot[root.base].snapshotReuseBytes += size;
      root.plan.report.total.snapshotReuseBytes += size;
    }
    root.countedObjects.insert(digest);
    root.objects.insert(digest);
    root.recordLibrary(ref["mod"].toObject());
    // 旧索引可能保留已禁用或暂时缺失的库键。只读取对应的索引对象，不遍历存档内容。
    if (it.key() == "zml/mods.json") {
      root.recordMods(file);
      require(root.hash(file) == digest.toLatin1(), QCoreApplication::translate("Storage", "快照中的模组索引校验失败。"));
    }
  }
  require(bytes == doc["bytes"].toInteger(-1), QCoreApplication::translate("Storage", "快照总大小与清单不符。"));
}

void legacy(Root &root, const QString &folder, const QJsonObject &doc, const QString &expected) {
  const auto name = doc["instance"].toString();
  const auto world = doc["world"].toString();
  require(doc["format"] == "zml-instance" && doc["version"].toInt() == 1 && doc["kind"] == "snapshot" &&
              safeName(name) && (world.isEmpty() || safeName(world)) && doc["files"].isArray() &&
              (expected.isEmpty() || expected.section('/', -1) == name),
          QCoreApplication::translate("Storage", "不能核对旧版快照：%1").arg(folder));
  const auto history = QFileInfo(folder).dir().dirName();
  const auto version = "versions/" + name;
  const bool forVersion =
      expected.isEmpty() ? sha256(version.toUtf8()) == history.toLatin1() : expected == version;
  require(forVersion || !expected.isEmpty() || sha256(("instances/" + name).toUtf8()) == history.toLatin1(),
          QCoreApplication::translate("Storage", "旧版快照的实例身份不符：%1").arg(folder));
  if (forVersion)
    root.namedVersions.insert(key(name));
  if (world.isEmpty())
    root.requirements.insert(spec(doc["versions"].toObject()));
  for (const auto &value : doc["files"].toArray()) {
    const auto item = value.toObject();
    const auto path = item["path"].toString();
    const auto digest = item["sha256"].toString();
    require(safeRelative(path) && validHash(digest), QCoreApplication::translate("Storage", "旧版快照的文件路径或摘要无效。"));
    const auto file = folder + "/game/" + path;
    require(root.entry(file).size == item["size"].toInteger(-1), QCoreApplication::translate("Storage", "旧版快照文件大小不符。"));
    if (world.isEmpty() && path == "zml/mods.json") {
      root.recordMods(file);
      require(root.hash(file) == digest.toLatin1(), QCoreApplication::translate("Storage", "旧版快照中的模组索引校验失败。"));
    }
  }
}
} // namespace

// 按目录顺序单次重建所有状态。只查看末尾差量会漏掉已从最新配置删除、但旧版本仍需的对象。
// 不依赖实例仍在列表内，回收站与已移走实例的历史同样保留。
void Root::collectHistory(const QString &directory, const QString &instance) {
  (void)entry(directory, true);
  QJsonObject state;
  QString parent;
  int sequence = 0;
  const auto visit = [&](const QString &folder, bool version) {
    checkCancel(stop);
    const auto id = QFileInfo(folder).fileName();
    require(!id.startsWith('.'), QCoreApplication::translate("Storage", "有未完成或未知的快照：%1").arg(folder));
    const auto file = folder + "/zml-instance.json";
    const auto doc = json(file);
    const auto identity = doc["instance"].toString();
    const auto subject = identity.split('/');
    const auto history = QFileInfo(directory).fileName();

    if (!version && doc["format"] == "zml-instance") {
      legacy(*this, folder, doc, instance);
      return;
    }
    const auto created = QDateTime::fromString(doc["created"].toString(), Qt::ISODateWithMs);
    const int index = version ? ++sequence : 0;
    const auto prefix = version ? QStringLiteral("%1").arg(index, 10, 10, QLatin1Char('0'))
                                : created.toUTC().toString("yyyyMMdd-HHmmss-zzz");
    const bool baseRecord = doc["baseline"].toBool();
    const bool restart = doc["restarted"].toBool();
    static const QSet<QString> sources{"manual", "before-restore", "update", "sync"};
    const auto summary = doc["summary"].toObject();
    require(
        sources.contains(doc["source"].toString()) && summary["added"].toInteger(-1) >= 0 &&
            summary["modified"].toInteger(-1) >= 0 && summary["removed"].toInteger(-1) >= 0 &&
            children(folder) == QStringList{file} && doc["format"] == "zml-local-snapshot" &&
            doc["version"].toInt() == 2 && created.isValid() &&
            (!doc.contains("restarted") || doc["restarted"].isBool()) && subject.size() == 2 &&
            (subject.first() == "instances" || subject.first() == "versions") && safeName(subject.last()) &&
            (instance.isEmpty() ? sha256(identity.toUtf8()) == history.toLatin1() : identity == instance) &&
            doc["kind"] == (version ? "configuration" : "full") && doc["sequence"].toInt(-1) == index &&
            id == prefix + '-' + QString::fromLatin1(hash(file)) && doc["baseline"].isBool() &&
            doc["parent"] == (version ? parent : QString{}) && (!restart || index > 1) &&
            baseRecord == (!version || restart || (index - 1) % 16 == 0) &&
            (baseRecord ? doc["state"].isObject() && !doc.contains("patch")
                        : doc["patch"].isArray() && !doc.contains("state")),
        QCoreApplication::translate("Storage", "无法核对快照编号、依赖的其他快照或初始备份：%1").arg(file));
    if (subject.first() == "versions")
      namedVersions.insert(key(subject.last()));
    if (!version) {
      recordState(*this, doc["state"].toObject(), doc);
      return;
    }

    if (baseRecord)
      state = doc["state"].toObject();
    else
      applyDelta(state, doc["patch"].toArray());
    recordState(*this, state, doc);
    parent = id;
  };
  for (const auto &folder : children(directory)) {
    if (QFileInfo(folder).fileName() == "versions") {
      for (const auto &revision : children(folder))
        visit(revision, true);
    } else {
      visit(folder, false);
    }
  }
}
} // namespace zml::storage::detail
