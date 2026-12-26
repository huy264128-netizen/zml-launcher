#include "../Download/InstanceTaskObserver_p.hpp"
#include "DownloadAssistant_p.hpp"
#include "TransferScope_p.hpp"

#include <QCoreApplication>
#include <QJsonArray>
#include <QPointer>
#include <QUuid>
#include <algorithm>
#include <mutex>
#include <ranges>

namespace zml::agent::detail {
namespace {
using transfers::Scope;
using State = DownloadTask::State;
using Category = DownloadTask::Category;
using Action = DownloadTask::Action;
using Review = std::expected<ToolReview, QJsonObject>;

QString actionName(Action action) {
  switch (action) {
  case Action::Pause:
    return "pause";
  case Action::Resume:
    return "resume";
  case Action::Retry:
    return "retry";
  case Action::Cancel:
    return "cancel";
  case Action::None:
    return "none";
  }
  return "none";
}

QString stateName(State state) {
  switch (state) {
  case State::Waiting:
    return "waiting";
  case State::Active:
    return "active";
  case State::Paused:
    return "paused";
  case State::Retryable:
    return "retryable";
  case State::Complete:
    return "complete";
  case State::Failed:
    return "failed";
  case State::Removed:
    return "cancelled";
  }
  return {};
}

QString categoryName(Category category) {
  switch (category) {
  case Category::Game:
    return "game";
  case Category::Java:
    return "java";
  case Category::Mod:
    return "mod";
  case Category::ModUpdate:
    return "modUpdate";
  case Category::Resource:
    return "resource";
  default:
    return {}; // 不向实例映射启动器自更新、全局清单或来源不明的下载。
  }
}

// 仅识别 AriaManager 既有的错误类别。第三方后端文字、文件名、主机和 URL
// 一律不复制。
QString errorKind(const DownloadTask &task) {
  if (task.state() == State::Removed)
    return "cancelled";
  const auto &message = task.error();
  if (message.isEmpty() && task.state() != State::Failed &&
      task.state() != State::Retryable)
    return {};
  if (message.size() <= 256) {
    const auto format =
        QCoreApplication::translate("QObject", "%1（aria2 错误 %2）");
    for (int code : {2,  3,  4,  5,  6,  7,  8,  9,  10, 11, 12, 13,
                     14, 15, 16, 17, 18, 19, 22, 23, 24, 29, 32}) {
      if (!message.endsWith(format.arg(QString{}, QString::number(code))))
        continue;
      switch (code) {
      case 2:
        return "timeout";
      case 3:
      case 4:
        return "notFound";
      case 5:
        return "tooSlow";
      case 6:
        return "connection";
      case 7:
        return "incomplete";
      case 8:
        return "resumeUnsupported";
      case 9:
        return "diskFull";
      case 10:
      case 11:
        return "targetConflict";
      case 19:
        return "dns";
      case 22:
        return "http";
      case 23:
        return "redirect";
      case 24:
        return "authentication";
      case 29:
        return "unavailable";
      case 32:
        return "checksum";
      default:
        return "fileAccess";
      }
    }
    if (message ==
        QCoreApplication::translate("AriaManager", "下载文件不完整，未发布。"))
      return "incomplete";
    if (message == QCoreApplication::translate("AriaManager",
                                               "目标文件已存在，未覆盖。") ||
        message == QCoreApplication::translate(
                       "AriaManager", "另一项下载正在使用相同的目标文件。"))
      return "targetConflict";
  }
  return task.state() == State::Failed || task.state() == State::Retryable
             ? "transferFailed"
             : "backendWarning";
}

QJsonObject stale() {
  return {
      {"status", "failed"},
      {"changed", false},
      {"error",
       QCoreApplication::translate(
           "Agent",
           "下载任务已变化、不可操作或不属于此实例。请重新查询下载任务。")}};
}

struct Ticket {
  Scope owner;
  quint64 id;
  QString ref;
  State state;
  Category category;
  int attempt;
  Action action;
  QString title, details;

  bool matches(const DownloadTask &task) const {
    return task.id() == id && task.category() == category &&
           task.state() == state && task.attempt() == attempt &&
           task.pendingAction() == Action::None && task.isManaged();
  }
};

// 工作线程只复核已批准读取的值快照，不共享下载任务或后端。
using Proof = std::shared_ptr<const Ticket>;
struct Readings {
  std::mutex mutex;
  QHash<QString, Proof> entries;

  Proof lookup(const Scope &owner, const QString &ref, const QString &action) {
    std::scoped_lock lock(mutex);
    const auto item = entries.value(ref);
    if (!item || item->owner != owner || actionName(item->action) != action)
      return {};
    return item;
  }

