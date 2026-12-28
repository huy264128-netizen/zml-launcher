#include "AppContext/AppContext.hpp"
#include "HistoryAssistantInternal_p.hpp"
#include <QCoreApplication>
#include <QLocale>
#include <QThread>

namespace zml::agent::detail::maintenance {
namespace {
QString now() {
  return QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
}

QJsonObject blocked() {
  return {
      {"status", "failed"},
      {"changed", false},
      {"error",
       QCoreApplication::translate(
           "Agent", "实例维护任务仍在运行，或目录已变化。请重新核对状态。")}};
}
} // namespace

bool State::start(const QString &kind, const QString &action,
                  const QString &stage, st::InstanceSync::Progress service,
                  std::optional<quint64> expected) {
  std::scoped_lock lock(mutex);
  if (last.value("status") == "running" ||
      (expected && *expected != generation))
    return false;
  ++generation;
  last = {
      {"kind", kind},
      {"action", action},
      {"phase", stage},
      {"status", "running"},
      {"started", now()},
      {"operationRef", QUuid::createUuid().toString(QUuid::Id128).left(24)}};
  progress = service;
  if (kind == "instance" || action == "preview")
    ticket.reset();
  return true;
}

void State::phase(const QString &stage) {
  std::scoped_lock lock(mutex);
  last["phase"] = stage;
}

QJsonObject State::finish(QJsonObject value) {
  std::scoped_lock lock(mutex);
  for (const auto *key : {"kind", "action", "operationRef", "started"})
    value[key] = last.value(key);
  value["finished"] = now();
  last = value;
  // 回执以外只保留状态摘要。不把上一次对话的计划标识或名称带到新对话。
  for (const auto *key : {"planRef", "newName", "revisions", "items"})
    last.remove(key);
  progress.reset();
  expiry = QDeadlineTimer(15 * 60 * 1000);
  return value;
}

QJsonObject State::status() const {
  std::scoped_lock lock(mutex);
  if (last.isEmpty() ||
      (last.value("status") != "running" && expiry.hasExpired()))
    return {{"status", "no_recent_operation"}};
  auto result = last;
  if (const auto task = progress.lock()) {
    using enum st::SyncProgress::Phase;
    if (task->phase == Publishing)
      result["phase"] = "publishing";
    else if (task->cancelled)
      result["phase"] = "cancel_requested";
    else if (task->phase == Transferring)
      result["phase"] = "transferring";
    result["filesScanned"] = task->files.load();
    result["bytes"] = task->bytes.load();
    result["totalBytes"] = task->total.load();
  }
  return result;
}

QString syncSizeText(qint64 bytes) {
  const QLocale locale;
  // 小于 1 KiB 时 Qt 按系统语言拼出字节名称，英文单字节也会显示为 1 bytes。
  if (bytes >= 0 && bytes < 1024)
    return locale.toString(bytes) + QStringLiteral(" B");
  return locale.formattedDataSize(bytes);
}

QString progressText(const Bound &state) {
  const auto report = state->status();
  if (report["status"] != "running")
    return {};
  if (report["kind"] == "instance") {
    if (report["action"] == "restore")
      return QCoreApplication::translate(
          "Agent", "正在恢复。若已进入写入阶段，请等待提交或回退完成。");
    if (report["action"] == "copy")
      return QCoreApplication::translate("Agent", "正在复制实例…");
    return QCoreApplication::translate("Agent", "正在核对文件并保存本地备份…");
  }
  const auto phase = report["phase"].toString();
  if (phase == "publishing")
    return QCoreApplication::translate("Agent",
                                       "正在提交同步结果，请等待写入完成…");
  if (phase == "cancel_requested")
    return QCoreApplication::translate("Agent",
                                       "正在取消，请稍后核对同步结果…");
  if (phase == "verifying")
    return QCoreApplication::translate("Agent", "正在复核同步计划…");
  if (phase == "scanning")
    return QCoreApplication::translate("Agent",
                                       "正在预览同步，已扫描 %1 个文件。")
        .arg(report["filesScanned"].toInteger());
  if (phase == "transferring") {
    return QCoreApplication::translate("Agent",
                                       "正在同步，已传输 %1，预计共 %2。")
        .arg(syncSizeText(report["bytes"].toInteger()),
             syncSizeText(report["totalBytes"].toInteger()));
  }
  return QCoreApplication::translate("Agent", "正在检测已绑定的同步位置…");
}

QJsonObject execute(const Bound &state, const QString &action,
                    std::stop_token token,
                    const std::function<QJsonObject()> &commit) {
  if (!state || !state->scope.valid() || token.stop_requested() ||
      !state->start("instance", action,
                    action == "restore" ? "restoring" : "saving"))
    return blocked();
  try {
    if (token.stop_requested() || !state->scope.valid())
      return state->finish(blocked());
    // 已进入生命周期事务后，由原服务完整提交或回滚。取消不覆盖实际结果。
    return state->finish(commit());
  } catch (...) {
    return state->finish(
        {{"status", "interrupted"},
         {"requiresVerification", true},
         {"error",
          QCoreApplication::translate(
              "Agent", "维护中断。请先在本机核对历史和文件，避免重复操作。")}});
  }
}

struct Workspace {
  Host host;
  QHash<QString, Bound>
      states; // 仅在页面所属线程登记，查询和任务更新各自加锁。
};

std::shared_ptr<Workspace> workspace(const AppContext &context,
                                     au::InstanceAutomation &automation,
                                     std::function<bool()> available) {
  auto result = std::make_shared<Workspace>();
  result->host.automation = &automation;
  result->host.available = std::move(available);
  result->host.resolve =
      [&context](const QDir &game) -> std::optional<st::SyncTarget> {
    for (const auto &root : context.minecraftDirs)
      for (const auto &item : root.instances)
        if (item.directory.absolutePath() == game.absolutePath() &&
            item.mods.isFor(game)) {
          const auto &spec = item.versionAsInstance && item.usingVersion
                                 ? item.usingVersion->spec
                                 : item.requiredVersion;
          return st::SyncTarget{root.dotMinecraftDirectory, item.directory,
                                spec, root.modHashIndex, item.mods};
        }
    return {};
  };
  return result;
}

Binding bind(const InstanceTarget &target,
             const std::shared_ptr<Workspace> &services,
             const InstanceServices::Refresh &refresh) {
  const auto scope = transfers::Scope::from(target);
  if (!scope)
    return {};
  Bound state;
  if (services) {
    if (services->host.automation &&
        services->host.automation->thread() != QThread::currentThread())
      return {};
    auto &saved = services->states[scope->game];
    if (!saved || saved->scope != *scope)
      saved = std::make_shared<State>(*scope);
    state = saved;
  } else {
    state = std::make_shared<State>(*scope);
  }
  // instanceTargets 枚举所有实例。直到选择实例构造工具时才核对其同步绑定。
  const Host host = services ? services->host : Host{};
  return {state, [state, host, refresh] {
            QList<ToolSpec> tools;
            tools.append(ToolSpec{
                "maintenance_status",
                QCoreApplication::translate("Agent", "备份、恢复与同步进度"),
                QStringLiteral(
                    "只读查询本实例助手正在执行或最近 15 "
                    "分钟内的备份、复制、恢复、同步检测或传输结果。"
                    "previewOnly=true 表示只完成了检测，未同步。interrupted "
                    "需先在本机核实，切勿重放。"),
                QCoreApplication::translate(
                    "Agent", "核对最近一次备份、恢复或同步的实际结果。"),
                {},
                [state](const auto &, auto) {
                  return state->scope.valid() ? state->status() : blocked();
                }});
            if (auto sync = synchronization(state, host, refresh))
              tools.append(std::move(*sync));
            return tools;
          }};
}
} // namespace zml::agent::detail::maintenance
