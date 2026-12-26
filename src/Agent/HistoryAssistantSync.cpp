#include "../Automation/AutomationPolicy_p.hpp"
#include "../GameInstance/InstanceLifecycle_p.hpp"
#include "CloudStorage/StorageManager.hpp"
#include "HistoryAssistantInternal_p.hpp"
#include <QCoreApplication>
#include <QFutureWatcher>
#include <QJsonArray>
#include <QLocale>
#include <QRegularExpression>
#include <QThread>
#include <QTimer>
#include <algorithm>

namespace zml::agent::detail::maintenance {
namespace {
namespace fs = zml::lifecycle::detail;
using Sync = st::InstanceSync;
using Direction = st::SyncDirection;
using Review = std::expected<ToolReview, QJsonObject>;

QJsonObject failure(QString code) {
  return {
      {"status", "failed"},
      {"reason", code},
      {"error", QCoreApplication::translate(
                    "Agent", "同步未完成。请检查当前绑定、实例占用和存储服务，"
                             "在「首页 → 基本设置 → 云同步」"
                             "核对两端状态后重新预览。不要重复提交旧计划。")}};
}

QString plain(QString value) {
  static const QRegularExpression controls(
      QStringLiteral(R"([\p{Cc}\p{Cf}\p{Zl}\p{Zp}])"));
  return value.replace(controls, QString(QChar::ReplacementCharacter));
}

QString directionName(Direction direction) {
  if (direction == Direction::Upload)
    return QCoreApplication::translate("Agent", "仅上传 · 本机优先");
  if (direction == Direction::Download)
    return QCoreApplication::translate("Agent", "仅下载 · 存储端优先");
  return QCoreApplication::translate("Agent", "双向同步 · 冲突时保留两份");
}

QString directionId(Direction direction) {
  return direction == Direction::Upload     ? "upload"
         : direction == Direction::Download ? "download"
                                            : "both";
}

// 在原服务校验绑定和目标摘要的基础上，固定当前实例元数据内容。
// 标识不返回模型，不能使用路径、账号编号或外部 URL 指定另一个目标。
QString stamp(const transfers::Scope &scope, const VersionSpec &version,
              bool manifest) {
  if (!scope.valid() || !safeBindingFile(QDir(scope.game), true))
    return {};
  const auto value = fs::run([&] {
    const auto loc = fs::locate(QDir(scope.game));
    QByteArray bytes;
    auto add = [&](const QString &relative, qsizetype limit) {
      const auto file = QFileInfo(loc.game, relative);
      fs::require(hardLinkCount(file.filesystemFilePath()) == 1u, {});
      const auto raw = fs::readSmall(file.absoluteFilePath(), limit);
      bytes += digest(raw).toLatin1();
      return raw;
    };
    if (loc.version) {
      add(loc.name() + ".json", 16 * 1024 * 1024);
      if (loc.game.exists("zml/version.json"))
        add("zml/version.json", 1024 * 1024);
    } else {
      const auto config = fs::parseObject(add(fs::configName, 1024 * 1024));
      if (manifest) {
        const auto spec = fs::spec(config);
        fs::require(spec["minecraftVersion"] == version.minecraftVersion, {});
        const auto matches = [&](const QString &key, const QString &expected) {
          fs::require(spec.value(key).toString() == expected, {});
        };
        matches("fabricVersion", version.fabricVersion);
        matches("quiltVersion", version.quiltVersion);
        matches("forgeVersion", version.forgeVersion);
        matches("neoforgeVersion", version.neoforgeVersion);
        matches("optifineVersion", version.optifineVersion);
        matches("liteloaderVersion", version.liteloaderVersion);
        matches("riftVersion", version.riftVersion);
        matches("cleanroomLoaderVersion", version.cleanroomLoaderVersion);
      }
    }
    add("zml/cloud-sync.json", 4096);
    return digest(bytes);
  });
  return value.value_or(QString{});
}

struct Target {
  Bound state;
  Host host;
  InstanceServices::Refresh refresh;
  au::Approval check;
  VersionSpec version;
  QString localDescription;
  bool s3 = false;

