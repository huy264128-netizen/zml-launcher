#include "Agent/InstanceTools.hpp"
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QMap>

namespace zml::agent {
namespace {
QJsonObject logSummary(const QString &directory) {
  if (!QDir::isAbsolutePath(directory))
    return {{"error", "实例目录不可用"}};
  const auto root = QDir(directory).canonicalPath();
  const QFileInfo info(QDir(root).filePath("logs/latest.log"));
  if (root.isEmpty() || !info.isFile() ||
      info.canonicalFilePath() != info.absoluteFilePath())
    return {{"error", "没有可读取的普通 logs/latest.log 文件"}};
  QFile file(info.absoluteFilePath());
  constexpr qint64 limit = 512 * 1024;
  if (!file.open(QIODevice::ReadOnly) ||
      !file.seek(std::max<qint64>(0, file.size() - limit)))
    return {{"error", "无法读取最近日志"}};
  const auto bytes = file.read(limit);
  QJsonObject counts;
  // 仅返回固定特征的出现次数，禁止返回匹配行或任意日志片段。
  for (const char *pattern :
       {"ERROR", "FATAL", "OutOfMemoryError", "UnsupportedClassVersionError",
        "NoClassDefFoundError", "ClassNotFoundException", "MixinApplyError",
        "Incompatible mods found", "Missing mandatory dependencies",
        "UnsatisfiedLinkError", "GLFW error"}) {
    const auto count = bytes.count(pattern);
    if (count)
      counts[pattern] = count;
  }
  return {{"bytesChecked", bytes.size()},
          {"truncated", file.size() > limit},
          {"occurrences", counts}};
}

QJsonObject searchMods(const QList<InstalledModRecord> &mods,
                       const QJsonObject &args) {
  const QString query = args["query"].toString().trimmed();
  const int offset = args["offset"].toInt();
  QJsonArray rows;
  int total = 0;
  for (const auto &mod : mods) {
    if (!mod.displayName.contains(query, Qt::CaseInsensitive) &&
        !mod.modIds.join(' ').contains(query, Qt::CaseInsensitive))
      continue;
    if (total++ < offset || rows.size() >= 20)
      continue;
    QJsonArray ids;
    for (const auto &id : mod.modIds.mid(0, 12))
      ids.append(id.left(96));
    rows.append(QJsonObject{{"name", mod.displayName.left(128)},
                            {"ids", ids},
                            {"version", mod.version.left(96)},
                            {"loader", mod.loader.left(32)}});
  }
  QJsonObject result{{"total", total}, {"mods", rows}};
  if (offset + rows.size() < total)
    result["nextOffset"] = offset + rows.size();
  return result;
}

QJsonObject duplicates(const QList<InstalledModRecord> &mods) {
  QMap<QString, QStringList> versions;
  for (const auto &mod : mods) {
    QSet<QString> seen;
    for (const auto &raw : mod.modIds) {
      auto id = raw.trimmed().toLower();
      if (!id.isEmpty() && !seen.contains(id))
        versions[id].append(mod.version.left(96));
      seen.insert(id);
    }
  }
  QJsonArray conflicts;
  int total = 0;
  for (auto it = versions.cbegin(); it != versions.cend(); ++it) {
    if (it->size() < 2)
      continue;
    if (++total <= 30)
      conflicts.append(QJsonObject{
          {"id", it.key().left(96)},
          {"files", it->size()},
          {"versions", QJsonArray::fromStringList(it->mid(0, 10))}});
  }
  return {{"total", total}, {"repeatedIds", conflicts}};
}
} // namespace

QList<ToolSpec> instanceTools(const InstanceTarget &target) {
  const QJsonObject unavailable{{"error", "实例索引不可用"}};
  return {
      {"instance_info",
       "实例概览",
       "查询当前实例的 Minecraft、加载器版本、启动模式和版本关联。",
       "介绍这个实例的版本、加载器和启动方式。",
       {},
       [info = target.info](const auto &, auto) { return info; }},
      {"check_java",
       "检查 Java",
       "检查当前实例的最低 Java 主版本和本机兼容运行时。不会执行 Java。",
       "检查这个实例的 Java 是否兼容，并解释检查结果。",
       {},
       [java = target.java, unavailable](const auto &, auto) {
         return java ? java() : unavailable;
       }},
      {"search_mods",
       "查询模组",
       "按名称或模组 ID 查询实例模组索引，每页 20 条。",
       "列出这个实例的模组和版本。",
       {{"query", "关键词，留空列出全部", TextField{80}},
        {"offset", "从 0 开始，续页使用 nextOffset", IntegerField{0, 1000000}}},
       [read = target.mods, unavailable](const auto &args, auto) {
         return read ? searchMods(read(), args) : unavailable;
       }},
      {"duplicate_mods",
       "检查重复",
       "检查多个文件声明相同模组 ID 的情况，最多列出 30 项，不能据此断定冲突。",
       "检查有没有重复的模组 ID，说明哪些需要我核对。",
       {},
       [read = target.mods, unavailable](const auto &, auto) {
         return read ? duplicates(read()) : unavailable;
       }},
      {"log_summary",
       "日志诊断",
       "统计当前实例最新日志末尾 512 KiB "
       "中常见错误特征。没有匹配不代表启动成功。",
       "根据最近日志中的错误统计和实例配置，建议我先排查什么。",
       {},
       [directory = target.directory](const auto &, auto) {
         return logSummary(directory);
       }}};
}
} // namespace zml::agent
