#include "Gui/GameLogParser.hpp"
#include "InstanceCrashEvidence_p.hpp"
#include <QDateTime>
#include <QDirListing>
#include <QJsonArray>
#include <QRegularExpression>
#include <QXmlStreamReader>
#include <algorithm>

namespace zml::agent::detail {
void CrashEvidence::note(const QString &code, const QString &source,
                         const QString &advice, qsizetype line, bool causedBy) {
  auto finding = findings.value(code).toObject();
  auto evidence = finding.value("evidence").toArray();
  QJsonObject ref{{"source", source}};
  if (line)
    ref["lineInWindow"] = line;
  if (causedBy)
    ref["causedBy"] = true;
  // 同一错误在异常链中常会反复打印。每个来源只保留一次，优先 Caused by。
  for (qsizetype i = 0; i < evidence.size(); ++i) {
    const auto existing = evidence.at(i).toObject();
    if (existing["source"] != source)
      continue;
    if (!causedBy || existing["causedBy"].toBool())
      return;
    evidence.removeAt(i);
    break;
  }
  evidence.append(ref);
  findings[code] = QJsonObject{{"evidence", evidence}, {"suggestion", advice}};
}

namespace {
struct Candidate {
  LogKind kind;
  QString path;
  qint64 modified;
  FileIdentity id;
};

QString sourceName(LogKind kind) {
  switch (kind) {
  case LogKind::Latest:
    return "latestLog";
  case LogKind::Launcher:
    return "launcherExit";
  case LogKind::Crash:
    return "crashReport";
  case LogKind::HotSpot:
    return "jvmFatal";
  }
  return {};
}

bool inRun(const DiagnosticRun &run, qint64 ms) {
  const auto duration = run.status["elapsedMs"].toInteger(-1);
  return run.startedMs > 0 && duration >= 0 && ms >= run.startedMs &&
         ms - run.startedMs <= duration;
}

// 只扫描实例根和 crash-reports 一层。目录过大或存在多个时间吻合的报告时不猜。
std::optional<Candidate> choose(CrashEvidence &out, const Folder &game,
                                LogKind kind, const DiagnosticRun &run,
                                std::stop_token token) {
  const auto key = sourceName(kind);
  out.sources[key] = "unavailable";
  const bool bound = !run.id.isNull();
  std::optional<Candidate> best;
  int count = 0;
  auto consider = [&](const QString &relative) {
    if (!validLogName(kind, relative) || !game.allows(relative))
      return;
    const QFileInfo file(QDir(game.path), relative);
    const auto id = regularFileIdentity(file.filesystemFilePath());
    if (!id || !file.isFile() || hardLinkCount(file.filesystemFilePath()) != 1)
      return;
    const auto ms = file.lastModified().toMSecsSinceEpoch();
    if (bound &&
        (!inRun(run, ms) ||
         (kind == LogKind::HotSpot &&
          relative != QString("hs_err_pid%1.log").arg(run.processId)))) {
      out.sources[key] = "outsideRun";
      return;
    }
    if (bound && kind == LogKind::Crash) {
      // Minecraft 的报告名是本地时间，精度为秒。复制过来的旧报告即使 mtime
      // 很新，也不能拼到本次启动。
      const auto recorded =
          QDateTime::fromString(
              relative.mid(QStringLiteral("crash-reports/crash-").size(), 19),
              "yyyy-MM-dd_HH.mm.ss")
              .toMSecsSinceEpoch();
      if (recorded + 999 < run.startedMs ||
          recorded - run.startedMs > run.status["elapsedMs"].toInteger(-1)) {
        out.sources[key] = "outsideRun";
        return;
      }
    }
    ++count;
    if (!best || ms > best->modified ||
        (ms == best->modified && relative > best->path))
      best = Candidate{kind, relative, ms, *id};
  };
  if (kind == LogKind::Latest)
    consider("logs/latest.log");
  else if (kind == LogKind::Launcher)
    consider("launcher_log.txt");
  else if (bound && kind == LogKind::HotSpot)
    consider(QString("hs_err_pid%1.log").arg(run.processId));
  else {
    const auto sub =
        kind == LogKind::Crash ? QStringLiteral("crash-reports") : QString{};
    if (!game.valid() || (!sub.isEmpty() && !game.allows(sub, true)))
      return {};
    int entries = 0;
    for (const auto &entry : QDirListing(QDir(game.path).filePath(sub))) {
      if (token.stop_requested())
        return {};
      if (++entries > 2048) {
        out.sources[key] = "directoryLimit";
        return {};
      }
      consider(sub.isEmpty() ? entry.fileName() : sub + '/' + entry.fileName());
    }
  }
  if (bound && count > 1) {
    out.sources[key] = "ambiguous";
    return {};
  }
  if (best)
    out.sources[key] = "unlinked";
  return best;
}

struct Parsed {
  QList<GameLogParser::Line> lines;
  QJsonObject stats;
};

// GameLogParser 的显示文本将 XML 的 epoch 毫秒降为本地时分秒。
// 先用原始时间排除别的运行，正文、颜色、级别和异常仍交给同一解析器。
bool excludeForeignEvents(QByteArray &bytes, const DiagnosticRun &run) {
  constexpr QByteArrayView open = "<log4j:Event";
  constexpr QByteArrayView close = "</log4j:Event>";
  bool excluded = false;
  qsizetype from = 0;
  while ((from = bytes.indexOf(open, from)) >= 0) {
    const auto end = bytes.indexOf(close, from);
    if (end < 0)
      break;
    QXmlStreamReader xml(
        bytes.mid(from, std::min<qsizetype>(4096, end - from)));
    xml.setNamespaceProcessing(false);
    if (xml.readNextStartElement() && xml.qualifiedName() == u"log4j:Event" &&
        xml.attributes().hasAttribute("timestamp")) {
      bool ok = false;
      const auto ms = xml.attributes().value("timestamp").toLongLong(&ok);
      if (!ok || !inRun(run, ms)) {
        std::replace_if(
            bytes.begin() + from, bytes.begin() + end + close.size(),
            [](char c) { return c != '\n'; }, ' ');
        excluded = true;
      }
    }
    from = end + close.size();
  }
  return excluded;
}

Parsed parseWindow(LogWindow window, LogKind kind, const DiagnosticRun &run) {
  const bool tail = kind == LogKind::Latest || kind == LogKind::Launcher;
  auto &bytes = window.bytes;
  const auto size = bytes.size();
  bytes.replace("\r\n", "\n").replace('\r', '\n');
  if (window.truncated) {
    // 丢弃被窗口切开的行，防止把隐私字段后半段当成独立消息。
    if (tail)
      bytes.remove(0, bytes.contains('\n') ? bytes.indexOf('\n') + 1
                                           : bytes.size());
    else
      bytes.truncate(bytes.lastIndexOf('\n') + 1);
  }
  if (bytes.isEmpty() || bytes.contains('\0') || !bytes.isValidUtf8())
    return {};
  if (!bytes.endsWith('\n'))
    bytes += '\n';
  constexpr int maxLines = 4096;
  const auto lines = bytes.count('\n');
  if (lines > maxLines) {
    qsizetype edge = 0;
    const auto skip = tail ? lines - maxLines : maxLines;
    for (qsizetype i = 0; i < skip; ++i)
      edge = bytes.indexOf('\n', edge) + 1;
    if (tail)
      bytes.remove(0, edge);
    else
      bytes.truncate(edge);
  }
  // 单行过长时舍弃整行，不截出可能具有另一种含义的前缀。
  bool discarded = false;
  for (qsizetype start = 0; start < bytes.size();) {
    const auto end = bytes.indexOf('\n', start);
    if (end - start > 4096) {
      std::fill(bytes.begin() + start, bytes.begin() + end, ' ');
      discarded = true;
    }
    start = end + 1;
  }
  const bool excluded = kind == LogKind::Latest && !run.id.isNull() &&
                        excludeForeignEvents(bytes, run);
  GameLogParser parser;
  auto parsed = parser.append(bytes, true);
  if (parsed.size() > maxLines) {
    parsed = tail ? parsed.last(maxLines) : parsed.first(maxLines);
    discarded = true;
  }
  QJsonObject stats{
      {"bytesChecked", size},
      {"window", tail ? "tail" : "head"},
      {"truncated", window.truncated || lines > maxLines || discarded}};
  if (excluded)
    stats["excludedOtherRun"] = true;
  return {std::move(parsed), stats};
}

struct Signature {
  QRegularExpression pattern;
  QString code, advice;
};

void classify(CrashEvidence &out, const QString &text, const QString &key,
              qsizetype n) {
  static const QList<Signature> rules{
      {QRegularExpression(
           R"(\bOutOfMemoryError\b|\bGC overhead limit exceeded\b)"),
       "outOfMemory",
       QStringLiteral(
           "核对错误类型、堆上限和实际占用，区分堆、直接内存和原生内存耗尽。")},
      {QRegularExpression(
           R"(\bUnsupportedClassVersionError\b|compiled by a more recent version of the Java Runtime)"),
       "classVersion",
       QStringLiteral(
           "对照运行时 Java 与游戏、加载器和相关模组要求的主版本。")},
      {QRegularExpression(
           R"(\b(?:NoClassDefFoundError|ClassNotFoundException)\b)"),
       "classLoading",
       QStringLiteral(
           "核对缺失类所属依赖和模组清单，并检查更早的初始化异常。")},
      {QRegularExpression(
           R"(\b(?:NoSuchMethodError|NoSuchFieldError|AbstractMethodError)\b)"),
       "binaryCompatibility",
       QStringLiteral(
           "核对调用方与依赖的版本组合，检查是否同时加载了多个版本。")},
      {QRegularExpression(
           R"(\b(?:MixinApplyError|InvalidMixinException|MixinTransformerError|InjectionError)\b|Mixin apply failed)"),
       "mixin",
       QStringLiteral("核对异常链中涉及的模组、目标游戏和加载器版本，不能据此认"
                      "定某个模组有错。")},
      {QRegularExpression(
           R"(\b(?:Incompatible mods found|ModResolutionException|ModLoadingException)\b)"),
       "modResolution",
       QStringLiteral("查看加载器列出的版本约束和前置关系，核对启用状态。")},
      {QRegularExpression(
           R"(\bMissing mandatory dependencies\b|\b(?:requires|depends on)\b.*\b(?:missing|not installed|not present)\b)"),
       "missingModDependency",
       QStringLiteral(
           "对照声明的必需前置和当前索引，区分未安装、禁用和版本不符。")},
      {QRegularExpression(R"(\bUnsatisfiedLinkError\b)"), "nativeLibrary",
       QStringLiteral("核对运行时架构和本地原生库完整性。")},
      {QRegularExpression(R"(\bGLFW error\b|Failed to create window)"),
       "graphics",
       QStringLiteral(
           "核对图形驱动和所需 OpenGL 版本，检查窗口初始化阶段的报错。")}};
  for (const auto &rule : rules)
    if (text.contains(rule.pattern))
      out.note(rule.code, key, rule.advice, n, text.startsWith("Caused by:"));
  static const QRegularExpression id(
      R"((?:^-- MOD |(?:Mod ID|Requested by):\s*['"]?|\bMod\s+(?:'[^']{1,64}' \()?|\brequires\s+(?!version\b|any\b)|\()([a-z][a-z0-9_-]{1,47})(?=[ )'",]|$))");
  if (text.contains("Mod ") || text.contains("requires ") ||
      text.startsWith("-- MOD ") || text.contains("Mod ID:") ||
      text.contains("Requested by:")) {
    auto matches = id.globalMatch(text);
    while (matches.hasNext() && out.mentionedMods.size() < 24)
      out.mentionedMods.insert(matches.next().captured(1));
  }
}

void reportDetails(CrashEvidence &out, const QString &line) {
  // 仅解析固定格式的数字，绝不转发供应商、JVM 参数、环境、玩家和世界信息。
  static const QRegularExpression version(
      R"(\A(Minecraft Version|Java Version): ([0-9][0-9._+]{0,23})(?:, [^,]{1,96})?\z)");
  static const QRegularExpression loader(
      R"(\A(fabricloader: Fabric Loader |quilt_loader: Quilt Loader |Forge: (?:net\.minecraftforge:)?|NeoForge: (?:net\.neoforged:)?)([0-9][0-9._+]{0,23})\z)");
  static const QRegularExpression heap(
      R"(\AMemory: (\d{1,15}) bytes \(\d+ MiB\) / (\d{1,15}) bytes \(\d+ MiB\) up to (\d{1,15}) bytes \(\d+ MiB\)\z)");
  const auto mem = heap.match(line);
  if (mem.hasMatch()) {
    const auto free = mem.captured(1).toLongLong();
    const auto committed = mem.captured(2).toLongLong();
    const auto maximum = mem.captured(3).toLongLong();
    if (free <= committed && committed <= maximum && maximum > 0)
      out.observed["heapBytes"] = QJsonObject{{"used", committed - free},
                                              {"committed", committed},
                                              {"max", maximum}};
    return;
  }
  const auto value = logExcerpt(line);
  const auto runtime = version.match(value);
  if (runtime.hasMatch())
    out.observed[runtime.captured(1) == "Java Version" ? "java" : "minecraft"] =
        runtime.captured(2);
  const auto match = loader.match(value);
  if (match.hasMatch()) {
    const auto name = match.captured(1);
    auto loaders = out.observed.value("loaders").toObject();
    loaders[name.startsWith("fabric")     ? "Fabric"
            : name.startsWith("quilt")    ? "Quilt"
            : name.startsWith("NeoForge") ? "NeoForge"
                                          : "Forge"] = match.captured(2);
    out.observed["loaders"] = loaders;
  }
}

// 追加写入或拷贝的 latest.log 可能包含其他运行。时间按本地日志精度
// 匹配，只有时分秒时也允许跨午夜。没有时间的栈帧继承上一条记录。
std::optional<bool> recordInRun(const QString &line, const DiagnosticRun &run) {
  static const QRegularExpression stamp(
      R"(\A\s*\[?(?:(\d{4}-\d\d-\d\d|\d{1,2}[a-zA-Z]{3}\d{4})[ T])?(\d{1,2}:\d\d:\d\d)(?:[.,](\d{1,6}))?(?:\]|\s))");
  const auto match = stamp.match(line);
  if (!match.hasMatch())
    return {};
  const auto time = QTime::fromString(match.captured(2), "H:mm:ss");
  const auto start = QDateTime::fromMSecsSinceEpoch(run.startedMs);
  const auto dateText = match.captured(1);
  const bool timeOnly = dateText.isEmpty();
  const auto date = timeOnly ? start.date()
                    : dateText.contains('-')
                        ? QDate::fromString(dateText, Qt::ISODate)
                        : QDate::fromString(dateText, "dMMMyyyy");
  auto event = QDateTime(date, time);
  if (!event.isValid())
    return false;
  // 只有秒精度的记录可与整秒区间相交。毫秒精度不能放宽到整秒。
  const auto fraction = match.captured(3).left(3);
  const int precision[] = {1000, 100, 10, 1};
  const int resolution = precision[fraction.size()];
  event = event.addMSecs(fraction.toInt() * resolution);
  if (timeOnly && event.toMSecsSinceEpoch() + resolution <= run.startedMs)
    event = event.addDays(1);
  const auto ms = event.toMSecsSinceEpoch();
  return ms + resolution > run.startedMs &&
         ms - run.startedMs <= run.status["elapsedMs"].toInteger(-1);
}

// 顺序只在同一文件的保留窗口中成立。只把相邻的异常和显示错误的栈帧配对，
// 避免将任意 NullPointerException 误诊为原生库初始化失败。
struct FailureOrder {
  qsizetype initException = 0, firstNative = 0;
  qsizetype npe = 0, display = 0, displayNpe = 0, displayContext = 0;