  // 仅由服务线程调用。保存/重载远程账号、换目录或更改范围都会让旧审批失效。
  std::optional<st::SyncTarget> current(const QString &expected) const {
    const auto &scope = state->scope;
    const auto &automation = host.automation;
    if (!automation || automation->thread() != QThread::currentThread() ||
        !host.available || !host.available() || !scope.valid() ||
        !safeBindingFile(QDir(scope.game), true) ||
        automation->isRunning(QDir(scope.game)) || expected.isEmpty())
      return {};
    const auto latest =
        automation->approval(QDir(scope.game), au::SyncMode::Preview);
    if (!latest || latest->binding != check.binding ||
        latest->stamp != check.stamp)
      return {};
    auto target = host.resolve(QDir(scope.game));
    if (!target || target->root.absolutePath() != scope.root ||
        target->game.absolutePath() != scope.game ||
        target->version != version ||
        stamp(scope, version, check.binding.manifest) != expected)
      return {};
    return target;
  }
};

QString revisionRef(const st::SyncPlan &plan, const QString &id) {
  return "r" + digest(plan.id().toRfc4122() + id.toUtf8()).left(23);
}

QJsonObject sizes(const st::SyncStats &stats) {
  return {{"uploadBytes", stats.uploadBytes},
          {"downloadBytes", stats.downloadBytes},
          {"reusedBlocks", stats.reusedBlocks}};
}

QJsonObject previewReport(const Ticket &ticket) {
  using enum st::SyncAction;
  const auto &plan = ticket.plan;
  QJsonArray items, revisions;
  qsizetype conflicts = 0, uploads = 0, downloads = 0, copies = 0;
  const auto groups = plan.items();
  for (const auto &item : groups) {
    conflicts += item.conflict;
    uploads += item.action == Upload;
    downloads += item.action == Download;
    copies += item.action == PreserveBoth;
    if (items.size() == 16)
      continue;
    items.append(
        QJsonObject{{"group", item.group == "instance" ? "manifest"
                              : item.group == "mods"   ? "mods"
                                                       : "world"},
                    {"operation", item.action == Upload     ? "upload"
                                  : item.action == Download ? "download"
                                                            : "preserveBoth"},
                    {"conflict", item.conflict},
                    {"localFiles", item.localFiles},
                    {"remoteFiles", item.remoteFiles},
                    {"localDisabled", item.localDisabled},
                    {"remoteDisabled", item.remoteDisabled},
                    {"differences", item.differences.size()}});
  }
  const auto heads = plan.heads();
  for (const auto &id : plan.revisions().mid(0, 16))
    revisions.append(QJsonObject{{"revisionRef", revisionRef(plan, id)},
                                 {"head", heads.contains(id)},
                                 {"selected", plan.revision() == id}});
  // reviewed tool 的 applied 只对应用户刚确认的检测，传输必须第二张卡另行批准。
  QJsonObject out{{"status", "applied"},
                  {"previewOnly", true},
                  {"changed", false},
                  {"transferStatus", "not_started"},
                  {"direction", directionId(ticket.direction)},
                  {"estimate", sizes(plan.estimate())},
                  {"groups", groups.size()},
                  {"items", items},
                  {"moreGroups", groups.size() > items.size()},
                  {"conflicts", conflicts},
                  {"uploadGroups", uploads},
                  {"downloadGroups", downloads},
                  {"preserveBothGroups", copies},
                  {"heads", heads.size()},
                  {"revisions", revisions},
                  {"revisionCount", plan.revisions().size()},
                  {"moreRevisions", plan.revisions().size() > revisions.size()},
                  {"needsRevisionChoice", plan.needsRevisionChoice()},
                  {"needsModTrust", plan.needsModTrust()},
                  {"mergesBranches", plan.mergesBranches()},
                  {"canApply", plan.canApply()},
                  {"baselineOnly", plan.canApply() && !plan.mergesBranches() &&
                                       groups.isEmpty()}};
  if (plan.canApply())
    out["planRef"] = ticket.ref;
  return out;
}

QString planDetails(const Ticket &ticket) {
  using enum st::SyncAction;
  const auto &plan = ticket.plan;
  const auto estimate = plan.estimate();
  const QLocale locale;
  QStringList lines;
  lines << directionName(ticket.direction)
        << QCoreApplication::translate(
               "Agent", "预计上传 %1，下载 %2，复用 %3 个内容块。")
               .arg(locale.formattedDataSize(estimate.uploadBytes),
                    locale.formattedDataSize(estimate.downloadBytes))
               .arg(estimate.reusedBlocks);
  if (!plan.revision().isEmpty())
    lines << QCoreApplication::translate("Agent", "存储端版本　%1")
                 .arg(plan.revision().left(12));
  if (plan.mergesBranches())
    lines << QCoreApplication::translate(
        "Agent", "将发布以所选版本为基础的新清单。两份旧版本均保留在历史中。");
  if (plan.items().isEmpty() && !plan.mergesBranches())
    lines << QCoreApplication::translate("Agent",
                                         "只记录比对结果，不传输实例内容。");
  for (const auto &item : plan.items()) {
    const auto title = item.group == "instance"
                           ? QCoreApplication::translate("Agent", "版本清单")
                       : item.group == "mods"
                           ? QCoreApplication::translate("Agent", "整套模组")
                           : QCoreApplication::translate("Agent", "世界「%1」")
                                 .arg(plain(item.group.mid(6)));
    const auto action = item.action == Upload
                            ? QCoreApplication::translate("Agent", "上传")
                        : item.action == Download
                            ? QCoreApplication::translate("Agent", "下载")
                            : QCoreApplication::translate("Agent", "另存副本");
    const auto conflict = item.conflict
                              ? QCoreApplication::translate("Agent", "冲突 · ")
                              : QString{};
    const auto disabled = QCoreApplication::translate("Agent", "（已禁用）");
    lines << QCoreApplication::translate(
                 "Agent", "%1%2　%3　本机 %4，存储端 %5，差异 %6 项")
                 .arg(conflict, title, action,
                      QString::number(item.localFiles) +
                          (item.localDisabled ? disabled : QString{}),
                      QString::number(item.remoteFiles) +
                          (item.remoteDisabled ? disabled : QString{}),
                      QString::number(item.differences.size()));
    if (item.group == "instance") {
      auto version = [](const QJsonObject &info) {
        QStringList parts;
        for (auto it = info.constBegin(); it != info.constEnd(); ++it)
          parts.append(it.key() + " " + plain(it.value().toString()));
        return parts.isEmpty() ? QStringLiteral("—") : parts.join(" · ");
      };
      lines << QCoreApplication::translate("Agent", "    本机 %1，存储端 %2")
                   .arg(version(plan.localVersion()),
                        version(plan.remoteVersion()));
    }
    // 只在用户本机展示模组名称及摘要，便于核对所信任的具体内容。
    if (item.group == "mods")
      for (const auto &entry : item.differences)
        lines << "    " + plain(entry.path) + "    " +
                     entry.localHash.left(12) + " / " +
                     entry.remoteHash.left(12);
  }
  return lines.join('\n');
}

struct Request {
  Target target;
  QString action;
  QString source;
  Direction direction = Direction::Both;
  QString revision;
  std::optional<Ticket> ticket;
  std::optional<quint64> generation;
};

struct Progress : st::SyncProgress {
  std::unique_ptr<QLockFile> publication;
};

// 不跟随对话销毁而提前释放文件租约。取消只传递给本次检测和同步任务。
// 最终提交阶段由 InstanceSync 自行决定回滚或完成，回执以服务结果为准。
class Job final : public QObject {
public:
  Job(Request request, QObject *owner, std::stop_token token,
      ToolCompletion done)
      : QObject(request.target.host.automation), request(std::move(request)),
        owner(owner), token(token), done(std::move(done)),
        state(this->request.target.state),
        manager(this->request.target.host.automation->storageManager()),
        stop(token, [this] {
          progress->cancelled = true;
          QMetaObject::invokeMethod(
              this, [this] { cancelCheck(); }, Qt::QueuedConnection);
        }) {
    connect(owner, &QObject::destroyed, this, [this] {
      progress->cancelled = true;
      cancelCheck();
    });
  }