  bool consume(const Proof &proof) {
    std::scoped_lock lock(mutex);
    if (entries.value(proof->ref) != proof)
      return false;
    entries.remove(proof->ref);
    return true;
  }

  void invalidate(const QString &ref, const DownloadTask *current = nullptr) {
    std::scoped_lock lock(mutex);
    const auto found = entries.find(ref);
    if (found != entries.end() && (!current || !(*found)->matches(*current)))
      entries.erase(found);
  }
};

struct Binding {
  std::optional<Scope> owner;
  QWeakPointer<DownloadTask> task;
  QString ref;
};

class Transfers final : public downloads::InstanceTaskObserver {
public:
  explicit Transfers(DownloadManager &manager)
      : InstanceTaskObserver(manager), manager(&manager) {
    connect(&manager, &DownloadManager::taskForgotten, this,
            [this](const DownloadTaskPtr &task) {
              if (task)
                readings->invalidate(bindings.take(task->id()).ref);
            });
    const auto changed = [this](const DownloadTaskPtr &task) {
      if (!task)
        return;
      const auto found = bindings.constFind(task->id());
      if (found != bindings.cend())
        readings->invalidate(found->ref, task.data());
    };
    connect(&manager, &DownloadManager::taskChanged, this, changed);
    connect(&manager, &DownloadManager::taskMetadataChanged, this, changed);
  }

  ~Transfers() override {
    std::scoped_lock lock(readings->mutex);
    readings->entries.clear();
  }

  downloads::Added bind(const QDir &game, downloads::Added next) override {
    const auto scope = Scope::from(game);
    return [self = QPointer(this), scope,
            next = std::move(next)](DownloadTaskPtr task) {
      if (self && self->thread() == QThread::currentThread() && task)
        self->attach(scope, task);
      if (next)
        next(std::move(task));
    };
  }

  void attach(const std::optional<Scope> &scope, const DownloadTaskPtr &task) {
    if (!task->id() || !task->isManaged() ||
        categoryName(task->category()).isEmpty() || !manager ||
        !manager->tasks().contains(task))
      return;
    const auto owner = scope && scope->valid() ? scope : std::nullopt;
    auto found = bindings.find(task->id());
    if (found == bindings.end()) {
      const auto ref =
          "d" + QUuid::createUuid().toString(QUuid::Id128).left(23);
      bindings.insert(task->id(), Binding{owner, task, ref});
    } else if (found->owner != owner || found->task.toStrongRef() != task) {
      // 后端可能合并并发请求。多个实例共同消费时任何一方都不能单独控制。
      found->owner.reset();
      readings->invalidate(found->ref);
    }
  }

  QJsonObject list(const Scope &scope, const QJsonObject &args,
                   std::stop_token token);
  DownloadTaskPtr resolve(const Proof &proof, Action action) const {
    const auto found = bindings.constFind(proof->id);
    if (found == bindings.cend() || found->ref != proof->ref ||
        found->owner != proof->owner)
      return {};
    const auto task = found->task.toStrongRef();
    if (!task || !proof->matches(*task) || !manager ||
        !manager->can(task, action))
      return {};
    return task;
  }

