#include "AutomationService_p.hpp"

#include <QCoreApplication>
#include <QLocale>
#include <QLoggingCategory>
#include <QtConcurrentRun>
#include <algorithm>

namespace zml::automation {
using detail::keyFor;
using detail::readSettings;
using storage::StorageManager;
namespace {
Q_LOGGING_CATEGORY(automationLog, "zml.automation")

bool automatic(Trigger trigger) {
  return trigger == Trigger::Scheduled || trigger == Trigger::GameExit;
}

QString snapshotMessage(const Checkpoint &checkpoint) {
  if (checkpoint.path.isEmpty()) return QCoreApplication::translate("Automation", "未启用此项自动快照。");
  return checkpoint.reused ? QCoreApplication::translate("Automation", "内容未变化，已复用上一次快照。")
                           : QCoreApplication::translate("Automation", "已创建可恢复的快照。");
}
} // namespace

InstanceAutomation::Private::Private(InstanceAutomation *owner, QDir directory, StorageManager &manager)
    : q(owner), profile(std::move(directory)), storage(&manager) {
  timer.setSingleShot(true);
  timer.setTimerType(Qt::PreciseTimer);
  QObject::connect(&timer, &QTimer::timeout, q, [this] { q->checkDue(); });
  QObject::connect(&manager, &StorageManager::stateChanged, q, [this] {
    if (storage->state() == StorageManager::State::Saving || storage->state() == StorageManager::State::Loading)
      session = QUuid::createUuid();
  });
  QObject::connect(&manager, &StorageManager::finished, q, [this](const QUuid &id, const QString &error) {
    if (cloud && cloud->checking) checked(cloud, id, error);
  });
  QObject::connect(&manager, &QObject::destroyed, q, [this] {
    if (cloud && cloud->checking)
      finish(cloud, Outcome::Failed, QCoreApplication::translate("Automation", "存储服务已关闭。"));
  });
}

InstanceAutomation::Private::~Private() {
  for (const auto &job : std::as_const(jobs)) {
    *job->stop = true;
    job->progress->cancelled = true;
  }
  if (storage) {
    QObject::disconnect(storage, nullptr, q, nullptr);
    if (cloud && cloud->checking) storage->cancel();
  }
}

InstanceAutomation::InstanceAutomation(QDir profile, StorageManager &storage, QObject *parent)
    : QObject(parent), d(std::make_unique<Private>(this, std::move(profile), storage)) {}
InstanceAutomation::~InstanceAutomation() = default;

StorageManager *InstanceAutomation::storageManager() const { return d->storage; }

Result<void> InstanceAutomation::reserveManualSync(QObject &lifetime) {
  if (d->manual || d->cloud || !d->storage || lifetime.thread() != thread())
    return std::unexpected(tr("已有同步任务或存储服务不可用，请稍后再试。"));
  d->manual = &lifetime;
  connect(&lifetime, &QObject::destroyed, this, [this] {
    QTimer::singleShot(0, this, [this] { d->pump(); });
  });
  return {};
}

ModChangeGuards InstanceAutomation::changeGuards() const {
  const auto make = [profile = d->profile](Change change) -> ModWriteGuard {
    return [profile, change](const QDir &game, const InstanceModLock::Ptr &lock,
                             const std::shared_ptr<std::atomic_bool> &stop) -> Result<void> {
      const auto checkpoint = protectChange(profile, game, change, lock, stop);
      if (!checkpoint) return std::unexpected(checkpoint.error());
      return {};
    };
  };
  return {make(Change::Install), make(Change::Update), make(Change::Disable)};
}

bool InstanceAutomation::hasJobs() const { return !d->jobs.isEmpty() || !d->deferredExits.isEmpty(); }
bool InstanceAutomation::isRunning(const QDir &game) const { return d->runs.contains(keyFor(game)); }

void InstanceAutomation::setTargetResolver(TargetResolver resolve) { d->resolve = std::move(resolve); }

Result<Policy> InstanceAutomation::policy(const QDir &game) const {
  const auto settings = readSettings(d->profile, game);
  if (!settings) return std::unexpected(settings.error());
  return settings->policy;
}

Result<Approval> InstanceAutomation::approval(const QDir &game, SyncMode mode) const {
  if (!d->storage) return std::unexpected(tr("存储服务不可用。"));
  return detail::describe(game, mode, *d->storage, d->session);
}

bool InstanceAutomation::hasApproval(const QDir &game) const {
  const auto saved = readSettings(d->profile, game);
  if (!saved || saved->policy.sync == SyncMode::Off) return false;
  const auto current = approval(game, saved->policy.sync);
  return current && current->stamp == saved->approval;
}

Result<void> InstanceAutomation::savePolicy(const QDir &game, Policy policy, Approval approved) {
  const auto key = keyFor(game);
  if (d->jobs.contains(key)) return std::unexpected(tr("请等待当前任务结束，或先取消任务。"));
  const auto identity = detail::identityFor(game);
  if (!identity) return std::unexpected(identity.error());
  if (policy.sync != SyncMode::Off) {
    const auto current = approval(game, policy.sync);
    if (!current) return std::unexpected(current.error());
    if (*current != approved)
      return std::unexpected(tr("请重新确认当前账号、同步编号、范围和方向。"));
  } else {
    approved = {};
  }
  const detail::Settings settings{policy, approved.stamp, *identity};
  if (auto saved = detail::writeSettings(d->profile, game, settings); !saved) return saved;
  d->retries.remove(key);
  d->schedule(game, settings);
  emit policyChanged(game);
  return {};
}

void InstanceAutomation::Private::schedule(const QDir &game, const detail::Settings &settings) {
  const auto key = keyFor(game);
  const int minutes = settings.policy.intervalMinutes;
  const auto old = schedules.constFind(key);
  if (!minutes) {
    schedules.remove(key);
  } else if (old == schedules.cend() || old->interval != minutes || old->identity != settings.identity) {
    schedules.insert(key, {game, settings.identity, minutes, QDateTime::currentDateTimeUtc().addSecs(60 * minutes)});
  }
  armTimer();
}

void InstanceAutomation::Private::armTimer() {
  // 使用最近的到期时间。固定周期轮询可能恰好在到期前唤醒，导致短周期任务延迟整轮。
  const auto now = QDateTime::currentDateTimeUtc();
  std::optional<qint64> next;
  for (auto it = schedules.cbegin(); it != schedules.cend(); ++it) {
    if (it->pending && (runs.contains(it.key()) || jobs.contains(it.key()))) continue;
    const auto ms = it->pending ? 0 : now.msecsTo(it->next);
    if (!next || ms < *next) next = ms;
  }
  if (!next) timer.stop();
  else timer.start(int(std::clamp<qint64>(*next, 1, 300000)));
}

Result<void> InstanceAutomation::watch(const QDir &game) {
  const auto settings = readSettings(d->profile, game);
  if (!settings) {
    d->schedules.remove(keyFor(game));
    d->armTimer();
    return std::unexpected(settings.error());
  }
  d->schedule(game, *settings);
  return {};
}

void InstanceAutomation::forget(const QDir &game) {
  const auto key = keyFor(game);
  d->schedules.remove(key);
  d->armTimer();
  d->runs.remove(key);
  d->deferredExits.remove(key);
  d->retries.remove(key);
  if (const auto job = d->jobs.value(key)) {
    job->forgotten = true;
    cancel(job->report.id);
  }
}

void InstanceAutomation::checkDue(QDateTime now) {
  if (!now.isValid()) return;
  for (const auto &key : d->schedules.keys()) {
    auto item = d->schedules.find(key);
    if (item == d->schedules.end() || (!item->pending && now < item->next)) continue;
    if (d->runs.contains(key) || d->jobs.contains(key)) {
      item->pending = true;
      continue;
    }
    const auto game = item->game;
    const auto settings = readSettings(d->profile, game);
    if (!settings || settings->identity != item->identity ||
        settings->policy.intervalMinutes != item->interval) {
      d->schedules.remove(key);
      if (settings) d->schedule(game, *settings);
      else {
        Report error;
        error.game = game;
        error.id = QUuid::createUuid();
        error.outcome = Outcome::Failed;
        error.message = settings.error();
        QPointer guard(this);
        d->record(error);
        if (!guard) return;
      }
      continue;
    }
    item->next = now.addSecs(60 * item->interval);
    item->pending = false;
    (void)d->submit({game, *settings, Trigger::Scheduled, true});
  }
  d->armTimer();
}

Result<QUuid> InstanceAutomation::beforeChange(const QDir &game, Change change, InstanceModLock::Ptr lock) {
  if (!lock || !lock->covers(game)) return std::unexpected(tr("无法独占修改此实例，请等其他任务结束后重试。"));
  const auto settings = readSettings(d->profile, game);
  if (!settings) return std::unexpected(settings.error());
  return d->submit({game, *settings, detail::triggerFor(change)}, std::move(lock));
}

void InstanceAutomation::gameStarted(const QString &instancePath, const QUuid &runId) {
  if (runId.isNull() || d->completedRuns.contains(runId)) return;
  const QDir game(instancePath);
  const auto key = keyFor(game);
  if (d->runs.contains(key)) return;
  const auto identity = detail::identityFor(game);
  if (!identity) return;
  d->runs.insert(key, {runId, *identity});
  d->deferredExits.remove(key);
  d->retries.remove(key);
  if (const auto job = d->jobs.value(key)) cancel(job->report.id);
}

void InstanceAutomation::gameExited(const QString &instancePath, const QUuid &runId, int code, bool stopped) {
  const QDir game(instancePath);
  const auto key = keyFor(game);
  const auto active = d->runs.constFind(key);
  if (active == d->runs.cend() || active->id != runId) return;
  const auto run = d->runs.take(key);
  d->completedRuns.prepend(runId);
  if (d->completedRuns.size() > 128) d->completedRuns.removeLast();
  const auto settings = readSettings(d->profile, game);
  if (!settings || run.identity != settings->identity) {
    Report error;
    error.id = QUuid::createUuid();
    error.game = game;
    error.trigger = Trigger::GameExit;
    error.outcome = Outcome::Failed;
    error.message = settings ? tr("运行期间实例已被替换，已停止自动化。") : settings.error();
    d->record(error);
    return;
  }
  d->schedule(game, *settings);
  auto schedule = d->schedules.find(key);
  const auto now = QDateTime::currentDateTimeUtc();
  const bool due = schedule != d->schedules.end() && (schedule->pending || schedule->next <= now);
  if (!due && !settings->policy.fullOnExit && settings->policy.sync == SyncMode::Off) return;
  if (schedule != d->schedules.end() && (due || settings->policy.fullOnExit)) {
    schedule->pending = false;
    schedule->next = now.addSecs(60 * schedule->interval);
    d->armTimer();
  }
  const Private::Request request{game, *settings, Trigger::GameExit, due, stopped || code != 0};
  // 上一轮任务可能刚收到取消，尚未释放工作线程。只保留最新一轮实际退出。
  if (d->jobs.contains(key)) {
    d->deferredExits.insert(key, request);
    return;
  }
  const auto result = d->submit(request);
  if (!result) {
    Report error;
    error.id = QUuid::createUuid();
    error.game = game;
    error.trigger = Trigger::GameExit;
    error.outcome = Outcome::Failed;
    error.message = result.error();
    d->record(error);
  }
}

Result<QUuid> InstanceAutomation::Private::submit(Request request, InstanceModLock::Ptr lock) {
  const auto key = keyFor(request.game);
  if (jobs.contains(key) || runs.contains(key))
    return std::unexpected(QCoreApplication::translate("Automation", "实例正在运行或已有自动化任务，请稍后重试。"));
  auto job = std::make_shared<Task>();
  job->request = std::move(request);
  job->reservation = std::move(lock);
  job->report.id = QUuid::createUuid();
  job->report.game = job->request.game;
  job->report.trigger = job->request.trigger;
  retries.remove(key);
  jobs.insert(key, job);
  QTimer::singleShot(0, q, [this, job] { start(job); });
  return job->report.id;
}

bool InstanceAutomation::Private::current(const Job &job) const {
  return jobs.value(keyFor(job->request.game)) == job;
}

bool InstanceAutomation::Private::stage(const Job &job, Stage next) {
  job->stage = next;
  QPointer guard(q);
  emit q->stageChanged(job->report.id, job->request.game, next);
  return !guard.isNull();
}

void InstanceAutomation::Private::start(const Job &job) {
  if (!current(job)) return;
  if (!stage(job, Stage::Queued)) return;
  if (job->stop->load()) return cancelled(job);
  const auto &request = job->request;
  const auto settings = readSettings(profile, request.game);
  if (!settings || *settings != request.settings)
    return finish(job, Outcome::Failed, QCoreApplication::translate("Automation", "实例或策略已变更，任务停止。"));
  if (request.trigger == Trigger::GameExit && !request.scheduled && !settings->policy.fullOnExit)
    return afterSnapshot(job, Checkpoint{});
  if (!stage(job, Stage::Snapshot)) return;
  auto future = QtConcurrent::run([request, stop = job->stop, lock = std::move(job->reservation)]() mutable {
    const auto trigger = request.scheduled && !request.settings.policy.fullOnExit
                             ? Trigger::Scheduled : request.trigger;
    return detail::capture(request.game, request.settings, trigger, std::move(lock), stop);
  });
  follow(job, std::move(future), [this, job](const auto &result) { afterSnapshot(job, result); });
}

void InstanceAutomation::Private::afterSnapshot(const Job &job, const Result<Checkpoint> &result) {
  if (result) job->report.snapshot = *result;
  if (job->stop->load()) return cancelled(job);
  if (!result) return finish(job, Outcome::Failed, result.error());
  const auto &request = job->request;
  if (request.trigger == Trigger::GameExit && request.settings.policy.sync != SyncMode::Off) {
    if (request.abnormal)
      return finish(job, Outcome::NeedsReview, QCoreApplication::translate("Automation", "游戏被停止或异常退出，请手动检查后再同步。"));
    waiting.append(job);
    if (!stage(job, Stage::WaitingForSync)) return;
    QTimer::singleShot(0, q, [this] { pump(); });
    return;
  }
  const auto outcome = result->path.isEmpty() ? Outcome::Disabled :
                       result->reused ? Outcome::Unchanged : Outcome::Saved;
  finish(job, outcome, snapshotMessage(*result));
}

void InstanceAutomation::Private::record(Report report) {
  report.finishedAt = QDateTime::currentDateTimeUtc();
  log.prepend(report);
  if (log.size() > 128) log.removeLast();
  // Qt 日志只标识任务类型和结果，不包含文件、账号、服务地址或原始错误。
  qCInfo(automationLog) << report.id << report.trigger << report.outcome;
  emit q->finished(report);
}

void InstanceAutomation::Private::finish(Job job, Outcome outcome, QString message) {
  if (!current(job)) return;
  const auto &request = job->request;
  const auto key = keyFor(request.game);
  jobs.remove(key);
  waiting.removeAll(job);
  if (cloud == job) {
    cloud.reset();
    QTimer::singleShot(0, q, [this] { pump(); });
  }
  job->progress->publication.reset();
  job->reservation.reset();
  if (deferredExits.contains(key) && !runs.contains(key)) {
    (void)submit(deferredExits.take(key));
  } else if (automatic(request.trigger) && !job->forgotten && !runs.contains(key) &&
      (outcome == Outcome::Failed || outcome == Outcome::Cancelled))
    retries.insert(key, request);
  auto &report = job->report;
  report.outcome = outcome;
  report.message = std::move(message);
  if (automatic(request.trigger) && !job->forgotten && !report.snapshot.path.isEmpty() && !report.snapshot.reused &&
      request.settings.policy.keepFull && report.snapshot.fullCount > request.settings.policy.keepFull &&
      outcome != Outcome::Cancelled) {
    report.message += QCoreApplication::translate("Automation", " 当前有 %1 份实例快照，超过保留建议。")
                          .arg(QLocale().toString(report.snapshot.fullCount));
    const auto snapshot = report.snapshot.path;
    QTimer::singleShot(0, q, [this, request, snapshot] {
      if (readSettings(profile, request.game) == request.settings)
        emit q->retentionRequested(request.game, request.settings.policy.keepFull, snapshot);
    });
  }
  if (auto item = schedules.find(key); item != schedules.end() && item->pending) {
    if (automatic(request.trigger) && !report.snapshot.path.isEmpty()) {
      item->pending = false;
      item->next = QDateTime::currentDateTimeUtc().addSecs(60 * item->interval);
    }
    armTimer();
  }
  record(report);
}

void InstanceAutomation::Private::cancelled(const Job &job) {
  finish(job, Outcome::Cancelled, QCoreApplication::translate("Automation", "已取消后续操作。已完成的快照或云端版本将保留，重试前会重新检查。"));
}

QUuid InstanceAutomation::activeJob(const QDir &game) const {
  const auto job = d->jobs.value(keyFor(game));
  return job ? job->report.id : QUuid{};
}

QList<Report> InstanceAutomation::history(const QDir &game) const {
  const auto key = keyFor(game);
  QList<Report> reports;
  for (const auto &report : std::as_const(d->log))
    if (keyFor(report.game) == key) reports.append(report);
  return reports;
}

bool InstanceAutomation::cancel(QUuid id) {
  for (auto job : std::as_const(d->jobs)) {
    if (job->report.id != id) continue;
    if (job->progress->phase == storage::SyncProgress::Publishing) return false;
    *job->stop = true;
    job->progress->cancelled = true;
    if (job->stage == Stage::WaitingForSync)
      QTimer::singleShot(0, this, [this, job] { d->cancelled(job); });
    if (job->checking && d->storage) d->storage->cancel();
    return true;
  }
  return false;
}

bool InstanceAutomation::canRetry(const QDir &game) const {
  const auto key = keyFor(game);
  return d->retries.contains(key) && !d->jobs.contains(key) && !d->runs.contains(key);
}

Result<QUuid> InstanceAutomation::retry(const QDir &game) {
  if (!canRetry(game)) return std::unexpected(tr("没有可重试的自动化任务。"));
  const auto request = d->retries.value(keyFor(game));
  if (readSettings(d->profile, game) != request.settings)
    return std::unexpected(tr("实例或策略已经变化，请重新检查。"));
  return d->submit(request);
}
} // namespace zml::automation