  ~Job() override {
    if (!done)
      return;
    progress->cancelled = true;
    if (manager)
      disconnect(manager, nullptr, this, nullptr);
    cancelCheck();
    if (started)
      state->finish(
          {{"status", "interrupted"}, {"requiresVerification", true}});
  }

  void begin() {
    started = state->start("sync", request.action, "checking", progress,
                           request.generation);
    if (!started || !manager || manager->thread() != thread())
      return finish(failure("busy"));
    connect(manager, &QObject::destroyed, this,
            [this] { finish(failure("storage_unavailable")); });
    if (token.stop_requested())
      return canceled();
    auto target = request.target.current(request.source);
    const auto automation = request.target.host.automation;
    if (!target || !automation || !automation->reserveManualSync(*this))
      return finish(failure("stale_or_busy"));
    if (request.ticket && request.ticket->expires.hasExpired())
      return finish(failure("expired"));
    if (request.action == "trust_mods") {
      bool granted = false;
      {
        std::scoped_lock lock(state->mutex);
        if (state->ticket && state->ticket->ref == request.ticket->ref &&
            state->ticket->plan.needsModTrust() && !state->ticket->trusted &&
            !state->ticket->expires.hasExpired()) {
          state->ticket->trusted = true;
          granted = true;
        }
      }
      if (!granted)
        return finish(failure("expired"));
      return finish({{"status", "applied"},
                     {"changed", false},
                     {"transferStatus", "not_started"},
                     {"planRef", request.ticket->ref}});
    }

    auto lease = au::detail::reservePublication(target->game);
    if (!lease)
      return finish(failure("busy"));
    progress->publication = std::move(*lease);
    if (token.stop_requested())
      return canceled();
    if (request.action == "apply") {
      state->phase("verifying");
      const auto &ticket = *request.ticket;
      const st::SyncConsent consent{ticket.plan.id(), true, ticket.trusted};
      submitted = true;
      return follow(
          Sync::apply(*manager, ticket.plan, consent, progress),
          [this](const Sync::Result<st::SyncStats> &result) {
            if (!result)
              return failed("transfer_failed");
            auto out = sizes(*result);
            out["status"] = "applied";
            out["changed"] = true;
            out["transferStatus"] = "completed";
            out["direction"] = directionId(request.direction);
            out["preservedCopy"] = !result->preservedDirectory.isEmpty();
            out["receivedManifest"] = !result->receivedManifest.isEmpty();
            out["runtimeVersionChanged"] = false;
            out["baselineOnly"] = request.ticket->plan.items().isEmpty() &&
                                  !request.ticket->plan.mergesBranches();
            finish(std::move(out));
          });
    }
    checking = true;
    connect(manager, &st::StorageManager::finished, this,
            [this](const QUuid &id, const QString &reason) {
              if (!std::exchange(checking, false))
                return;
              if (!reason.isEmpty() ||
                  id != request.target.check.binding.accountId ||
                  !request.target.current(request.source))
                return failed("check_failed");
              if (progress->cancelled)
                return canceled();
              if (!request.target.s3)
                return inspect({});
              follow(Sync::verifyS3(*manager, QDir(state->scope.game),
                                    request.target.check.binding,
                                    st::S3Verification::ReadExisting, progress),
                     [this](const Sync::Result<st::S3SyncAccess> &access) {
                       if (!access)
                         return failed("s3_read_check_failed");
                       inspect(*access);
                     });
            });
    if (!manager->check(request.target.check.binding.accountId, true)) {
      checking = false;
      finish(failure("busy"));
    }
  }

private:
  template <class T, class F> void follow(QFuture<T> future, F complete) {
    auto *watcher = new QFutureWatcher<T>(this);
    connect(watcher, &QFutureWatcherBase::finished, this,
            [this, watcher, complete] {
              watcher->deleteLater();
              if (!done)
                return;
              if (watcher->future().isCanceled() ||
                  !watcher->future().resultCount())
                return failed("interrupted");
              complete(watcher->result());
            });
    watcher->setFuture(future);
  }

