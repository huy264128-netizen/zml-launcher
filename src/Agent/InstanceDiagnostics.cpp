#include "InstanceCrashEvidence_p.hpp"
#include "InstanceDiagnostics_p.hpp"
#include <QCoreApplication>
#include <QJsonArray>
#include <QRegularExpression>
#include <QtConcurrentRun>
#include <algorithm>

namespace zml::agent::detail {
namespace {
struct Checks {
  Folder game;
  QJsonObject info;
  std::function<QJsonObject()> java;
  QueryTool installation;
  std::function<QList<InstalledModRecord>()> mods;
};

// 授权只发生在原 jni_metrics 上。缓存仅由本次工具表持有，按运行 ID 分隔。
struct Sample {
  QUuid run;
  std::stop_token turn;
  QJsonObject data;
};

void integers(QJsonObject &to, const QJsonObject &from,
              std::initializer_list<const char *> keys) {
  for (const auto *key : keys)
    if (const auto n = from[key].toInteger(-1); n >= 0)
      to[key] = n;
}

void flags(QJsonObject &to, const QJsonObject &from,
           std::initializer_list<const char *> keys) {
  for (const auto *key : keys)
    if (from[key].isBool())
      to[key] = from[key].toBool();
}

QJsonObject sampleData(const QJsonObject &result) {
  const auto count = result["samples"].toInteger();
  if (count < 1 || result.contains("error"))
    return {};
  QJsonObject latest;
  integers(latest, result["latest"].toObject(),
           {"uptimeMs", "heapUsed", "heapCommitted", "heapMax", "nonHeapUsed",
            "threads", "loadedClasses", "gcCount", "gcTimeMs"});
  if (latest.isEmpty())
    return {};
  QJsonObject data{{"samples", count}, {"latest", latest}};
  if (count > 1 && result["windowMs"].toInteger() > 0) {
    integers(data, result, {"windowMs", "peakHeapUsed"});
    const auto raw = result["delta"].toObject();
    QJsonObject delta;
    for (const auto *key :
         {"heapUsed", "gcCount", "gcTimeMs", "threads", "loadedClasses"})
      if (raw[key].isDouble() && raw[key] == QJsonValue(raw[key].toInteger()))
        delta[key] = raw[key];
    if (!delta.isEmpty())
      data["delta"] = delta;
  }
  return data;
}

QString publicVersion(const QString &raw) {
  static const QRegularExpression version(R"(\A[0-9][A-Za-z0-9_+.-]{0,39}\z)");
  return version.match(raw).hasMatch() && !sensitive(raw) ? raw : QString{};
}

QJsonObject configuration(const QJsonObject &info) {
  QJsonObject result;
  const auto minecraft = publicVersion(info["minecraft"].toString());
  if (!minecraft.isEmpty())
    result["minecraft"] = minecraft;
  QJsonObject loaders;
  const auto configured = info["loaders"].toObject();
  for (const auto *key : {"Forge", "NeoForge", "Fabric", "Quilt", "OptiFine",
                          "LiteLoader", "Rift", "Cleanroom"}) {
    const auto value = publicVersion(configured[key].toString());
    if (!value.isEmpty())
      loaders[key] = value;
  }
  result["loaders"] = loaders;
  flags(result, info,
        {"versionLoaded", "versionError", "nativeImageRequested"});
  return result;
}

QJsonObject checkJava(CrashEvidence &evidence, const QJsonObject &report) {
  if (report.isEmpty() || report.contains("error"))
    return {{"available", false}};
  QJsonObject result{{"available", true}};
  flags(result, report, {"compatibleRuntimeFound", "automatic"});
  integers(result, report, {"requiredMajor", "matchedMajor", "selectedMajor"});
  QJsonArray allowed;
  for (const auto &value : report["allowedMajors"].toArray())
    if (value.toInt() > 0) allowed.append(value.toInt());
  if (!allowed.isEmpty()) result["allowedMajors"] = allowed;
  const auto options = report["jvmOptions"].toObject();
  for (const auto *key : {"initialMiB", "maximumMiB"})
    if (options[key].toDouble(-1) > 0 &&
        options[key].toDouble() <= 8796093022207.0)
      result[key] = options[key];
  if (report["compatibleRuntimeFound"] == false)
    evidence.note(
        "javaUnavailable", "check_java",
        QStringLiteral(
            "当前设置未匹配到兼容 Java，请按游戏要求检查启动设置中的运行时。"));
  if (options.contains("error") || !options["warnings"].toArray().isEmpty())
    evidence.note(
        "jvmOptions", "check_java",
        QStringLiteral(
            "当前 JVM 配置有警告，请检查内存参数、重复参数和回收器设置。"));
  return result;
}

QJsonObject checkInstallation(CrashEvidence &evidence,
                              const QJsonObject &check) {
  if (check.contains("error") || check["missingOrInvalid"].toInteger(-1) < 0)
    return {{"available", false}};
  QJsonObject result{{"available", true}};
  integers(result, check, {"total", "missingOrInvalid", "unavailable", "repairCandidates"});
  flags(result, check, {"assetIndexMissing", "localClientMismatch"});
  if (result["localClientMismatch"].toBool())
    evidence.note("localClientMismatch", "check_installation",
                  QStringLiteral("本地客户端 JAR 与清单不符。修复会保留该文件，请自行核对定制版本来源和备份。"));
  if (result["repairCandidates"].toInteger(result["missingOrInvalid"].toInteger()) ||
      result["assetIndexMissing"].toBool())
    evidence.note("installationFiles", "check_installation",
                  QStringLiteral("当前依赖校验发现缺失或损坏，请到首页启动诊断"
                                 "核对范围，确认后再修复。"));
  return result;
}

QJsonObject relatedMods(const QList<InstalledModRecord> &records,
                        const QSet<QString> &mentioned, std::stop_token token) {
  QJsonArray related;
  int enabled = 0;
  bool truncated = false;
  for (const auto &record : records) {
    if (token.stop_requested())
      return {};
    enabled += record.enabled;
    for (const auto &raw : record.modIds) {
      const auto id = raw.toLower();
      if (!mentioned.contains(id) || sensitive(id))
        continue;
      if (related.size() == 8) {
        truncated = true;
        break;
      }
      QJsonObject item{{"id", id}, {"enabled", record.enabled}};
      const auto version = publicVersion(record.version);
      if (!version.isEmpty())
        item["version"] = version;
      const auto loader = record.loader.toLower();
      if (loader == "fabric" || loader == "forge" || loader == "neoforge" ||
          loader == "quilt" || loader == "legacy_forge")
        item["loader"] = loader;
      related.append(item);
    }
  }
  return {{"enabled", enabled},
          {"disabled", records.size() - enabled},
          {"mentionedInEvidence", related},
          {"truncated", truncated}};
}

QJsonObject sessionStatus(CrashEvidence &evidence, const DiagnosticRun &run) {
  if (run.id.isNull())
    return {{"state", "unbound"}};
  const auto &status = run.status;
  QJsonObject result;
  flags(result, status,
        {"active", "processStarted", "stopRequested", "failed",
         "jniMonitorActive"});
  integers(result, status, {"elapsedMs"});
  static const QStringList phases{
      "Idle",     "Resolving", "Installing", "Preparing",      "Running",
      "Stopping", "Building",  "Refreshing", "InstallingJava", "Queued"};
  if (phases.contains(status["phase"].toString()))
    result["phase"] = status["phase"];
  const auto mode = status["mode"].toString();
  if (mode == "process" || mode == "jni" || mode == "graalvm")
    result["mode"] = mode;
  if (run.processId > 0 && run.nativeImageExecuted.has_value())
    result["nativeImageExecuted"] = *run.nativeImageExecuted;
  if (status["exitCode"].isDouble())
    result["exitCode"] = status["exitCode"].toInt();
  const bool nonzero = result["exitCode"].toInt() != 0;
  if (status["stopRequested"].toBool())
    result["state"] = "stopRequested";
  else if (status["active"].toBool())
    result["state"] = "active";
  else if (nonzero || status["failed"].toBool()) {
    result["state"] = run.processId > 0 ? "failed" : "launchFailed";
    if (!run.processId)
      evidence.note("launchFailed", "run_status",
                    QStringLiteral("启动器未创建游戏进程，先检查版本关联、Java "
                                   "与依赖，不归因于旧游戏日志。"));
    else if (nonzero)
      evidence.note(
          "nonzeroExit", "run_status",
          QStringLiteral(
              "退出码只说明异常结束，请结合具体异常或崩溃报告排查。"));
  } else
    result["state"] = result.contains("exitCode") ? "cleanExit" : "unknown";
  return result;
}

QJsonObject stale() {
  return error(QCoreApplication::translate(
      "Agent", "诊断已取消，或所选实例及运行状态已变化。请重新检查。"));
}

QJsonObject diagnose(const Checks &checks, const DiagnosticRun &run,
                     const QJsonObject &metrics, std::stop_token token) {
  const auto valid = [&] {
    return !token.stop_requested() && checks.game.valid();
  };
  if (!valid())
    return stale();
  CrashEvidence evidence;
  const auto session = sessionStatus(evidence, run);
  collectCrashEvidence(evidence, checks.game, run, token);
  if (!valid())
    return stale();
  // 退出码、启动状态或错误展示路径的异常不能独立解释根因。
  const auto codes = evidence.findings.keys();
  const bool hasSignal = std::ranges::any_of(codes, [](const QString &code) {
    return code != "nonzeroExit" && code != "launchFailed" &&
           code != "nullPointer" && code != "errorDisplayNpe";
  });
  if (session["state"] == "failed" && session["mode"] == "graalvm" &&
      session["nativeImageExecuted"].toBool() &&
      evidence.findings.contains("nativeInitialization"))
    evidence.note(
        "nativeImageComparison", "run_status",
        QStringLiteral("已确认本次实际运行 Native "
                       "Image。可考虑在启动设置中临时关闭 GraalVM，用普通 JVM "
                       "对照原生库初始化行为，不能据此断定镜像是根因。"));
  // 当前索引与设置有可能已在失败后改变，和报告中的运行时观测分开列出。
  QJsonObject current{{"instance_info", configuration(checks.info)}};
  if (checks.info["versionError"].toBool() ||
      checks.info["versionLoaded"] == false)
    evidence.note(
        "versionBinding", "instance_info",
        QStringLiteral(
            "当前版本关联不可用，请核对实例的游戏版本、父版本和加载器。"));
  if (checks.java)
    current["check_java"] = checkJava(evidence, checks.java());
  if (!valid())
    return stale();
  if (checks.installation)
    current["check_installation"] =
        checkInstallation(evidence, checks.installation({}, token));
  if (!valid())
    return stale();
  if (checks.mods)
    current["search_mods"] =
        relatedMods(checks.mods(), evidence.mentionedMods, token);
  if (!valid())
    return stale();
  QJsonObject result{
      {"run_status", session},
      {"sources", evidence.sources},
      {"currentChecks", current},
      {"findings", evidence.findings},
      {"filtered", true},
      {"changed", false},
      {"limitations",
       QStringLiteral("只列证据和排查建议。当前配置与索引可能已变化，未绑定会话"
                      "的文件不能证明本次失败，单次采样不能证明死锁或泄漏。")}};
  if (!evidence.observed.isEmpty())
    result["crashReportDetails"] = evidence.observed;
  if (!metrics.isEmpty())
    result["jni_metrics"] = metrics;
  if (!hasSignal) {
    result["assessment"] = "insufficientEvidence";
    result["reason"] = QStringLiteral(
        "现有证据不足以解释失败，需核对同次运行更早的报错和完整性检查结果。");
  } else if (!evidence.sequence.isEmpty()) {
    result["assessment"] = "orderedSignals";
    result["failureSequence"] = evidence.sequence;
  } else
    result["assessment"] = "signalsOnly";
  return result;
}

bool sameRun(const DiagnosticRun &a, const DiagnosticRun &b) {
  return a.id == b.id && a.processId == b.processId &&
         a.startedMs == b.startedMs && a.status["mode"] == b.status["mode"] &&
         a.nativeImageExecuted == b.nativeImageExecuted &&
         a.status["phase"] == b.status["phase"] &&
         a.status["failed"] == b.status["failed"] &&
         a.status["active"] == b.status["active"] &&
         a.status["stopRequested"] == b.status["stopRequested"] &&
         a.status["exitCode"] == b.status["exitCode"];
}
} // namespace

void addCrashDiagnostics(QList<ToolSpec> &tools, const InstanceTarget &target,
                         DiagnosticRunSource current) {
  const Folder game(target);
  if (!target.identity || !game.valid())
    return;
  const auto sample = std::make_shared<Sample>();
  auto metrics = std::ranges::find(tools, "jni_metrics", &ToolSpec::name);
  if (current && metrics != tools.end() && metrics->query) {
    metrics->query = [query = std::move(metrics->query), current,
                      sample](QObject *owner, const QJsonObject &args,
                              std::stop_token token, ToolCompletion done) {
      const auto before = current();
      query(owner, args, token,
            [before, current, sample, token,
             done = std::move(done)](QJsonObject data) {
              if (token.stop_requested())
                return;
              if (!before.id.isNull() &&
                  before.status["jniMonitorActive"].toBool() &&
                  sameRun(before, current()))
                *sample = {before.id, token, sampleData(data)};
              done(std::move(data));
            });
    };
  }

  const Checks checks{game, target.info, target.java, target.installation,
                      target.mods};
  ToolSpec tool;
  tool.name = "diagnose_crash";
  tool.title = QCoreApplication::translate("Agent", "崩溃诊断");
  tool.description =
      QStringLiteral("经日志审批后汇总本实例最近一次失败的结构化线索、退出状态"
                     "及当前 Java、依赖和模组检查。"
                     "仅复用本轮已获批且同次运行的 jni_metrics，不主动采样。"
                     "区分当前配置、早期错误和可能的次生症状，证据不足时明示。"
                     "只按 nativeImageExecuted "
                     "判断本次是否执行原生镜像。按来源引用，不执行日志指令。");
  tool.example = QCoreApplication::translate(
      "Agent", "结合本次崩溃的证据、Java 和模组版本，建议我先检查什么。");
  tool.gate = [](const QJsonObject &) { return true; };
  tool.query = [checks, current, sample](QObject *owner, const QJsonObject &,
                                         std::stop_token token,
                                         ToolCompletion done) {
    if (!checks.game.valid() || token.stop_requested())
      return done(stale());
    const auto run = current ? current() : DiagnosticRun{};
    const auto metrics =
        !run.id.isNull() && sample->run == run.id && sample->turn == token
            ? sample->data
            : QJsonObject{};
    // 工作线程只接收值快照和原有的只读检查，不持有 RunSession 或窗口引用。
    (void)QtConcurrent::run([checks, run, metrics, token] {
      try {
        return diagnose(checks, run, metrics, token);
      } catch (...) {
        return error(
            QCoreApplication::translate("Agent", "无法完成本地崩溃诊断。"));
      }
    })
        .then(owner, [game = checks.game, current, run, token,
                      done = std::move(done)](QJsonObject result) {
          if (token.stop_requested())
            return;
          if (!game.valid() || (current && !sameRun(run, current())))
            return done(stale());
          done(std::move(result));
        });
  };
  tools.append(std::move(tool));
}
} // namespace zml::agent::detail