  void observe(const QString &text, qsizetype n) {
    static const QRegularExpression native(
        R"((?:\b(?:Failed|Unable) to (?:initialize|load|locate) (?:the )?(?:LWJGL|GLFW|native librar\w*|liblwjgl)|\b(?:LWJGL|GLFW)\b.{0,60}\b(?:initialization failed|failed to (?:initialize|load))\b|(?:UnsatisfiedLinkError|Could not initialize class|Failed to locate library).{0,100}(?:lwjgl|glfw)))",
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression failure(
        R"(\b(?:ExceptionInInitializerError|UnsatisfiedLinkError)\b)");
    static const QRegularExpression lwjgl(
        R"(\bat org\.lwjgl\.(?:system|glfw|opengl)\.[A-Za-z0-9_$.<>]+\()");
    static const QRegularExpression reporting(
        R"((?:\b(?:display|show|render)(?:Loading|ModLoading|Fatal|Early|Startup)?(?:Error|Exception|Crash)(?:Screen|Window|Dialog|Report|Message|s)?\b|\b(?:show|display|render)(?:ing)? (?:the |an? )?(?:error|crash report)\b))",
        QRegularExpression::CaseInsensitiveOption);
    if (text.contains(failure))
      initException = n;
    if (!firstNative) {
      if (text.contains(native))
        firstNative = n;
      else if (initException && n - initException <= 5 && text.contains(lwjgl))
        firstNative = initException;
    }
    static const QRegularExpression nullPointer(R"(\bNullPointerException\b)");
    if (text.contains(nullPointer))
      npe = n;
    if (text.contains(reporting))
      display = n;
    if (!displayNpe && display && npe && qAbs(display - npe) <= 4) {
      displayNpe = npe;
      displayContext = display;
    }
  }

  void finish(CrashEvidence &out, const QString &source) const {
    if (firstNative)
      out.note("nativeInitialization", source,
               QStringLiteral(
                   "先核对 LWJGL 或原生库初始化、平台架构与原生依赖完整性。"),
               firstNative);
    if (!displayNpe) {
      if (npe)
        out.note(
            "nullPointer", source,
            QStringLiteral(
                "空指针异常本身不能确定起因，需核对同次运行更早的异常链。"),
            npe);
      return;
    }
    out.note("errorDisplayNpe", source,
             QStringLiteral("错误展示路径出现空指针异常，可能掩盖先前错误。单凭"
                            "此异常无法确认起因。"),
             displayNpe);
    if (firstNative && firstNative < displayNpe)
      out.sequence[source] = QJsonObject{{"first", "nativeInitialization"},
                                         {"firstLine", firstNative},
                                         {"later", "errorDisplayNpe"},
                                         {"laterLine", displayNpe},
                                         {"displayContextLine", displayContext},
                                         {"relationship", "possiblySecondary"}};
  }
};

QString diagnosticText(QString line) {
  // Java 9+ 的命名模块前缀会带有 / 和 @。只识别这两组已知栈帧，
  // 不扩展已有摘录工具的路径或敏感字段策略。
  static const QRegularExpression module(
      R"(\A\s*at (?:(?:MC-BOOTSTRAP|TRANSFORMER)/)?[A-Za-z0-9._-]{1,64}(?:@[0-9][A-Za-z0-9._+-]{0,31})?/(?=(?:org\.lwjgl\.|net\.neoforged\.)))");
  if (line.contains('/') && !sensitive(line))
    line.replace(module, "at ");
  // 缺失类名也可能以 JVM 内部格式出现。只规范化严格匹配的类名。
  static const QRegularExpression classPath(
      R"(\bNoClassDefFoundError:\s+((?:[A-Za-z_$][\w$]*/)+[A-Za-z_$][\w$]*)\s*\z)");
  const auto match = classPath.match(line);
  if (match.hasMatch())
    line.replace(match.capturedStart(1), match.capturedLength(1),
                 match.captured(1).replace('/', '.'));
  return logExcerpt(std::move(line));
}

void analyze(CrashEvidence &out, const Parsed &doc, LogKind kind,
             const DiagnosticRun &run, std::stop_token token) {
  const auto key = sourceName(kind);
  auto stats = doc.stats;
  if (doc.lines.isEmpty()) {
    out.sources[key] = "unreadable";
    return;
  }
  if (kind == LogKind::Launcher) {
    // 该文件可能跨多次启动。仅取末次明确的退出行，不合并其余任意日志。
    static const QRegularExpression exit(
        R"(\A(?:(?:Game|Minecraft|Minecraft process|Process) (?:exited|finished) with (?:exit )?code[: ]+|Game ended with bad state \(exit code )(-?\d{1,10})\)?\.?\z)",
        QRegularExpression::CaseInsensitiveOption);
    for (qsizetype i = doc.lines.size(); i-- > 0;) {
      if (token.stop_requested())
        return;
      const auto match = exit.match(logExcerpt(doc.lines.at(i).text));
      bool ok = false;
      const auto code = match.captured(1).toInt(&ok);
      if (!ok)
        continue;
      if (!run.id.isNull() &&
          !recordInRun(doc.lines.at(i).text, run).value_or(true)) {
        out.sources[key] = "outsideRun";
        return;
      }
      if (!run.id.isNull() && run.status["exitCode"] != code) {
        out.sources[key] = "exitMismatch";
        return;
      }
      stats["exitCode"] = code;
      if (code)
        out.note("nonzeroExit", key,
                 QStringLiteral(
                     "退出码只说明异常结束，请结合具体异常或崩溃报告排查。"),
                 i + 1);
      out.sources[key] = stats;
      return;
    }
    out.sources[key] = "noExitRecord";
    return;
  }
  if (kind == LogKind::Crash &&
      doc.lines.first().text.trimmed() != "---- Minecraft Crash Report ----") {
    out.sources[key] = "unrecognized";
    return;
  }
  if (kind == LogKind::HotSpot) {
    bool fatal = false;
    static const QRegularExpression pid(R"(\bpid\s*=\s*(\d{1,10})\b)");
    for (const auto &line :
         doc.lines.first(std::min<qsizetype>(12, doc.lines.size()))) {
      fatal |= line.text.startsWith("# A fatal error has been detected by the "
                                    "Java Runtime Environment") ||
               line.text.startsWith("# There is insufficient memory for the "
                                    "Java Runtime Environment");
      const auto process = pid.match(line.text);
      if (!run.id.isNull() && process.hasMatch() &&
          process.captured(1).toLongLong() != run.processId) {
        out.sources[key] = "pidMismatch";
        return;
      }
    }
    if (!fatal) {
      out.sources[key] = "unrecognized";
      return;
    }
    out.note("jvmFatal", key,
             QStringLiteral(
                 "检查 JVM "
                 "致命错误类型、原生库与驱动版本，不能仅据此归因于某个模组。"));
  }
  FailureOrder order;
  bool currentRecord = true;
  for (qsizetype i = 0; i < doc.lines.size(); ++i) {
    if (token.stop_requested())
      return;
    const auto &line = doc.lines.at(i);
    if (kind == LogKind::Latest && !run.id.isNull()) {
      if (const auto belongs = recordInRun(line.text, run))
        currentRecord = *belongs;
      if (!currentRecord) {
        stats["excludedOtherRun"] = true;
        continue;
      }
    }
    if (line.text.size() > 1536) {
      stats["truncated"] = true;
      continue;
    }
    if (kind == LogKind::HotSpot) {
      // 只读 HotSpot 文件开头的错误类别，详细区可能有命令行和环境变量。
      if (i >= 20)
        break;
      static const QRegularExpression signal(
          R"(\A#\s+(SIGSEGV|SIGBUS|SIGILL|SIGFPE|EXCEPTION_ACCESS_VIOLATION)\b)");
      const auto match = signal.match(line.text);
      if (match.hasMatch())
        stats["signal"] = match.captured(1);
      if (line.text.startsWith("# Native memory allocation") ||
          line.text.startsWith("# There is insufficient memory"))
        out.note(
            "nativeMemory", key,
            QStringLiteral(
                "核对系统可用内存、提交限制和堆外占用，避免仅增大 Java 堆。"),
            i + 1);
      continue;
    }
    if (kind == LogKind::Latest && (line.level == GameLogParser::Info ||
                                    line.level == GameLogParser::Warn ||
                                    line.level == GameLogParser::Debug ||
                                    line.level == GameLogParser::Trace))
      continue;
    if (kind == LogKind::Crash)
      reportDetails(out, line.text.trimmed());
    const auto text = diagnosticText(line.text);
    if (!text.isEmpty()) {
      classify(out, text, key, i + 1);
      order.observe(text, i + 1);
    }
  }
  order.finish(out, key);
  out.sources[key] = stats;
}

bool references(const Parsed &latest, const Candidate &report,
                const Folder &game) {
  if (report.kind != LogKind::Crash)
    return false;
  for (auto it = latest.lines.crbegin(); it != latest.lines.crend(); ++it) {
    if (it->text.size() > 1536 ||
        (it->level != GameLogParser::Fatal &&
         it->level != GameLogParser::Error && !it->text.startsWith("#@!@#")))
      continue;
    auto text = it->text.trimmed().replace('\\', '/');
    static const QRegularExpression marker(
        R"((?:^|\s)Crash report saved to:\s*(?:#@!@#\s*)?(.+)\z)");
    const auto match = marker.match(text);
    if (match.hasMatch() && !text.contains("[CHAT]", Qt::CaseInsensitive)) {
      const auto path = match.captured(1);
      return path == report.path || path == "./" + report.path ||
             path == QDir(game.path).filePath(report.path);
    }
  }
  return false;
}
} // namespace

void collectCrashEvidence(CrashEvidence &out, const Folder &game,
                          const DiagnosticRun &run, std::stop_token token) {
  const bool bound = !run.id.isNull();
  if (bound &&
      (!run.processId || !run.startedMs ||
       run.status["stopRequested"].toBool() ||
       (!run.status["active"].toBool() && !run.status["failed"].toBool() &&
        run.status["exitCode"] == 0))) {
    out.sources["files"] = "noMatchingFailure";
    return;
  }
  QList<Candidate> files;
  for (auto kind :
       {LogKind::Crash, LogKind::HotSpot, LogKind::Latest, LogKind::Launcher}) {
    if (token.stop_requested())
      return;
    if (auto file = choose(out, game, kind, run, token))
      files.append(*file);
  }
  if (files.isEmpty())
    return;
  auto read = [&](const Candidate &file) -> Parsed {
    auto window = readLogWindow(game, file.kind, file.path);
    if (!window || window->id != file.id || window->modifiedMs != file.modified)
      return {};
    return parseWindow(std::move(*window), file.kind, run);
  };
  if (bound) {
    out.sources["correlation"] = "processWindow";
    for (const auto &file : std::as_const(files)) {
      if (token.stop_requested())
        return;
      analyze(out, read(file), file.kind, run, token);
    }
    return;
  }
  // 启动器重启后没有可信运行边界。只分析最新一份；唯一的例外是日志明确
  // 提及同名且时间相近的本地报告。绝不按日志中给出的路径打开文件。
  const auto &primary =
      *std::ranges::max_element(files, {}, &Candidate::modified);
  const auto latest =
      std::ranges::find(files, LogKind::Latest, &Candidate::kind);
  const auto crash = std::ranges::find(files, LogKind::Crash, &Candidate::kind);
  if ((primary.kind == LogKind::Latest || primary.kind == LogKind::Crash) &&
      latest != files.end() && crash != files.end() &&
      qAbs(latest->modified - crash->modified) <= 120000) {
    const auto parsed = read(*latest);
    if (references(parsed, *crash, game)) {
      out.sources["correlation"] = "explicitReportReference";
      analyze(out, parsed, latest->kind, run, token);
      if (!token.stop_requested())
        analyze(out, read(*crash), crash->kind, run, token);
      return;
    }
    if (primary.kind == LogKind::Latest) {
      out.sources["correlation"] = "singleFile";
      return analyze(out, parsed, primary.kind, run, token);
    }
  }
  out.sources["correlation"] = "singleFile";
  analyze(out, read(primary), primary.kind, run, token);
}
} // namespace zml::agent::detail