  void inspect(st::S3SyncAccess proof) {
    if (progress->cancelled)
      return canceled();
    auto target = request.target.current(request.source);
    if (!target)
      return finish(failure("stale"));
    state->phase("scanning");
    const st::SyncOptions options{request.direction, request.revision,
                                  std::move(proof)};
    follow(Sync::preview(*manager, std::move(*target), options, progress),
           [this](const Sync::Result<st::SyncPlan> &result) {
             if (!result || result->id().isNull())
               return failed("preview_failed");
             if (progress->cancelled)
               return canceled();
             if (!request.target.current(request.source))
               return finish(failure("stale"));
             Ticket ticket{*result, request.direction,
                           digest(result->id().toRfc4122()).left(24),
                           request.target.check.stamp, request.source};
             auto report = previewReport(ticket);
             if (result->canApply() || !result->revisions().isEmpty()) {
               std::scoped_lock lock(state->mutex);
               state->ticket = ticket;
               QTimer::singleShot(
                   std::chrono::minutes(5), Qt::PreciseTimer,
                   request.target.host.automation,
                   [weak = std::weak_ptr<State>(state), ref = ticket.ref] {
                     if (const auto live = weak.lock()) {
                       std::scoped_lock inner(live->mutex);
                       if (live->ticket && live->ticket->ref == ref)
                         live->ticket.reset();
                     }
                   });
             }
             finish(std::move(report));
           });
  }

