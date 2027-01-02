#include "InstanceLifecycle_p.hpp"
#include "ModLibrary/ModMetadata.hpp"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QRegularExpression>

namespace zml::lifecycle::detail {
namespace {
// 只处理实例已声明的 Java 选择和 JVM 参数。绝不保存原始 config.json、账号选择或云绑定。
bool sensitive(const QString &value) {
  static const QRegularExpression pattern(
      QStringLiteral(
          R"secret((?:password|passphrase|passwd|secret|(?:access|refresh|session|bearer|auth)?[_-]?token|api[_-]?key|authorization|proxyuser|credentials?|private[_-]?key)["']?\s*[:=>]|\bbearer\s+\S+|://[^/@\s]+:[^/@\s]+@|-----BEGIN [A-Z ]*PRIVATE KEY)secret"),
      QRegularExpression::CaseInsensitiveOption);
  return value.contains(pattern);
}

bool privateTextFile(const QString &name, const Entry &entry) {
  static const QRegularExpression textFile(
      QStringLiteral(
          R"(\.(?:json[5c]?|toml|ya?ml|properties|cfg|conf|config|ini|xml|txt|snbt|env|key|js|kts|zs)(?:\.(?:bak|old))?\z)"),
      QRegularExpression::CaseInsensitiveOption);
  if (!name.contains(textFile))
    return false;
  QFile file(entry.source);
  require(file.open(QIODevice::ReadOnly), QCoreApplication::translate("GameInstance", "无法检查配置文件：%1").arg(name));
  QByteArray tail;
  while (!file.atEnd()) {
    auto block = file.read(64 * 1024);
    require(!block.isEmpty() && file.error() == QFile::NoError, QCoreApplication::translate("GameInstance", "读取配置失败：%1").arg(name));
    block.prepend(tail);
    if (sensitive(QString::fromUtf8(block)))
      return true;
    tail = block.last(qMin<qsizetype>(256, block.size()));
  }
  return false;
}

QHash<QString, QJsonObject> readModRecords(const Tree &tree) {
  const auto it = tree.files.constFind("zml/mods.json");
  if (it == tree.files.cend())
    return {};
  const auto rows = QJsonDocument::fromJson(readSmall(it->source, maxManifest)).array();
  QHash<QString, QJsonObject> result;
  for (const auto &row : rows) {
    const auto object = row.toObject();
    const auto name = object["fileName"].toString();
    if (safeName(name))
      result.insert((object["enabled"].toBool(true) ? "mods/" : "zml/disabled-mods/") + name, object);
  }
  return result;
}

void describeMod(const QString &path, Entry &entry, const QJsonObject &record) {
  const auto parent = path.section('/', 0, -2);
  if ((parent != "mods" && parent != "zml/disabled-mods") || !path.endsWith(".jar", Qt::CaseInsensitive))
    return;
  const auto modified = QFileInfo(entry.source).lastModified().toMSecsSinceEpoch();
  const auto meta = readModMetadata(entry.source);
  const auto version = record["version"].toString();
  const auto ids = record["modIds"].toArray();
  // 文件大小和时间相同也可能是外部替换。清单有冲突时不继承上一个发行版的来源。
  const bool consistent =
      !meta || ((version.isEmpty() || meta->version.isEmpty() || version == meta->version) &&
                (ids.isEmpty() || meta->modIds.isEmpty() || QJsonArray::fromStringList(meta->modIds) == ids));
  QJsonObject mod{{"enabled", parent == "mods"}, {"fileName", path.section('/', -1)}, {"sourceId", "local"}};
  if (consistent && record["fileSize"].toInteger(-1) == entry.size &&
      record["lastModifiedMs"].toInteger(-1) == modified) {
    entry.modified = modified;
    for (const auto key :
         {"sourceId", "projectId", "releaseId", "libraryEntry", "version", "loader", "displayName"}) {
      const auto value = record[key].toString();
      if (!value.isEmpty() && value.size() <= 512 && !sensitive(value))
        mod.insert(key, value);
    }
    if (record["modIds"].isArray())
      mod.insert("modIds", record["modIds"]);
  }
  // 用户或外部程序可直接替换同名文件，版本以实际 JAR 清单为准。
  if (meta) {
    if (!meta->modIds.isEmpty())
      mod.insert("modIds", QJsonArray::fromStringList(meta->modIds));
    if (!meta->version.isEmpty())
      mod.insert("version", meta->version);
    if (!meta->loader.isEmpty())
      mod.insert("loader", meta->loader);
    if (!meta->displayName.isEmpty())
      mod.insert("displayName", meta->displayName);
  }
  entry.mod = std::move(mod);
}

// 只为小型、可识别且没有敏感字段的配置生成行差异。旧值与新值仍以实际字节的摘要为准。
std::optional<QStringList> textLines(const Tree &tree, const QString &name) {
  const auto file = tree.files.constFind(name);
  if (file == tree.files.cend())
    return QStringList{};
  constexpr qint64 limit = 16 * 1024;
  if (file->size > limit)
    return {};
  const auto bytes = readSmall(file->source, limit);
  require(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex() == file->sha256,
          QCoreApplication::translate("GameInstance", "配置在比较期间已变化，请重新比较。"));
  if (bytes.contains('\0') || !bytes.isValidUtf8())
    return {};
  const auto text = QString::fromUtf8(bytes);
  if (sensitive(text))
    return {};
  auto lines = text.split('\n');
  if (!lines.isEmpty() && lines.last().isEmpty())
    lines.removeLast();
  if (lines.size() > 256)
    return {};
  return lines;
}

QList<TextChange> changedLines(const QStringList &a, const QStringList &b) {
  // 最长公共子序列仅在行数受限时计算，最多 257 × 257 个短整数。
  const int n = int(a.size()), m = int(b.size());
  QList<quint16> lengths((n + 1) * (m + 1), 0);
  auto at = [&](int row, int column) -> quint16 & { return lengths[row * (m + 1) + column]; };
  for (int i = n - 1; i >= 0; --i)
    for (int j = m - 1; j >= 0; --j)
      at(i, j) = a[i] == b[j] ? 1 + at(i + 1, j + 1) : qMax(at(i + 1, j), at(i, j + 1));
  QList<TextChange> result;
  for (int i = 0, j = 0; i < n || j < m;) {
    if (i < n && j < m && a[i] == b[j]) {
      ++i;
      ++j;
    } else if (i < n && (j == m || at(i + 1, j) >= at(i, j + 1))) {
      result.append({ChangeKind::Removed, i + 1, a.at(i)});
      ++i;
    } else {
      result.append({ChangeKind::Added, j + 1, b.at(j)});
      ++j;
    }
  }
  return result;
}
} // namespace

void describeTextChanges(const Tree &before, const Tree &after, QList<SnapshotChange> &changes) {
  static const QRegularExpression config(
      QStringLiteral(
          R"(\A(?:(?:config|defaultconfigs|kubejs/config)/.+\.(?:json[5c]?|toml|ya?ml|properties|cfg|conf|config|ini|xml|txt|snbt)|options(?:of|shaders)?\.txt)\z)"),
      QRegularExpression::CaseInsensitiveOption);
  int remaining = 128;
  qint64 budget = 1024 * 1024;
  for (auto &change : changes) {
    if (change.area != ChangeArea::File || !change.key.contains(config))
      continue;
    const auto size =
        change.before.toObject()["bytes"].toInteger() + change.after.toObject()["bytes"].toInteger();
    if (size > budget || size > 32 * 1024)
      continue;
    budget -= size;
    const auto a = textLines(before, change.key);
    const auto b = textLines(after, change.key);
    if (a && b)
      change.lines = changedLines(*a, *b);
    if (!--remaining)
      break;
  }
}

// 快照、迁移和本机复制采用相同的排除范围。只保留受保护的相对路径，以便恢复时跳过。
void excludePrivateText(Tree &tree) {
  for (auto it = tree.files.begin(); it != tree.files.end();) {
    if (privateTextFile(it.key(), it.value())) {
      require(tree.kind != "prism" || !it.key().startsWith("patches/"),
              QCoreApplication::translate("GameInstance", "补丁可能含有凭据，已停止导入。"));
      tree.bytes -= it->size;
      tree.excluded = true;
      tree.protectedPaths.insert(it.key());
      it = tree.files.erase(it);
    } else {
      ++it;
    }
  }
}

void validateSettings(const QJsonObject &runtime) {
  const auto invalid =
      QCoreApplication::translate("GameInstance", "不支持的运行配置，或 JVM 参数可能包含登录密钥。请移除敏感参数后重试。");
  static const QRegularExpression secretFlag(
      QStringLiteral(R"((?:password|passwd|secret|token|api[_-]?key|authorization|credentials?)\z)"),
      QRegularExpression::CaseInsensitiveOption);
  for (auto it = runtime.begin(); it != runtime.end(); ++it) {
    if (it.key() == "useSandbox" || it.key() == "useGraalVM" || it.key() == "usePrimeRun") {
      require(it.value().isBool(), invalid);
      continue;
    }
    if (it.key() == "selectedJvm") {
      const auto java = it.value().toString();
      require(it.value().isString() && !java.contains(QChar::Null) && !sensitive(java), invalid);
      continue;
    }
    require(it.key() == "jvmArguments" && it.value().isArray(), invalid);
    for (const auto &row : it.value().toArray()) {
      const auto args = row.toObject();
      require(args["arguments"].isArray(), invalid);
      if (args.contains("blocked")) {
        const auto key = args["blocked"].toString();
        require(args.size() == 2 && args["arguments"].toArray().isEmpty() &&
                    !key.isEmpty() && !key.contains(QChar::Null) && !sensitive(key) &&
                    !key.contains(secretFlag), invalid);
      } else {
        require(args.size() == 1, invalid);
      }
      for (const auto &arg : args["arguments"].toArray()) {
        const auto text = arg.toString();
        require(arg.isString() && !text.contains(QChar::Null) && !sensitive(text) &&
                    !text.contains(secretFlag),
                invalid);
      }
    }
  }
}

void captureSettings(const Location &loc, Tree &tree) {
  const auto configPath = loc.game.filePath(configName);
  if (occupied(QFileInfo(configPath))) {
    const auto bytes = readSmall(configPath);
    tree.runtimeHash = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256);
    require(loc.version || tree.configHash == tree.runtimeHash, QCoreApplication::translate("GameInstance", "读取时实例配置已变化。"));
    const auto config = parseObject(bytes);
    for (const auto *key : {"selectedJvm", "useGraalVM", "useSandbox", "usePrimeRun"})
      if (config.contains(key))
        tree.runtime.insert(key, config[key]);
  }
  const auto jvmPath = loc.game.filePath(jvmName);
  if (occupied(QFileInfo(jvmPath))) {
    const auto bytes = readSmall(jvmPath);
    tree.jvmHash = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256);
    const auto document = QJsonDocument::fromJson(bytes);
    require(document.isArray(), QCoreApplication::translate("GameInstance", "实例 JVM 参数文件无效。"));
    tree.runtime.insert("jvmArguments", document.array());
  }
  validateSettings(tree.runtime);

  const auto records = readModRecords(tree);
  for (auto it = tree.files.begin(); it != tree.files.end(); ++it)
    describeMod(it.key(), it.value(), records.value(it.key()));
}
} // namespace zml::lifecycle::detail
