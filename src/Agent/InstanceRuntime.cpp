#include "AppContext/AppContext.hpp"
#include "GameRunner/RunSessionManager.hpp"
#include "InstanceTools_p.hpp"
#include <QCoreApplication>
#include <QJsonArray>
#include <QMetaEnum>
#include <QRegularExpression>
#include <QThread>
#include <QtConcurrentRun>
#include <algorithm>

namespace zml::agent::detail {
namespace {
using Phase = RunSession::Phase;
using Review = std::expected<ToolReview, QJsonObject>;

struct Sessions {
  QPointer<RunSessionManager> manager;
  Folder game;

  // 与首页的会话选择框无关。只在 GUI 线程按真实目录和本次运行 ID 定位。
  RunSession *current() const {
    if (!manager || manager->thread() != QThread::currentThread() ||
        !game.valid())
      return nullptr;
    return manager->find(QDir(game.path));
  }
};

QJsonObject status(RunSession *session) {
  if (!session)
    return {{"active", false}, {"phase", "None"}, {"jniMonitorActive", false}};
  const auto phase =
      QMetaEnum::fromType<Phase>().valueToKey(int(session->phase()));
  QJsonObject result{
      {"active", session->active()},
      {"phase", QString::fromLatin1(phase)},
      {"mode", session->usesGraalVM() ? "graalvm" : session->mode()},
      {"processStarted", session->processId() > 0},
      {"elapsedMs", session->elapsedMs()},
      {"stopRequested", session->stopped()},
      {"failed", !session->error().isEmpty()},
      {"jniMonitorActive", session->controller().runtimeMonitorActive()}};
  if (session->exitCode())
    result["exitCode"] = *session->exitCode();
  return result;
}

// 上游可能扩展诊断包。只转发白名单中的整数和布尔值，绝不直接回传原始包。
QJsonObject metrics(const QJsonObject &raw) {
  QJsonObject sample{{"jvmti", raw["jvmti"].toBool()}};
  for (const auto *field :
       {"uptimeMs", "heapUsed", "heapCommitted", "heapMax", "nonHeapUsed",
        "threads", "loadedClasses", "gcCount", "gcTimeMs"})
    sample[field] = qMax<qint64>(-1, raw[field].toInteger(-1));
  return sample;
}

QJsonObject summarize(const QList<QJsonObject> &samples) {
  const auto &first = samples.first(), &last = samples.last();
  QJsonObject result{{"latest", last},
                     {"samples", samples.size()},
                     {"windowMs", last["uptimeMs"].toInteger() -
                                      first["uptimeMs"].toInteger()}};
  if (samples.size() > 1) {
    QJsonObject changes;
    for (const auto *field :
         {"heapUsed", "gcCount", "gcTimeMs", "threads", "loadedClasses"})
      if (first[field].toInteger() >= 0 && last[field].toInteger() >= 0)
        changes[field] = last[field].toInteger() - first[field].toInteger();
    result["delta"] = changes;
    qint64 peak = -1;
    for (const auto &sample : samples)
      peak = qMax(peak, sample["heapUsed"].toInteger());
    result["peakHeapUsed"] = peak;
  }
  return result;
}

// 自定义线程名可以包含玩家、服务器或任意文本。只保留常见的运行时名称。
QString threadLabel(const QString &name) {
  static const QRegularExpression known(QStringLiteral(
      R"(\A(?:ZML game main|Render thread|Server thread|Client thread|main|Reference Handler|Finalizer|Signal Dispatcher|Common-Cleaner|Notification Thread|Attach Listener|DestroyJavaVM|Timer-\d+|Thread-\d+|Worker-(?:Main|Resource|Bootstrap)-\d+|ForkJoinPool-(?:commonPool|\d+)-worker-\d+|pool-\d+-thread-\d+|Netty (?:Client|Server) IO #\d+)\z)"));
  return known.match(name).hasMatch() ? name : QCoreApplication::translate("Agent", "[已隐藏]");
}

QJsonObject filterSnapshot(const QJsonObject &raw, std::stop_token token) {
  if (raw.contains("error") || !raw["threads"].isArray())
    return error(QCoreApplication::translate("Agent", "无法获取 Java 线程信息。当前 JVM 可能不支持 JVMTI。请打开「首页 → 启动与运行 → 运行监控」查看详情。"));
  static const QSet<QString> states{"BLOCKED", "WAITING", "TIMED_WAITING",
                                    "RUNNABLE", "TERMINATED"};
  static const QRegularExpression method(
      R"(\A(?:[A-Za-z_$][A-Za-z0-9_$]*\.)+(?:[A-Za-z_$][A-Za-z0-9_$]*|<init>|<clinit>)\z)");
  QJsonObject counts;
  QJsonArray threads;
  for (const auto &value : raw["threads"].toArray()) {
    if (token.stop_requested() || threads.size() >= 256)
      break;
    const auto item = value.toObject();
    auto state = item["state"].toString();
    if (!states.contains(state))
      state = "UNKNOWN";
    counts[state] = counts.value(state).toInt() + 1;
    QJsonArray frames;
    for (const auto &frame : item["frames"].toArray()) {
      if (frames.size() >= 32)
        break;
      const auto text = frame.toString();
      frames.append(text.size() <= 160 && method.match(text).hasMatch() &&
                            !sensitive(text)
                        ? text
                        : QCoreApplication::translate("Agent", "[已隐藏]"));
    }
    threads.append(
        QJsonObject{{"index", threads.size()},
                    {"name", threadLabel(item["name"].toString())},
                    {"state", state},
                    {"frames", frames},
                    {"truncated", item["depthLimitReached"].toBool()}});
  }
  const auto total = qMax<qsizetype>(threads.size(), raw["total"].toInt());
  return {{"total", total},
          {"captured", threads.size()},
          {"states", counts},
          {"truncated", raw["truncated"].toBool() || total > threads.size()},
          {"threads", threads}};
}

QJsonObject threadPage(QJsonObject snapshot, const QJsonObject &args) {
  if (snapshot.contains("error"))
    return snapshot;
  const auto filter = args["query"].toString().trimmed();
  const auto state = args["state"].toString();
  const auto depth = args["depth"].toInt(5);
  const auto offset = args["offset"].toInt();
  QJsonArray rows;
  int matches = 0;
  for (const auto &value : snapshot.take("threads").toArray()) {
    auto row = value.toObject();
    if (!state.isEmpty() && row["state"] != state)
      continue;
    const auto frames = row.take("frames").toArray();
    if (!filter.isEmpty() &&
        !row["name"].toString().contains(filter, Qt::CaseInsensitive) &&
        !std::ranges::any_of(frames, [&](const QJsonValue &frame) {
          return frame.toString().contains(filter, Qt::CaseInsensitive);
        }))
      continue;
    if (matches++ < offset || rows.size() >= 8)
      continue;
    QJsonArray top;
    for (int i = 0; i < depth && i < frames.size(); ++i)
      top.append(frames.at(i));
    row["frames"] = top;
    row["truncated"] = row["truncated"].toBool() || frames.size() > depth;
    rows.append(row);
  }
  snapshot["matches"] = matches;
  snapshot["threads"] = rows;
  if (offset + rows.size() < matches)
    snapshot["nextOffset"] = offset + rows.size();
  return snapshot;
}

struct ThreadSample {
  QUuid run;
  QJsonObject filtered;
};

// 每条用户消息的工具持有同一份快照，翻页和筛选不会再次暂停 JVM。
void monitor(const Sessions &sessions,
             const std::shared_ptr<ThreadSample> &sample, QObject *owner,
             const QJsonObject &args, std::stop_token token,
             ToolCompletion done) {
  auto *session = sessions.current();
  if (!session || !session->active() ||
      !session->controller().runtimeMonitorActive())
    return done(
        error(QCoreApplication::translate("Agent", "要查看 Java 运行数据，请在「启动设置」中取消勾选「使用 GraalVM 启动」，将运行方式设为「ZML Host」，保存后重新启动游戏。")));
  const auto id = session->id();
  if (sample && !sample->run.isNull()) {
    if (sample->run != id || sample->filtered.isEmpty())
      return done(error(QCoreApplication::translate("Agent", "运行数据还未就绪、请求已超时或游戏已切换，请稍后重新查询。")));
    return done(threadPage(sample->filtered, args));
  }
  auto &controller = session->controller();
  auto *timer = new QTimer(owner);
  const auto seconds = args["seconds"].toInt();
  timer->start(5000 + seconds * 1000);
  auto finish = [timer, sessions, id, token, source = QPointer(&controller),
                 done = std::move(done)](QJsonObject result) {
    if (!timer->isActive())
      return;
    timer->stop();
    timer->deleteLater();
    if (token.stop_requested())
      return;
    auto *entry = source ? sessions.current() : nullptr;
    if (!entry || entry->id() != id ||
        !entry->controller().runtimeMonitorActive())
      return done(error(QCoreApplication::translate("Agent", "运行会话已结束或变化，本次采样失效。")));
    done(std::move(result));
  };
  QObject::connect(timer, &QTimer::timeout, timer, [finish] {
    finish(error(QCoreApplication::translate("Agent", "JVM 未在时限内响应，未使用历史数据。")));
  });
  QObject::connect(&controller, &QObject::destroyed, timer,
                   [finish] { finish(error(QCoreApplication::translate("Agent", "运行监控已关闭。"))); });
  QObject::connect(&controller, &OfflineLaunchController::phaseChanged, timer,
                   [finish](Phase phase) {
                     if (phase != Phase::Running)
                       finish(error(QCoreApplication::translate("Agent", "游戏正在停止或已退出。")));
                   });
  if (!sample) {
    QObject::connect(
        &controller, &OfflineLaunchController::metricsUpdated, timer,
        [finish, seconds, token,
         samples = QList<QJsonObject>{}](const QJsonObject &raw) mutable {
          if (token.stop_requested())
            return;
          const auto sample = metrics(raw);
          const auto time = sample["uptimeMs"].toInteger();
          if (time < 0 || (!samples.isEmpty() &&
                           time <= samples.last()["uptimeMs"].toInteger()))
            return;
          samples.append(sample);
          if (time - samples.first()["uptimeMs"].toInteger() >= seconds * 1000)
            finish(summarize(samples));
        });
    return;
  }
  sample->run = id;
  QObject::connect(
      &controller, &OfflineLaunchController::threadSnapshotReady, timer,
      [sample, args, timer, token, finish](const QJsonObject &raw) {
        if (token.stop_requested() || !timer->isActive())
          return;
        (void)QtConcurrent::run(
            [raw, token] { return filterSnapshot(raw, token); })
            .then(timer,
                  [sample, args, timer, token, finish](QJsonObject result) {
                    if (token.stop_requested() || !timer->isActive())
                      return;
                    sample->filtered = std::move(result);
                    finish(threadPage(sample->filtered, args));
                  });
      },
      Qt::SingleShotConnection);
  if (!controller.requestThreadSnapshot())
    finish(error(QCoreApplication::translate("Agent", "暂时无法获取线程快照。上一次请求可能还在进行，请稍后重试。")));
}

// 仅在本机比较启动配置。工作线程不访问 AppContext
// 或账号，审阅和模型均不包含账号标识。
struct LaunchSettings {
  QString account, java, preferred, mode;
  VersionSpec version;
  QList<QStringList> jvm;
  bool native, install, update;
  bool operator==(const LaunchSettings &) const = default;
};

LaunchSettings settingsFor(const AppContext &context, const Instance &instance,
                           const QString &mode) {
  const auto &settings = context.settings;
  LaunchSettings result{instance.selectedOnlineAccount.isEmpty()
                            ? settings.defaultAccount
                            : instance.selectedOnlineAccount,
                        instance.selectedJvm,
                        settings.preferredJava,
                        mode,
                        instance.requiredVersion,
                        {},
                        instance.useGraalVM,
                        settings.autoInstallJava,
                        settings.autoUpdateJava};
  for (const auto &group : instance.jvmArguments)
    result.jvm.append(group.arguments);
  return result;
}

QJsonObject failed(const QString &message) {
  return {{"status", "failed"}, {"changed", false}, {"error", message}};
}

QJsonObject start(const Sessions &sessions, const AppContext &context,
                  const LaunchSettings &expected, const QString &mode) {
  const auto account =
      std::ranges::find_if(context.OnlineProfiles, [&](const auto &profile) {
        return !profile.uuid.isNull() &&
               profile.uuid.toString(QUuid::Id128)
                       .compare(expected.account, Qt::CaseInsensitive) == 0;
      });
  if (account == context.OnlineProfiles.cend())
    return failed(QCoreApplication::translate("Agent", "请先在「设置 → 游戏账号」登录微软账号，再到该实例的「启动设置」选择并保存账号。"));
  for (const auto &directory : context.minecraftDirs) {
    for (const auto &candidate : directory.instances) {
      if (candidate.directory.absolutePath() != sessions.game.path)
        continue;
      if (settingsFor(context, candidate, directory.launchMode) != expected)
        return failed(QCoreApplication::translate("Agent", "启动设置已变化，请重新核对。"));
      auto root = directory;
      root.launchMode = mode;
      auto instance = candidate;
      instance.quickPlayMultiplayer.clear();
      const auto started = sessions.manager->start(root, instance, *account);
      if (!started)
        return failed(QCoreApplication::translate("Agent", "启动请求被拒绝，请检查账号、实例占用和启动设置。"));
      const auto *entry = sessions.manager->find(*started);
      if (!entry || (!entry->active() && entry->exitCode() != 0))
        return failed(QCoreApplication::translate("Agent", "启动失败。请在首页选中该实例，打开「启动与运行 → 启动诊断」查看原因。"));
      return {{"status", "applied"},
              {"kind", "run"},
              {"action", "start"},
              {"requestSubmitted", true},
              {"mode", mode}};
    }
  }
  return failed(QCoreApplication::translate("Agent", "原实例已不在目录列表中。"));
}

ReviewTool controls(const Sessions &sessions, const AppContext &context,
                    const Instance &instance, const QString &defaultMode,
                    const std::function<bool()> &ready) {
  const auto *current = sessions.current();
  const auto id = current && current->active() ? current->id() : QUuid{};
  const auto expected = settingsFor(context, instance, defaultMode);
  const bool hasAccount =
      (!ready || ready()) && !expected.account.isEmpty() &&
      std::ranges::any_of(context.OnlineProfiles, [&](const auto &profile) {
        return !profile.uuid.isNull() &&
               profile.uuid.toString(QUuid::Id128)
                       .compare(expected.account, Qt::CaseInsensitive) == 0;
      });
  // GUI 线程在确认时重新解析原账号与实例。只有 RunSessionManager 可刷新及启动。
  const auto submit = [sessions, id, &context, ready,
                       expected](const QString &mode, std::stop_token token) {
    if (token.stop_requested() || !sessions.manager ||
        sessions.manager->thread() != QThread::currentThread() ||
        !sessions.game.valid())
      return failed(QCoreApplication::translate("Agent", "实例已变化或运行服务已关闭。"));
    auto *entry = sessions.current();
    if (!id.isNull()) {
      if (!entry || entry->id() != id || !entry->active() || entry->stopped())
        return failed(QCoreApplication::translate("Agent", "原来的游戏已退出或已切换，其他正在运行的游戏未受影响。"));
      sessions.manager->stop(id);
      return QJsonObject{{"status", "applied"},
                         {"kind", "run"},
                         {"action", "stop"},
                         {"requestSubmitted", true}};
    }
    if ((entry && entry->active()) || (ready && !ready()))
      return failed(QCoreApplication::translate("Agent", "启动器忙、账号尚未就绪或实例已在运行。"));
    return start(sessions, context, expected, mode);
  };
  return [submit, id, defaultMode, hasAccount, native = expected.native,
          version = publicLabel(expected.version.minecraftVersion),
          invalid = instance.versionError.has_value()](
             const QJsonObject &args, std::stop_token) -> Review {
    const bool stop = args["action"] == "stop";
    const auto mode = args["mode"].toString(defaultMode);
    if (stop && (id.isNull() || args.contains("mode")))
      return std::unexpected(error(QStringLiteral("停止需要活动会话且只接受 action。")));
    if (!stop && (!id.isNull() || !LaunchModes::parse(mode) || invalid ||
                  version.isEmpty()))
      return std::unexpected(
          error(QCoreApplication::translate("Agent", "实例可能正在启动或运行，或启动配置无效。请核对运行状态和关联的游戏版本。")));
    if (!stop && !hasAccount)
      return std::unexpected(
          error(QCoreApplication::translate("Agent", "请先在「设置 → 游戏账号」登录微软账号，再将其设为默认账号或选作此实例的启动账号。")));
    if (!stop && native && args.contains("mode"))
      return std::unexpected(
          error(QCoreApplication::translate("Agent", "此实例已启用 GraalVM。如需为本次启动指定 Java 运行方式，请在「启动设置」取消勾选「使用 GraalVM 启动」并保存。")));
    const auto title =
        stop ? QCoreApplication::translate("Agent", "停止当前实例") : QCoreApplication::translate("Agent", "启动当前实例");
    const auto details =
        stop ? QCoreApplication::translate("Agent",
                   "只取消本次启动或停止当前运行会话。已提交的下载可能继续。\n"
                   "强制结束可能导致未保存的进度丢失，请先在游戏内保存并退出世"
                   "界。")
             : QCoreApplication::translate("Agent",
                   "Minecraft "
                   "%1　·　%"
                   "2\n使用已保存的微软账号和启动设置，不连接指定服务器。"
                   "本次选择不改写默认启动方式。\n可能联网刷新登录、补装游戏和 "
                   "Java，"
                   "并运行客户端和模组代码。请只启动可信实例。")
                   .arg(version, native          ? QCoreApplication::translate("Agent", "使用 GraalVM 启动（可能需要先采集并编译）")
                                 : mode == "jni" ? QCoreApplication::translate("Agent", "ZML Host")
                                                 : QCoreApplication::translate("Agent", "标准启动"));
    return ToolReview{
        title, details, stop ? QCoreApplication::translate("Agent", "确认停止") : QCoreApplication::translate("Agent", "确认启动"),
        [submit, mode](QObject *, std::stop_token token, ToolCompletion done) {
          done(submit(mode, token));
        }};
  };
}
} // namespace

void attachRuntime(InstanceTarget &target, const AppContext &context,
                   const Instance &instance, const InstanceServices &services) {
  const Sessions sessions{services.sessions, Folder(target)};
  target.controlRun =
      controls(sessions, context, instance,
               target.info["launchMode"].toString(), services.launchReady);
  target.diagnosticRun = [sessions]() -> DiagnosticRun {
    auto *entry = sessions.current();
    if (!entry)
      return {};
    DiagnosticRun run{entry->id(), entry->processId(), 0, status(entry), {}};
    if (run.processId > 0) {
      run.startedMs = entry->controller().lastProcessStartedMs();
      run.nativeImageExecuted = entry->controller().lastProcessWasNativeImage();
    }
    return run;
  };
  target.runStatus = [sessions](QObject *, const auto &, auto,
                                ToolCompletion done) {
    done(sessions.manager ? status(sessions.current())
                          : error(QCoreApplication::translate("Agent", "运行服务不可用。")));
  };
  target.jniMetrics = [sessions](QObject *owner, const auto &args, auto token,
                                 ToolCompletion done) {
    monitor(sessions, {}, owner, args, token, std::move(done));
  };
  target.jniThreads = [sessions, sample = std::make_shared<ThreadSample>()](
                          QObject *owner, const auto &args, auto token,
                          ToolCompletion done) {
    monitor(sessions, sample, owner, args, token, std::move(done));
  };
}
} // namespace zml::agent::detail