  void cancelCheck() {
    if (checking && manager)
      manager->cancel();
  }
  void canceled() {
    finish({{"status", "canceled"},
            {"error",
             QCoreApplication::translate(
                 "Agent",
                 "已取消同步请求。若已开始传输，请重新预览并核对两端状态。")}});
  }
  void failed(const QString &code) {
    if (token.stop_requested() || progress->cancelled)
      return canceled();
    finish(failure(code));
  }
  void finish(QJsonObject result) {
    if (!done)
      return;
    auto complete = std::exchange(done, {});
    checking = false;
    if (submitted && result.value("status") != "applied")
      result["requiresVerification"] = true;
    if (started)
      result = state->finish(std::move(result));
    const auto recipient = owner;
    const auto refresh = request.target.refresh;
    const auto scope = state->scope;
    const auto stopToken = token;
    deleteLater();
    if (submitted && scope.valid() && refresh)
      refresh(scope.root, QDir(scope.game).dirName());
    if (recipient && !stopToken.stop_requested())
      complete(std::move(result));
  }

  Request request;
  QPointer<QObject> owner;
  std::stop_token token;
  ToolCompletion done;
  Bound state;
  QPointer<st::StorageManager> manager;
  std::shared_ptr<Progress> progress = std::make_shared<Progress>();
  bool checking = false, submitted = false, started = false;
  std::stop_callback<std::function<void()>> stop;
};

Review prepare(const Target &target, const QJsonObject &args,
               std::stop_token token) {
  const auto action = args["action"].toString();
  const auto &state = target.state;
  if (token.stop_requested() || !state->scope.valid())
    return Problem(failure("stale"));
  const auto source =
      stamp(state->scope, target.version, target.check.binding.manifest);
  if (source.isEmpty())
    return Problem(failure("stale"));

  Request request{target, action, source, Direction::Both, {}, {}};
  QString title, confirm;
  auto details = target.localDescription + "\n";
  if (action == "preview") {
    if ((args["direction"] != "both" && args["direction"] != "upload" &&
         args["direction"] != "download") ||
        args.contains("planRef") ||
        args.size() != (args.contains("revisionRef") ? 3 : 2))
      return Problem(failure("invalid_arguments"));
    request.direction = args["direction"] == "upload"     ? Direction::Upload
                        : args["direction"] == "download" ? Direction::Download
                                                          : Direction::Both;
    if (target.s3 && request.direction != Direction::Download)
      return Problem(failure("s3_needs_manual_write_test"));
    if (args.contains("revisionRef")) {
      std::scoped_lock lock(state->mutex);
      const auto &ticket = state->ticket;
      if (!ticket || ticket->expires.hasExpired() ||
          ticket->approvalStamp != target.check.stamp ||
          ticket->sourceStamp != source)
        return Problem(failure("expired"));
      for (const auto &id : ticket->plan.revisions())
        if (revisionRef(ticket->plan, id) == args["revisionRef"]) {
          request.revision = id;
          break;
        }
      if (request.revision.isEmpty())
        return Problem(failure("unknown_revision"));
      request.generation = state->generation;
    }
    title = QCoreApplication::translate("Agent", "检测并预览同步");
    confirm = QCoreApplication::translate("Agent", "仅检测并预览");
    details += directionName(request.direction);
    if (!request.revision.isEmpty())
      details += QCoreApplication::translate("Agent", "\n选定存储端版本　%1")
                     .arg(request.revision.left(12));
    details += QCoreApplication::translate(
        "Agent", "\n将使用已绑定的存储账号进行检测，比较本机文件和存储端清单。"
                 "存档和模组包含已禁用项目。只向模型返回数量、传输量估算、冲突"
                 "及匿名标识。"
                 "此次不传输游戏内容。实际同步需要另行批准。");
  } else {
    if ((action != "trust_mods" && action != "apply") || args.size() != 2 ||
        !args.contains("planRef"))
      return Problem(failure("invalid_arguments"));
    {
      std::scoped_lock lock(state->mutex);
      auto &pending = state->ticket;
      if (!pending || pending->ref != args["planRef"].toString() ||
          pending->expires.hasExpired() || !pending->plan.canApply() ||
          pending->approvalStamp != target.check.stamp ||
          pending->sourceStamp != source)
        return Problem(failure("expired"));
      const bool needsTrust =
          pending->plan.needsModTrust() && !pending->trusted;
      if ((action == "trust_mods") != needsTrust)
        return Problem(
            failure(needsTrust ? "mod_trust_required" : "invalid_arguments"));
      request.direction = pending->direction;
      request.ticket = pending;
      request.generation = state->generation;
      // 提交卡被拒绝、过期或关闭后也不能绕过新预览重放旧计划。
      if (action == "apply")
        pending.reset();
    }
    if (action == "trust_mods") {
      title = QCoreApplication::translate("Agent", "核对同步模组的来源");
      confirm = QCoreApplication::translate("Agent", "我信任此计划中的模组");
      details += QCoreApplication::translate(
          "Agent", "下载的模组在启动游戏时可以执行代码。请核对来源及文件。"
                   "此次只确认信任，尚不传输或安装。\n");
    } else {
      title = QCoreApplication::translate("Agent", "按预览同步此实例");
      confirm = QCoreApplication::translate("Agent", "确认同步");
      details += QCoreApplication::translate(
          "Agent",
          "存档按整个世界、模组按整套更新。存档可能包含玩家资料和数据包。"
          "本地旧文件与冲突副本留在实例的 zml/cloud-sync 中。"
          "接收版本清单不改变运行版本。中断后可能已传输部分内容，请重新预览。"
          "\n");
    }
    details += planDetails(*request.ticket);
  }
  if (token.stop_requested() || !state->scope.valid())
    return Problem(failure("stale"));
  return ToolReview{
      title, details, confirm,
      [request = std::move(request),
       used = std::make_shared<std::atomic_bool>()](
          QObject *owner, std::stop_token token, ToolCompletion done) {
        if (used->exchange(true) || !owner ||
            owner->thread() != QThread::currentThread() ||
            !request.target.host.automation ||
            request.target.host.automation->thread() !=
                QThread::currentThread())
          return done(failure("stale"));
        (new Job(request, owner, token, std::move(done)))->begin();
      }};
}
} // namespace

std::optional<ToolSpec>
synchronization(const Bound &state, const Host &host,
                const InstanceServices::Refresh &refresh) {
  const auto &automation = host.automation;
  const QDir game(state->scope.game);
  if (!automation || automation->thread() != QThread::currentThread() ||
      !host.resolve || !host.available || !state->scope.valid() ||
      !safeBindingFile(game, true))
    return {};
  const auto approved = automation->approval(game, au::SyncMode::Preview);
  if (!approved)
    return {};
  const auto current = host.resolve(game);
  if (!current || current->root.absolutePath() != state->scope.root)
    return {};
  const auto &binding = approved->binding;
  const auto accounts = automation->storageManager()->accounts();
  const auto account =
      std::ranges::find(accounts, binding.accountId, &st::StorageAccount::uuid);
  if (account == accounts.cend())
    return {};
  const bool s3 = account->provider == st::Provider::S3;
  const bool local = account->provider == st::Provider::Local;
  QStringList groups;
  if (binding.worlds)
    groups << QCoreApplication::translate("Agent", "存档");
  if (binding.mods)
    groups << QCoreApplication::translate("Agent", "模组");
  if (binding.manifest)
    groups << QCoreApplication::translate("Agent", "版本清单");
  auto details =
      QCoreApplication::translate("Agent",
                                  "已绑定目标　%1 · %2\n范围　%3\n同步编号　%4")
          .arg(plain(account->name),
               plain(local                         ? account->rootDirectory
                     : account->endpoint.isEmpty() ? account->provider
                                                   : account->endpoint),
               groups.join(" · "),
               binding.channel.toString(QUuid::WithoutBraces));
  if (!local)
    details +=
        QCoreApplication::translate("Agent", "\n需要联网并使用已有授权。");
  const Target target{state,   host, refresh, *approved, current->version,
                      details, s3};
  const QStringList directions =
      s3 ? QStringList{"download"} : QStringList{"both", "upload", "download"};
  return ToolSpec{
      "manage_sync",
      QCoreApplication::translate("Agent", "预览和执行同步"),
      QStringLiteral(
          "只按已保存的绑定，逐次请用户确认。先单独调用 preview，明确指定 "
          "direction。"
          "status=applied 且 previewOnly=true 只表示检测完成，未同步。"
          "needsRevisionChoice 时请用户选择返回的 revisionRef "
          "再预览。历史版本只可另存。"
          "needsModTrust 时必须单独调用 trust_mods 让用户核对来源，仍未传输。"
          "仅在用户要求实际同步且 canApply=true 时单独调用 apply，沿用同一 "
          "planRef。"
          "计划 5 分钟有效。只有 apply 返回 transferStatus=completed "
          "才表示同步完成。"
          "拒绝、过期或失败后禁止重试。S3 写入须在首页的云同步中单独验证。"),
      QCoreApplication::translate(
          "Agent", "比较已绑定的同步位置和本机文件，先预览冲突和传输量。"),
      {{"action", QStringLiteral("检测预览、核对模组信任或执行已预览的计划"),
        ChoiceField{{"preview", "trust_mods", "apply"}}, true},
       {"direction",
        QStringLiteral("仅预览时必填。双向冲突另存，单向以指定端为准"),
        ChoiceField{directions}},
       {"revisionRef",
        QStringLiteral("仅预览时可选，前次检测返回的存储端版本标识"),
        TextField{24}},
       {"planRef",
        QStringLiteral("确认模组信任或执行时必填，本实例预览返回的计划标识"),
        TextField{24}}},
      {},
      [target](const QJsonObject &args, std::stop_token token) {
        return prepare(target, args, token);
      }};
}
} // namespace zml::agent::detail::maintenance