  QPointer<DownloadManager> manager;
  std::shared_ptr<Readings> readings = std::make_shared<Readings>();

private:
  QHash<quint64, Binding> bindings;
};

QString categoryLabel(Category category) {
  switch (category) {
  case Category::Game:
    return QCoreApplication::translate("DownloadTaskWidget", "游戏安装");
  case Category::Java:
    return QCoreApplication::translate("DownloadTaskWidget", "Java 运行时");
  case Category::Mod:
    return QCoreApplication::translate("DownloadTaskWidget", "模组安装");
  case Category::ModUpdate:
    return QCoreApplication::translate("DownloadTaskWidget",
                                       "模组与整合包更新");
  case Category::Resource:
    return QCoreApplication::translate("DownloadTaskWidget", "资源下载");
  default:
    return {};
  }
}

// 在管理器线程读取时一次生成本机审批文案。当前下载状态只允许一种控制动作。
Proof makeProof(const Scope &scope, const DownloadTask &task,
                const QString &ref, Action action, qint64 retrySeconds) {
  const auto title = action == Action::Pause
                         ? QCoreApplication::translate("Agent", "暂停此下载")
                     : action == Action::Resume
                         ? QCoreApplication::translate("Agent", "继续此下载")
                         : QCoreApplication::translate("Agent", "重试此下载");
  const auto progress =
      task.totalBytes() > 0
          ? QCoreApplication::translate("Agent",
                                        "上次查询时已接收 %1 / %2 字节")
                .arg(task.completedBytes())
                .arg(task.totalBytes())
          : QCoreApplication::translate("Agent",
                                        "上次查询时已接收 %1 字节，总大小未知")
                .arg(task.completedBytes());
  const auto effect =
      action == Action::Pause
          ? QCoreApplication::translate(
                "Agent",
                "仅暂停这一项。关联的安装或更新会等待，可能继续占用实例锁。")
      : action == Action::Resume
          ? QCoreApplication::translate(
                "Agent",
                "将继续原任务，可能排队、联网传输并继续先前的安装或更新。")
          : QCoreApplication::translate("Agent",
                                        "上次查询时，重试时限还剩约 %1 "
                                        "秒。批准后将重新核对，可能联网并继续原"
                                        "事务。已结束的安装不会重放。")
                .arg(retrySeconds);
  const auto details =
      QCoreApplication::translate(
          "Agent", "%1 · 下载编号 %2 · 第 %3 次尝试\n任务标识 "
                   "%4\n%5\n%6\n提交后请在下载中心核对最终状态。")
          .arg(categoryLabel(task.category()), QString::number(task.id()),
               QString::number(task.attempt()), ref, progress, effect);
  return std::make_shared<Ticket>(Ticket{scope, task.id(), ref, task.state(),
                                         task.category(), task.attempt(),
                                         action, title, details});
}

QJsonObject Transfers::list(const Scope &scope, const QJsonObject &args,
                            std::stop_token token) {
  const auto ref = args["taskRef"].toString();
  if (args.contains("taskRef") && (ref.size() != 24 || args.size() != 1))
    return stale();
  const auto state = args["state"].toString();
  const auto category = args["category"].toString();
  const int offset = args["offset"].toInt();
  int matches = 0, total = 0;
  QJsonObject counts;
  QJsonArray rows;
  if (!manager)
    return stale();
  const auto tasks = manager->tasks();
  for (const auto &task : std::views::reverse(tasks)) {
    if (token.stop_requested())
      return stale();
    const auto binding = bindings.constFind(task->id());
    if (binding == bindings.cend() || binding->owner != scope ||
        binding->task.toStrongRef() != task || !task->isManaged() ||
        categoryName(task->category()).isEmpty())
      continue;
    ++total;
    const auto phase = stateName(task->state());
    const auto kind = categoryName(task->category());
    counts[phase] = counts.value(phase).toInt() + 1;
    if ((!state.isEmpty() && state != phase) ||
        (!category.isEmpty() && category != kind) ||
        (!ref.isEmpty() && ref != binding->ref))
      continue;
    if (matches++ < offset || rows.size() >= 16)
      continue;
    const auto bytes = task->completedBytes();
    const auto size = task->totalBytes();
    Action allowed = Action::None;
    QJsonArray actions;
    for (const auto action : {Action::Pause, Action::Resume, Action::Retry})
      if (manager->can(task, action)) {
        allowed = action;
        actions.append(actionName(action));
        break;
      }
    QJsonObject row{{"taskRef", binding->ref},
                    {"category", kind},
                    {"state", phase},
                    {"attempt", task->attempt()},
                    {"pendingAction", actionName(task->pendingAction())},
                    {"receivedBytes", bytes},
                    {"totalBytes", size},
                    {"bytesPerSecond", task->bytesPerSecond()},
                    {"sizeKnown", size > 0},
                    {"allowedActions", actions}};
    if (task->state() == State::Complete)
      row["percent"] = 100;
    else if (size > 0)
      row["percent"] = qMin(99, int(100.0L * qMin(bytes, size) / size));
    const auto retrySeconds = task->retrySecondsLeft();
    if (task->state() == State::Retryable)
      row["retrySecondsLeft"] = retrySeconds;
    if (const auto issue = errorKind(*task); !issue.isEmpty())
      row["errorKind"] = issue;
    rows.append(row);
    const auto proof =
        allowed == Action::None
            ? Proof{}
            : makeProof(scope, *task, binding->ref, allowed, retrySeconds);
    std::scoped_lock lock(readings->mutex);
    if (proof)
      readings->entries.insert(binding->ref, proof);
    else
      readings->entries.remove(binding->ref);
  }
  if (!ref.isEmpty() && rows.isEmpty())
    return stale();
  QJsonObject result{{"scope", "instance"},
                     {"total", total},
                     {"byState", counts},
                     {"matches", matches},
                     {"items", rows}};
  if (offset + rows.size() < matches)
    result["nextOffset"] = offset + rows.size();
  return result;
}

Review prepare(QPointer<Transfers> observer,
               const std::shared_ptr<Readings> &readings, const Scope &scope,
               const QJsonObject &args, std::stop_token stop,
               const QJsonObject &unavailable) {
  const auto verb = args["action"].toString();
  const auto proof = readings->lookup(scope, args["taskRef"].toString(), verb);
  if (!proof || !scope.valid() || stop.stop_requested())
    return std::unexpected(unavailable);
  const auto action = proof->action;
  return ToolReview{
      proof->title, proof->details, proof->title,
      [observer, readings, proof, action,
       verb](QObject *owner, std::stop_token token, ToolCompletion done) {
        if (!owner || token.stop_requested() || !observer ||
            observer->thread() != QThread::currentThread() ||
            owner->thread() != QThread::currentThread() ||
            !proof->owner.valid() || !readings->consume(proof))
          return done(stale());
        const auto task = observer->resolve(proof, action);
        if (!task || token.stop_requested())
          return done(stale());
        QPointer<QObject> guard(owner);
        auto &manager = *observer->manager;
        // 后端可能同步发信号、结束上层事务或销毁界面。调用后不再访问后端。
        const bool submitted = action == Action::Pause ? manager.pauseTask(task)
                               : action == Action::Resume
                                   ? manager.resumeTask(task)
                                   : manager.retryTask(task) == task;
        if (!guard || token.stop_requested())
          return;
        if (!submitted)
          return done(stale());
        done({{"kind", "download"},
              {"action", verb},
              {"taskRef", proof->ref},
              {"status", "submitted"},
              {"requestSubmitted", true},
              {"completed", false}});
      }};
}
} // namespace

void observeDownloads(DownloadManager &manager) {
  if (manager.thread() == QThread::currentThread() &&
      !downloads::InstanceTaskObserver::find(manager))
    new Transfers(manager);
}

QList<ToolSpec> downloadTools(const InstanceTarget &target,
                              DownloadManager &manager) {
  const auto scope = Scope::from(target);
  if (!scope || manager.thread() != QThread::currentThread())
    return {};
  observeDownloads(manager);
  auto *registry =
      dynamic_cast<Transfers *>(downloads::InstanceTaskObserver::find(manager));
  if (!registry)
    return {};
  const QPointer<Transfers> observer(registry);
  const ToolField ref{
      "taskRef",
      QStringLiteral("本实例 download_tasks 返回的任务标识，不是后台工具 ID"),
      TextField{24}};
  return {
      {"download_tasks",
       QCoreApplication::translate("Agent", "查看实例下载"),
       QStringLiteral(
           "只查本次启动中能确认归属本实例的下载。按最新登记排序，每页 16 条。"
           "taskRef 单独传可复查该项。totalBytes 为 0 表示大小未知。"
           "complete 仅指传输完成，安装和校验结果需回原业务核实。"
           "不能把空结果当作全局下载中心空闲。错误仅返回类别。"),
       QCoreApplication::translate("Agent",
                                   "当前实例有哪些下载正在进行或需要重试？"),
       {ref,
        {"state", QStringLiteral("只显示此状态"),
         ChoiceField{{"waiting", "active", "paused", "retryable", "complete",
                      "failed", "cancelled"}}},
        {"category", QStringLiteral("只显示此类别"),
         ChoiceField{{"game", "java", "mod", "modUpdate", "resource"}}},
        offsetField()},
       {},
       {},
       [scope = *scope, observer](QObject *owner, const QJsonObject &args,
                                  std::stop_token token, ToolCompletion done) {
         if (!owner || !observer ||
             observer->thread() != QThread::currentThread() ||
             owner->thread() != QThread::currentThread() || !scope.valid() ||
             token.stop_requested())
           return done(stale());
         done(observer->list(scope, args, token));
       }},
      {"control_download",
       QCoreApplication::translate("Agent", "管理实例下载"),
       QStringLiteral(
           "单独调用。先用 download_tasks 核对 taskRef 和 allowedActions。"
           "仅按用户要求提交一项暂停、继续或限时重试。禁止猜测目标。"
           "submitted 仅表示请求受理，再查 download_tasks "
           "核实，不得宣称安装完成。"),
       QCoreApplication::translate("Agent",
                                   "先查看本实例的下载，再问我要操作哪一项。"),
       {{ref.name, ref.description, ref.type, true},
        {"action", QStringLiteral("暂停、继续或在后端时限内重试"),
         ChoiceField{{"pause", "resume", "retry"}}, true}},
       {},
       [scope = *scope, observer, readings = registry->readings,
        unavailable = stale()](const QJsonObject &args, std::stop_token token) {
         return prepare(observer, readings, scope, args, token, unavailable);
       }}};
}
} // namespace zml::agent::detail
