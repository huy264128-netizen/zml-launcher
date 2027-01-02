#include "GameInstance/LaunchMode.hpp"
#include "JvmArgManager/JvmArgParser.hpp"
#include "VersionAssistantInternal_p.hpp"
#include <QDateTime>
#include <QFile>
#include <QJsonDocument>
#include <QRegularExpression>
#include <limits>
#include <stdexcept>

namespace zml::agent::detail::versions {
namespace {
struct Runtime {
  jvmInfo java;
  QString ref;
  int major;
  QString version;
};

std::optional<Runtime> inspect(const Scope &scope, const jvmInfo &item) {
  if (!scope.current || !item.path.isAbsolute())
    return {};
  const auto minimum = scope.current->requiredJavaMajorVersion();
  if (minimum <= 0)
    return {};
  const QDir home(item.path.canonicalPath());
  if (!home.isAbsolute())
    return {};
  const QFileInfo release(home, "release");
#ifdef Q_OS_WIN
  const QFileInfo executable(home, "bin/java.exe");
#else
  const QFileInfo executable(home, "bin/java");
#endif
  if (!directoryIdentity(
          QFileInfo(home.filePath("bin")).filesystemFilePath()) ||
      release.size() > 64 * 1024 ||
      hardLinkCount(release.filesystemFilePath()) != 1u)
    return {};
  QByteArray stamp = home.absolutePath().toUtf8();
  for (const auto &file : {release, executable}) {
    const auto id = regularFileIdentity(file.filesystemFilePath());
    if (!id)
      return {};
    for (auto part : *id)
      stamp += ':' + QByteArray::number(qulonglong(part));
    stamp += ':' + QByteArray::number(file.size()) + ':' +
             QByteArray::number(file.lastModified().toMSecsSinceEpoch());
  }
  QFile file(release.absoluteFilePath());
  if (!file.open(QIODevice::ReadOnly))
    return {};
  const auto bytes = file.read(64 * 1024 + 1);
  if (bytes.isEmpty() || bytes.size() != release.size() ||
      file.error() != QFile::NoError)
    return {};
  stamp += ':' + digest(bytes).toLatin1();
  const auto found = JvmScanner::selectBest({item}, scope.current->javaRequirement(), scope.arch);
  if (!found || found->path != home)
    return {};
  stamp += ':' + found->version.toUtf8() + ':' +
           JvmScanner::readOsArch(home).toUtf8();
  const auto major = JvmScanner::parseMajorVersion(found->version);
  static const QRegularExpression number(QStringLiteral(
      R"(\A[0-9]{1,3}(?:[._][0-9]{1,4}){0,3}(?:\+[0-9]{1,4})?\z)"));
  const auto version =
      number.match(found->version).hasMatch() && !sensitive(found->version)
          ? found->version
          : QString::number(major);
  return Runtime{*found, "j" + scope.ref(stamp), major, version};
}

QJsonArray installable(const Scope &scope) {
  QJsonArray result;
  if (!scope.recommended || !scope.current)
    return result;
  const auto &platform = *scope.recommended;
  const auto requirement = scope.current->javaRequirement();
  QList<int> choices = requirement.exact() ? requirement.allowedMajors : QList<int>{8, 11, 17, 21, 25};
  if (!choices.contains(platform.major))
    choices.append(platform.major);
  for (int major : std::as_const(choices)) {
    const auto supported = java::targetFor(major, platform.os, platform.arch);
    if (supported && supported->major == major &&
        requirement.accepts(major))
      result.append(major);
  }
  return result;
}

QString gcName(const QString &token) {
  for (const auto &choice : jvmCollectors)
    if (token == QLatin1StringView(choice.option))
      return choice.label ? QString::fromLatin1(choice.label)
                          : QStringLiteral("legacy");
  return {};
}

qint64 heapBytes(const QString &option) {
  static const QRegularExpression size(
      QStringLiteral(R"(\A-Xm[sx]([0-9]+)([kKmMgGtT]?)\z)"));
  const auto match = size.match(option);
  const auto value = match.captured(1).toLongLong();
  const auto unit = match.captured(2).toLower();
  const auto shift = unit == "t"   ? 40
                     : unit == "g" ? 30
                     : unit == "m" ? 20
                     : unit == "k" ? 10
                                   : 0;
  return value > 0 && value <= (std::numeric_limits<qint64>::max() >> shift)
             ? value << shift
             : 0;
}

std::expected<void, QJsonObject> editJvm(Plan &plan, const QJsonObject &args) {
  if (args.size() < 2)
    return std::unexpected(invalid());
  for (const auto &key : args.keys())
    if (key != "action" && key != "initialMiB" && key != "maximumMiB" &&
        key != "collector")
      return std::unexpected(invalid());
  const auto unusable = [] {
    return std::unexpected(error(QCoreApplication::translate(
        "Agent", "现有 JVM 参数格式不完整或有冲突，请先在启动设置里检查。")));
  };
  // 只改实例的堆和 GC 项。保留每个其他 argv 组及相对顺序，
  // 不允许把原先作为某个选项的值的字符串重新解释为可执行选项。
  QStringList before, after;
  const auto &scope = *plan.scope;
  for (const auto &group : scope.jvm)
    before.append(group.arguments);
  if (before.size() > 1024)
    return unusable();
  QMap<QString, QString> prior;
  QStringList lines;
  try {
    const auto options = parseJvmArgList(before);
    qsizetype index = 0;
    QSet<QString> masked;
    for (qsizetype i = 0; i < scope.jvm.size(); ++i) {
      const auto &entry = scope.jvm.at(i);
      if (!entry.blocked.isEmpty()) {
        if (!entry.arguments.isEmpty() || plan.before.arguments.at(i).toObject().size() != 2)
          return unusable();
        const auto key = entry.blocked == "-Xms" ? "initialMiB" :
                         entry.blocked == "-Xmx" ? "maximumMiB" :
                         entry.blocked == "gc" ? "collector" : "";
        if (*key && args.contains(key))
          masked.insert(key);
        else
          plan.jvm.append(entry);
        continue;
      }
      if (index >= options.size()) return unusable();
      const auto &option = options.at(index++).argContent;
      if (option != scope.jvm.at(i).arguments ||
          plan.before.arguments.at(i).toObject().size() != 1 ||
          (option.size() > 1 && option.last().startsWith('-')))
        return unusable();
      const auto &token = option.first();
      QString key;
      if (token.startsWith("-Xms"))
        key = "initialMiB";
      else if (token.startsWith("-Xmx"))
        key = "maximumMiB";
      else if (!gcName(token).isEmpty())
        key = "collector";
      if (!key.isEmpty()) {
        if (prior.contains(key) || (key != "collector" && !heapBytes(token)))
          return unusable();
        prior[key] = key == "collector" ? gcName(token) : token;
        if (args.contains(key) &&
            (key == "collector"
                 ? args[key].toString() != prior[key]
                 : (args[key].toInteger() << 20) != heapBytes(token)))
          continue;
      }
      plan.jvm.append({option});
      after.append(option);
    }
    if (index != options.size()) return unusable();
    const auto standard = QCoreApplication::translate("Agent", "默认");
    const auto change = [&](const QString &key, const QString &name,
                            const QString &token, QString shown = {}) {
      if (!args.contains(key) ||
          (!masked.contains(key) && (key == "collector"
               ? args[key].toString() == prior.value(key, "default")
               : (args[key].toInteger() << 20) == heapBytes(prior.value(key)))))
        return;
      if (!token.isEmpty()) {
        plan.jvm.prepend(JvmArgConfig{{token}});
        after.prepend(token);
      }
      if (shown.isEmpty())
        shown = token.isEmpty() ? standard : token;
      lines << QCoreApplication::translate("Agent", "%1　%2 → %3")
                   .arg(name, masked.contains(key) ? QCoreApplication::translate("Agent", "已屏蔽") : prior.value(key, standard), shown);
      plan.summary[key] = args[key];
    };
    const int initial = args["initialMiB"].toInt();
    const int maximum = args["maximumMiB"].toInt();
    change("maximumMiB", QCoreApplication::translate("Agent", "最大堆内存"),
           maximum ? QStringLiteral("-Xmx%1M").arg(maximum) : QString{});
    change("initialMiB", QCoreApplication::translate("Agent", "初始堆内存"),
           initial ? QStringLiteral("-Xms%1M").arg(initial) : QString{});
    const auto gc = args["collector"].toString();
    QString option;
    for (const auto &choice : jvmCollectors)
      if (choice.label && gc == QLatin1StringView(choice.label))
        option = QString::fromLatin1(choice.option);
    if (args.contains("collector") && gc != "default" && option.isEmpty())
      return std::unexpected(invalid());
    change("collector", QCoreApplication::translate("Agent", "垃圾回收器"),
           option, option.isEmpty() ? standard : gc);
    const auto first = args.contains("initialMiB")
                           ? qint64(initial) << 20
                           : heapBytes(prior["initialMiB"]);
    const auto limit = args.contains("maximumMiB")
                           ? qint64(maximum) << 20
                           : heapBytes(prior["maximumMiB"]);
    if (limit && first > limit)
      return std::unexpected(error(QCoreApplication::translate(
          "Agent", "初始堆内存不能大于最大堆内存。")));
    const auto previous = parseJvmArgs(before).toArgs();
    const auto proposed = parseJvmArgs(after).toArgs();
    if (previous.size() != before.size() || proposed.size() != after.size())
      return unusable();
    if (lines.isEmpty() || (masked.isEmpty() && previous == proposed))
      return std::unexpected(
          QJsonObject{{"status", "unchanged"}, {"changed", false}});
  } catch (const std::invalid_argument &) {
    return unusable();
  }
  plan.title = QCoreApplication::translate("Agent", "修改实例内存和垃圾回收器");
  plan.details =
      lines.join('\n') +
      QCoreApplication::translate(
          "Agent",
          "\n仅保存本实例的 JVM 参数，保留其他参数。下次使用 JVM 时生效。");
  return {};
}
} // namespace

QJsonObject javaOptions(const Scope &scope, int offset, std::stop_token token) {
  QJsonArray rows;
  QSet<QString> seen;
  for (const auto &item : scope.runtimes) {
    if (token.stop_requested())
      return stale();
    const auto entry = inspect(scope, item);
    if (!entry || seen.contains(entry->ref))
      continue;
    seen.insert(entry->ref);
    if (seen.size() <= offset || rows.size() >= 16)
      continue;
    const auto home = entry->java.path;
    rows.append(QJsonObject{
        {"javaRef", entry->ref},
        {"major", entry->major},
        {"javaVersion", entry->version},
        {"selected",
         !scope.selectedJvm.isEmpty() && home == QDir(scope.selectedJvm)},
        {"architectureKnown", !JvmScanner::readOsArch(home).isEmpty()},
        {"nativeBuilder", !JvmScanner::nativeImageBuilder(home).isEmpty()}});
  }
  QJsonArray modes;
  for (const auto &choice : LaunchModes::choices)
    modes.append(QString::fromLatin1(choice.key));
  QJsonObject result{
      {"entries", rows},
      {"total", seen.size()},
      {"automatic", scope.selectedJvm.isEmpty()},
      {"directoryMode",
       LaunchModes::parse(scope.mode) ? scope.mode : "unknown"},
      {"oneShotModes", modes},
      {"nativeImageRequested", scope.native},
      {"launchTarget", scope.native ? "nativeImage" : "jvm"},
      {"installableMajors", installable(scope)}};
  (scope.current ? scope.current->javaRequirement() : JavaRequirement{}).describe(result);
  if (scope.recommended)
    result["recommendedMajor"] = scope.recommended->major;
  if (offset + rows.size() < seen.size())
    result["nextOffset"] = offset + rows.size();
  return result;
}

std::expected<void, QJsonObject> configure(Plan &plan,
                                           const QJsonObject &args) {
  const auto &scope = *plan.scope;
  plan.confirm = QCoreApplication::translate("Agent", "确认保存");
  if (plan.action == "jvm")
    return editJvm(plan, args);
  if (plan.action == "native" && args.size() == 2 && args.contains("enabled")) {
    const bool native = args["enabled"] == "yes";
    if (scope.native == native)
      return std::unexpected(
          QJsonObject{{"status", "unchanged"}, {"changed", false}});
    plan.settings["useGraalVM"] = native;
    plan.summary["nativeImageRequested"] = native;
    plan.title =
        native ? QCoreApplication::translate("Agent", "为当前实例启用 GraalVM")
               : QCoreApplication::translate("Agent", "为当前实例停用 GraalVM");
    plan.details =
        native ? QCoreApplication::translate(
                     "Agent",
                     "只修改本实例的启动偏好。下次主动启动可能需要采集并编译原"
                     "生镜像，"
                     "需要可信的 GraalVM 工具链。现在不会运行游戏或构建镜像。")
               : QCoreApplication::translate(
                     "Agent",
                     "下次使用 JVM "
                     "启动。不会改动游戏目录的默认启动方式或立即启动游戏。");
    return {};
  }
  if (plan.action == "select_java" && args.size() == 2 &&
      args.contains("javaRef")) {
    plan.javaRef = args["javaRef"].toString();
    QString home;
    plan.title = QCoreApplication::translate("Agent", "切换实例 Java");
    if (plan.javaRef == "auto") {
      plan.summary["automatic"] = true;
      plan.details = QCoreApplication::translate(
          "Agent", "清除本实例手动指定的 "
                   "Java，下次由启动器自动匹配。全局首选项保持不变。");
    } else {
      for (const auto &item : scope.runtimes) {
        const auto candidate = inspect(scope, item);
        if (!candidate || candidate->ref != plan.javaRef)
          continue;
        home = candidate->java.path.absolutePath();
        plan.summary["major"] = candidate->major;
        plan.summary["javaVersion"] = candidate->version;
        plan.details = QCoreApplication::translate(
                           "Agent", "本实例将使用已登记的 Java "
                                    "%1（%2）。不改变全局首选项，不执行 Java。")
                           .arg(candidate->version, plan.javaRef);
        break;
      }
      if (home.isEmpty())
        return std::unexpected(stale());
    }
    if (scope.selectedJvm == home)
      return std::unexpected(
          QJsonObject{{"status", "unchanged"}, {"changed", false}});
    plan.settings["selectedJvm"] = home;
    return {};
  }
  if (plan.action == "install_java" && scope.recommended &&
      (args.size() == 1 || (args.size() == 2 && args.contains("major")))) {
    const int major = args["major"].toInt(scope.recommended->major);
    if (!installable(scope).contains(major))
      return std::unexpected(invalid());
    const auto stamp = javaListStamp(scope);
    if (!stamp)
      return std::unexpected(stale());
    plan.javaList = *stamp;
    plan.runtime = *scope.recommended;
    plan.runtime->major = major;
    plan.title =
        QCoreApplication::translate("Agent", "安装 Java 并为本实例选用");
    plan.details =
        QCoreApplication::translate(
            "Agent",
            "Temurin Java %1 · %2 / %3\n通过下载中心查询 "
            "Adoptium，按清单校验并安装或复用"
            "共享运行时，更新启动器 Java 列表。仅当前实例改用该 Java。"
            "不改全局首选项，不启动游戏。若选用失败，已安装的 Java 可能保留。")
            .arg(major)
            .arg(plan.runtime->os, plan.runtime->arch);
    plan.confirm = QCoreApplication::translate("Agent", "确认安装并选用");
    plan.summary["major"] = major;
    return {};
  }
  return std::unexpected(invalid());
}

bool runtimeMatches(const Plan &plan) {
  const auto &scope = *plan.scope;
  if (plan.javaRef.isEmpty() || plan.javaRef == "auto")
    return true;
  for (const auto &item : std::as_const(scope.context->jvmList)) {
    const auto candidate = inspect(scope, item);
    if (candidate && candidate->ref == plan.javaRef &&
        candidate->java.path.absolutePath() ==
            plan.settings["selectedJvm"].toString())
      return true;
  }
  return false;
}

bool saveSettings(const Plan &plan, const QString &installedJava,
                  std::stop_token token) {
  const auto &scope = *plan.scope;
  const QDir game(scope.folder.path);
  const auto before = readSettings(scope);
  if (!before || before->stamp != plan.before.stamp ||
      before->directory != plan.before.directory || token.stop_requested() ||
      !runtimeMatches(plan))
    return false;
  ConfigWriteBatch batch;
  if (plan.action == "jvm") {
    auto entries = plan.jvm;
    ArrayConfigManager<JvmArgConfig> manager(game.filePath("zml/jvmArgs.json"),
                                             entries);
    if (!manager.stage(batch))
      return false;
  } else {
    auto config = before->config;
    if (plan.runtime) {
      const auto installed = inspect(scope, {QDir(installedJava), {}, {}});
      if (!installed || installed->major != plan.runtime->major ||
          installed->java.path.absolutePath() != installedJava)
        return false;
      config["selectedJvm"] = installedJava;
    } else {
      for (auto it = plan.settings.begin(); it != plan.settings.end(); ++it)
        config[it.key()] = it.value();
    }
    // KVConfigManager 只会写回已绑定键，这里保留其他页面和未来扩展的字段。
    if (!batch.stage(game.filePath("zml/config.json"),
                     QJsonDocument(config).toJson()))
      return false;
  }
  const auto current = readSettings(scope);
  if (!current || current->stamp != plan.before.stamp ||
      current->directory != plan.before.directory)
    return false;
  std::atomic_bool canceled{false};
  std::stop_callback stop(token, [&] { canceled = true; });
  return batch.commit(&canceled).has_value();
}
} // namespace zml::agent::detail::versions
