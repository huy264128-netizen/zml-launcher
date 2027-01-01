#include "Download/MirrorSources.hpp"
#include "Download/AriaManager.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QSignalBlocker>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QUuid>
#include <algorithm>
#include <utility>

namespace {
using State = DownloadTask::State;
using Action = DownloadTask::Action;
constexpr int pollMs = 400;
constexpr int retryMs = 20000;

// 不传递 aria2 原始错误文本，其中可能包含签名 URL、路径或请求参数。
QString downloadFailure(int code) {
  QString message;
  switch (code) {
  case 2:
    message = QObject::tr("连接超时");
    break;
  case 3:
  case 4:
    message = QObject::tr("服务器上找不到文件");
    break;
  case 5:
    message = QObject::tr("下载速度低于限制");
    break;
  case 6:
    message = QObject::tr("网络连接失败");
    break;
  case 7:
    message = QObject::tr("下载未完成");
    break;
  case 8:
    message = QObject::tr("服务器不支持续传");
    break;
  case 9:
    message = QObject::tr("磁盘空间不足");
    break;
  case 10:
  case 11:
    message = QObject::tr("目标文件冲突");
    break;
  case 12:
  case 13:
  case 14:
  case 15:
  case 16:
  case 17:
  case 18:
    message = QObject::tr("无法读写下载文件或目录");
    break;
  case 19:
    message = QObject::tr("域名解析失败");
    break;
  case 22:
    message = QObject::tr("HTTP 响应无效");
    break;
  case 23:
    message = QObject::tr("重定向过多");
    break;
  case 24:
    message = QObject::tr("下载来源拒绝认证");
    break;
  case 29:
    message = QObject::tr("服务器暂时不可用");
    break;
  case 32:
    message = QObject::tr("文件校验失败");
    break;
  default:
    message = QObject::tr("下载失败，请检查来源和网络");
    break;
  }
  return QObject::tr("%1（aria2 错误 %2）").arg(message).arg(code);
}

QString targetKey(const DownloadTaskPtr &task) {
  QDir directory(task->directory());
  QString base = directory.canonicalPath();
  if (base.isEmpty())
    base = directory.absolutePath();
  auto key = QDir(base).filePath(task->fileName());
#ifdef Q_OS_WIN
  key = key.toCaseFolded();
#endif
  return key;
}

bool validRequest(const DownloadTaskPtr &task) {
  const auto &name = task->fileName();
  if (name.isEmpty() || name == "." || name == ".." || name.contains('/') ||
      name.contains('\\') || name.contains(QChar::Null) || name.contains(':') ||
      task->directory().contains(QChar::Null) || task->urls().isEmpty())
    return false;
  for (const auto &value : task->urls()) {
    const QUrl url(value, QUrl::StrictMode);
    if (!url.isValid() || url.host().isEmpty() || !url.userInfo().isEmpty() ||
        (url.scheme() != "https" && url.scheme() != "http"))
      return false;
  }
  return true;
}
} // namespace

struct AriaManager::Transfer {
  enum class Phase { Queued, Adding, Running, Paused, Retryable };
  DownloadTaskPtr task;
  QString key;
  std::unique_ptr<QTemporaryDir> scratch;
  Phase phase = Phase::Queued;
  bool slot = false;
  bool rpcBusy = false;
  Action sent = Action::None;
  int errors = 0;
  int commandPolls = 0;
  QElapsedTimer lastPoll;
};

AriaManager::AriaManager(QObject *parent)
    : DownloadManager(parent), pollTimer_(this), network_(this),
      ariaProcess_(this), installer_(this), startupTimer_(this) {
  qRegisterMetaType<DownloadTaskPtr>();
  network_.setProxy(QNetworkProxy::NoProxy);
  pollTimer_.setInterval(pollMs);
  connect(&pollTimer_, &QTimer::timeout, this, [this] {
    const QPointer<AriaManager> guard(this);
    const auto snapshot = jobs_.values();
    for (const auto &job : snapshot) {
      if (!live(job))
        continue;
      if (job->phase == Transfer::Phase::Retryable) {
        if (job->task->retryUntil_.hasExpired())
          settle(job, State::Failed, job->task->error_);
        else
          emit taskChanged(job->task);
      } else {
        refreshTask(job->task);
      }
      if (!guard)
        return;
    }
  });
  startupTimer_.setInterval(100);
  connect(&startupTimer_, &QTimer::timeout, this, &AriaManager::probeAria);
  connect(&ariaProcess_, &QProcess::errorOccurred, this,
          [this](QProcess::ProcessError error) {
            if (starting_ && error == QProcess::FailedToStart)
              finishStartup(false, ariaProcess_.errorString());
          });
  connect(&ariaProcess_, &QProcess::finished, this,
          [this](int exitCode, QProcess::ExitStatus) {
            const auto reason =
                stoppingReason_.isEmpty()
                    ? tr("aria2c 已退出，退出码 %1。").arg(exitCode)
                    : std::exchange(stoppingReason_, {});
            if (starting_)
              finishStartup(false, reason);
            else if (ready_ || !jobs_.isEmpty())
              disconnected(reason);
          });
}

AriaManager::~AriaManager() {
  ready_ = starting_ = false;
  for (auto *reply : network_.findChildren<QNetworkReply *>())
    reply->disconnect(this);
  startupTimer_.stop();
  pollTimer_.stop();
  ariaProcess_.disconnect(this);
  if (ariaProcess_.state() != QProcess::NotRunning) {
    ariaProcess_.terminate();
    if (!ariaProcess_.waitForFinished(2000)) {
      ariaProcess_.kill();
      ariaProcess_.waitForFinished(1000);
    }
  }
}

void AriaManager::installAria2(Completion done) {
  if (!done)
    done = [](bool, const QString &) {};
  if (!AriaInstaller::executablePath().isEmpty()) {
    if (done) done(true, {});
    return;
  }
  installer_.install(std::move(done));
}

void AriaManager::ensureReady(Completion done) {
  if (!stoppingReason_.isEmpty()) {
    if (done)
      done(false, stoppingReason_);
    return;
  }
  if (ready_) {
    if (done) done(true, {});
    return;
  }
  if (done)
    pendingReady_.push_back(std::move(done));
  if (starting_)
    return;
  starting_ = true;
  ++startupEpoch_;
  installAria2([this](bool ok, const QString &error) {
    if (!ok) {
      finishStartup(false, error);
      return;
    }
    startAria();
  });
}

void AriaManager::startAria() {
  if (ariaProcess_.state() != QProcess::NotRunning) {
    const QSignalBlocker blocker(&ariaProcess_);
    ariaProcess_.kill();
    if (!ariaProcess_.waitForFinished(1000)) {
      finishStartup(false, QCoreApplication::translate("Download", "上一个 aria2 进程尚未退出"));
      return;
    }
  }
  const QString binary = AriaInstaller::executablePath();
  if (binary.isEmpty()) {
    finishStartup(false, QCoreApplication::translate("Download", "未找到 aria2c"));
    return;
  }

  // 先占用随机本地端口取得端口号，随后交给 aria2c 监听。
  QTcpServer portPicker;
  if (!portPicker.listen(QHostAddress::LocalHost, 0)) {
    finishStartup(false, portPicker.errorString());
    return;
  }
  rpcPort_ = portPicker.serverPort();
  portPicker.close();
  rpcSecret_ = QUuid::createUuid().toString(QUuid::WithoutBraces);

  // 令牌写进仅当前用户可读的临时配置文件，避免出现在进程命令行。
  rpcConfig_ = std::make_unique<QTemporaryFile>(
      QDir::tempPath() + QStringLiteral("/zml-aria-XXXXXX.conf"));
  if (!rpcConfig_->open() ||
      !rpcConfig_->setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner)) {
    finishStartup(false, QCoreApplication::translate("Download", "无法创建 aria2 RPC 配置文件"));
    return;
  }
  const QByteArray config =
      QStringLiteral("enable-rpc=true\nrpc-listen-all=false\n"
                     "rpc-listen-port=%1\nrpc-secret=%2\n"
                     "max-concurrent-downloads=%3\nfile-allocation=none\n"
                     "auto-file-renaming=false\nallow-overwrite=false\n"
                     "follow-torrent=false\nfollow-metalink=false\n"
                     "max-tries=2\nretry-wait=1\nno-netrc=true\n"
                     "enable-dht=false\nenable-dht6=false\n"
                     "summary-interval=0\ndownload-result=hide\n")
          .arg(rpcPort_)
          .arg(rpcSecret_)
          .arg(maxConcurrency)
          .toUtf8();
  if (rpcConfig_->write(config) != config.size() || !rpcConfig_->flush()) {
    finishStartup(false, QCoreApplication::translate("Download", "无法写入 aria2 RPC 配置文件"));
    return;
  }

  // 禁止将带签名的下载地址写入日志或无限积累到进程输出缓冲区。
  ariaProcess_.setStandardOutputFile(QProcess::nullDevice());
  ariaProcess_.setStandardErrorFile(QProcess::nullDevice());
  ariaProcess_.start(binary,
                     {QStringLiteral("--conf-path=%1").arg(rpcConfig_->fileName())});
  startupElapsed_.start();
  startupTimer_.start();
}

void AriaManager::probeAria() {
  if (!starting_)
    return;
  if (startupElapsed_.elapsed() > 7000) {
    finishStartup(false, QCoreApplication::translate("Download", "等待 aria2 RPC 启动超时"));
    return;
  }
  if (probing_)
    return;
  if (ariaProcess_.state() != QProcess::Running)
    return;
  probing_ = true;
  const quint64 epoch = startupEpoch_;
  postRpc(QStringLiteral("aria2.getVersion"), {},
          [this, epoch](const QJsonValue &, const QString &error) {
            if (epoch != startupEpoch_)
              return;
            probing_ = false;
            if (starting_ && error.isEmpty())
              finishStartup(true);
          });
}

void AriaManager::finishStartup(bool success, const QString &error) {
  if (!starting_)
    return;
  starting_ = false;
  ready_ = success;
  probing_ = false;
  startupTimer_.stop();
  rpcConfig_.reset();
  if (!success) {
    if (ariaProcess_.state() != QProcess::NotRunning)
      ariaProcess_.kill();
    rpcSecret_.clear();
  }
  auto callbacks = std::move(pendingReady_);
  pendingReady_.clear();
  const QPointer<AriaManager> guard(this);
  for (auto &callback : callbacks) {
    callback(success, error);
    if (!guard)
      return;
  }
}

void AriaManager::postRpc(const QString &method, const QJsonArray &params,
                          RpcCompletion done) {
  if (rpcSecret_.isEmpty() || rpcPort_ == 0) {
    if (done) done({}, QCoreApplication::translate("Download", "aria2 RPC 尚未初始化"));
    return;
  }
  QJsonArray arguments = params;
  const QString token = QStringLiteral("token:") + rpcSecret_;
  if (method == QStringLiteral("system.multicall")) {
    // multicall 的授权令牌属于每个子调用，不能放到外层参数里。
    if (arguments.size() != 1 || !arguments[0].isArray()) {
      if (done) done({}, QCoreApplication::translate("Download", "system.multicall 需要一个子调用数组"));
      return;
    }
    QJsonArray calls;
    for (const QJsonValue &value : arguments[0].toArray()) {
      if (!value.isObject()) {
        if (done) done({}, QCoreApplication::translate("Download", "无效的 RPC 子调用"));
        return;
      }
      QJsonObject call = value.toObject();
      QJsonArray callParams = call.value(QStringLiteral("params")).toArray();
      callParams.prepend(token);
      call.insert(QStringLiteral("params"), callParams);
      calls.append(call);
    }
    // QJsonArray{calls} 会选中拷贝构造，显式保留 RPC 约定的嵌套数组。
    arguments = QJsonArray{QJsonValue(calls)};
  } else {
    arguments.prepend(token);
  }
  QJsonObject request;
  request.insert(QStringLiteral("jsonrpc"), QStringLiteral("2.0"));
  request.insert(QStringLiteral("id"), QString::number(++nextRequestId_));
  request.insert(QStringLiteral("method"), method);
  request.insert(QStringLiteral("params"), arguments);

  QNetworkRequest http(QUrl(QStringLiteral("http://127.0.0.1:%1/jsonrpc")
                                .arg(rpcPort_)));
  http.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
  http.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                    QNetworkRequest::ManualRedirectPolicy);
  http.setTransferTimeout(5000);
  const auto id = request.value("id");
  auto *reply = network_.post(
      http, QJsonDocument(request).toJson(QJsonDocument::Compact));
  connect(reply, &QNetworkReply::finished, this,
          [reply, id, done = std::move(done)]() {
            const QByteArray body = reply->readAll();
            const auto networkError = reply->error();
            const QString networkMessage = reply->errorString();
            reply->deleteLater();
            if (!done)
              return;
            // aria2 的 JSON-RPC 错误也可能使用 HTTP 400。
            QJsonParseError parseError;
            const QJsonDocument response = QJsonDocument::fromJson(body, &parseError);
            if (parseError.error != QJsonParseError::NoError || !response.isObject()) {
              done({}, networkError != QNetworkReply::NoError
                           ? networkMessage
                           : QCoreApplication::translate("Download", "aria2 RPC 返回了无效 JSON"));
              return;
            }
            const QJsonObject object = response.object();
            if (object.value("id") != id || object.value("jsonrpc") != "2.0") {
              done({}, QCoreApplication::translate("Download", "aria2 RPC 响应与请求不匹配"));
              return;
            }
            if (object.contains(QStringLiteral("error"))) {
              const QJsonObject rpcError = object.value(QStringLiteral("error")).toObject();
              done({}, rpcError.value(QStringLiteral("message")).toString(
                           QCoreApplication::translate("Download", "aria2 RPC 请求失败")));
              return;
            }
            if (networkError != QNetworkReply::NoError) {
              done({}, networkMessage);
              return;
            }
            if (!object.contains(QStringLiteral("result"))) {
              done({}, QCoreApplication::translate("Download", "aria2 RPC 响应缺少 result"));
              return;
            }
            done(object.value(QStringLiteral("result")), {});
          });
}

void AriaManager::sendRpc(const QString &method, const QJsonArray &params,
                          RpcCompletion done) {
  if (!ready_) {
    if (done) done({}, QCoreApplication::translate("Download", "aria2 RPC 尚未就绪"));
    return;
  }
  // aria2 1.37 删除暂停/排队项时可能立即丢弃 GID。保留低层 RPC 调用
  // 成功的证据，随后 tellStatus 的 “not found” 才能解释成已取消。
  if ((method == "aria2.remove" || method == "aria2.forceRemove") &&
      params.size() == 1 && !params.first().toString().isEmpty()) {
    const auto gid = params.first().toString();
    for (const auto &job : std::as_const(jobs_)) {
      if (job->task->gid_ != gid || job->task->pending_ == Action::Cancel ||
          job->phase == Transfer::Phase::Retryable)
        continue;
      postRpc(method, params,
              [this, job, gid, done = std::move(done)](const QJsonValue &result,
                                                       const QString &error) {
                if (error.isEmpty() && result.toString() == gid && live(job) &&
                    job->task->gid_ == gid &&
                    job->phase != Transfer::Phase::Retryable) {
                  job->task->pending_ = Action::Cancel;
                  job->sent = Action::Cancel;
                  queue_.removeOne(job);
                  job->phase = Transfer::Phase::Running;
                  drive(job);
                }
                if (done)
                  done(result, error);
              });
      return;
    }
  }
  postRpc(method, params, std::move(done));
}

DownloadTaskPtr AriaManager::download(QStringList urls, QString directory,
                                      QString fileName) {
  return submit(DownloadTaskPtr::create(std::move(urls), std::move(directory),
                                        std::move(fileName)));
}

DownloadTaskPtr AriaManager::downloadFor(Category category, QStringList urls,
                                         QString directory, QString fileName,
                                         QString displayName) {
  auto task = DownloadTaskPtr::create(routeFiles(category, std::move(urls)), std::move(directory),
                                      std::move(fileName));
  task->managed_ = true;
  task->category_ = category;
  if (!displayName.isEmpty())
    task->displayName_ = std::move(displayName);
  return submit(task);
}

DownloadTaskPtr AriaManager::submit(const DownloadTaskPtr &task) {
  if (task->fileName_.isEmpty())
    task->fileName_ = QUrl(task->urls_.value(0)).fileName(QUrl::FullyDecoded);
  task->directory_ = QDir(task->directory_).absolutePath();
  auto reject = [this, &task](const QString &error) {
    task->retryAllowed_ = false;
    updateTask(task, State::Failed, 0, 0, error);
    return task;
  };
  const SubmissionGuard submission(*this);
  if (!submission)
    return reject(tr("正在安全回收存储空间，请稍后重新下载。"));
  if (!validRequest(task))
    return reject(tr("无效的 HTTP(S) 地址或目标文件名。"));
  const auto key = targetKey(task);
  if (const auto existing = targets_.value(key)) {
    if (existing->task->urls() == task->urls() &&
        existing->task->isManaged() == task->isManaged() &&
        existing->task->category() == task->category())
      return existing->task;
    return reject(tr("另一项下载正在使用相同的目标文件。"));
  }
  const QFileInfo output(QDir(task->directory_), task->fileName_);
  if (output.exists() || output.isSymLink() || output.isJunction())
    return reject(tr("目标文件已存在，未覆盖。"));

  auto job = std::make_shared<Transfer>();
  job->task = task;
  job->key = key;
  jobs_.insert(task.data(), job);
  targets_.insert(key, job);
  task->waitingForSlot_ = true;
  queue_.append(job);
  schedule();
  registerTask(task);
  return task;
}

bool AriaManager::setConcurrency(int value) {
  if (value < 1 || value > maxConcurrency)
    return false;
  if (concurrency_ != value) {
    concurrency_ = value;
    schedule();
    emit concurrencyChanged(value);
  }
  return true;
}

bool AriaManager::live(const Job &job) const {
  return job && jobs_.value(job->task.data()) == job;
}

void AriaManager::schedule() {
  if (occupied_ == 0 &&
      std::none_of(jobs_.cbegin(), jobs_.cend(),
                   [](const auto &job) { return !job->task->gid_.isEmpty(); }))
    pollTimer_.stop();
  if (pumpScheduled_ || queue_.isEmpty() || occupied_ >= concurrency_)
    return;
  pumpScheduled_ = true;
  QTimer::singleShot(0, this, [this] {
    pumpScheduled_ = false;
    pump();
  });
}

void AriaManager::pump() {
  if (waitingForEngine_ || !stoppingReason_.isEmpty() || queue_.isEmpty())
    return;
  if (!ready_) {
    waitingForEngine_ = true;
    ensureReady([this](bool ok, const QString &error) {
      waitingForEngine_ = false;
      if (ok) {
        schedule();
        return;
      }
      const QPointer<AriaManager> guard(this);
      const auto snapshot = queue_;
      for (const auto &job : snapshot) {
        if (live(job))
          settle(job, State::Failed, tr("启动下载服务失败。%1").arg(error));
        if (!guard)
          return;
      }
    });
    return;
  }
  const QPointer<AriaManager> guard(this);
  if (!pollTimer_.isActive())
    pollTimer_.start();
  while (occupied_ < concurrency_ && !queue_.isEmpty()) {
    const auto job = queue_.takeFirst();
    job->slot = true;
    job->task->waitingForSlot_ = false;
    ++occupied_;
    if (job->task->gid_.isEmpty())
      startTransfer(job);
    else {
      job->phase = Transfer::Phase::Running;
      drive(job); // 已在 aria2 中暂停，等待空闲名额后再发 unpause。
    }
    if (!guard)
      return;
  }
}

void AriaManager::startTransfer(const Job &job) {
  const auto &task = job->task;
  const QDir dir(task->directory());
  if (!dir.exists() && (task->isManaged() || !dir.mkpath(".")))
    return settle(job, State::Failed, tr("下载目录不存在或无法创建。"));
  if (targetKey(task) != job->key)
    return settle(job, State::Failed, tr("下载目录已改变，已停止写入。"));

  // 每次尝试独占目标文件系统上的临时目录。只有经 tellStatus 确认的完整文件
  // 才能发布到调用者指定的路径；失败、重试和取消都不会复用旧的控制文件。
  job->scratch =
      std::make_unique<QTemporaryDir>(dir.filePath(".zml-transfer-XXXXXX"));
  if (!job->scratch->isValid())
    return settle(job, State::Failed, tr("无法创建下载暂存目录。"));
  job->phase = Transfer::Phase::Adding;
  job->rpcBusy = true;
  // 预先指定 GID，在 addUri 响应丢失时仍可确认任务状态，避免重复提交。
  task->gid_ = QUuid::createUuid().toString(QUuid::Id128).left(16);
  QJsonObject options{
      {"dir", job->scratch->path()}, {"out", "payload"}, {"gid", task->gid_}};
  // 单连接按列表顺序选择 URI，避免分片并行请求低优先级镜像。
  if (task->isManaged() && task->urls().size() > 1) {
    options.insert("uri-selector", "inorder");
    options.insert("split", "1");
  }
  if (task->sourceHosts().contains("mod.mcimirror.top"))
    options.insert("user-agent", zml::sources::userAgent);
  sendRpc("aria2.addUri", {QJsonArray::fromStringList(task->urls()), options},
          [this, job](const QJsonValue &result, const QString &error) {
            if (!live(job))
              return;
            job->rpcBusy = false;
            job->phase = Transfer::Phase::Running;
            if (!error.isEmpty() || result.toString() != job->task->gid_)
              job->errors = 1;
            drive(job);
          });
}

void AriaManager::releaseSlot(const Job &job) {
  if (job->slot) {
    --occupied_;
    job->slot = false;
  }
}

bool AriaManager::perform(const DownloadTaskPtr &task, Action action) {
  const auto job = jobs_.value(task.data());
  if (!job)
    return false;
  using Phase = Transfer::Phase;
  job->sent = Action::None;
  job->commandPolls = 0;
  task->error_.clear();
  if (action == Action::Retry) {
    if (job->phase != Phase::Retryable)
      return false;
    ++task->attempt_;
    task->gid_.clear();
    job->phase = Phase::Queued;
    job->errors = 0;
    job->lastPoll.invalidate();
    task->waitingForSlot_ = true;
    queue_.append(job);
    schedule();
    updateTask(task, State::Waiting, 0, 0);
    return true;
  }
  if (action == Action::Pause && job->phase == Phase::Queued) {
    queue_.removeOne(job);
    job->phase = Phase::Paused;
    updateTask(task, State::Paused, task->completedBytes(), task->totalBytes());
    return true;
  }
  if (action == Action::Resume) {
    job->phase = Phase::Queued;
    if (!task->gid_.isEmpty())
      task->pending_ = Action::Resume;
    task->waitingForSlot_ = true;
    queue_.append(job);
    schedule();
    updateTask(task, State::Waiting, task->completedBytes(),
               task->totalBytes());
    return true;
  }
  if (action == Action::Cancel) {
    queue_.removeOne(job);
    if (task->gid_.isEmpty() || job->phase == Phase::Retryable) {
      settle(job, State::Removed, tr("已取消下载。"));
      return true;
    }
    if (job->phase != Phase::Adding)
      job->phase = Phase::Running;
  }
  task->pending_ = action;
  drive(job);
  emit taskChanged(task);
  return true;
}

void AriaManager::refreshTask(const DownloadTaskPtr &task) {
  const auto job = jobs_.value(task.data());
  if (!job || task->gid_.isEmpty())
    return;
  const int interval =
      job->phase == Transfer::Phase::Paused ? 2000 : pollMs / 2;
  if (job->lastPoll.isValid() && job->lastPoll.elapsed() < interval)
    return;
  drive(job);
}

// 每个 GID 至多一个在途 RPC。命令返回 GID 只是受理，状态仍以 tellStatus 为准。
void AriaManager::drive(const Job &job) {
  if (!ready_ || job->rpcBusy ||
      (job->phase != Transfer::Phase::Running &&
       job->phase != Transfer::Phase::Paused))
    return;
  const auto &task = job->task;
  const auto action = task->pending_;
  job->rpcBusy = true;
  if (action != Action::None && job->sent != action) {
    const auto method = action == Action::Pause    ? "aria2.pause"
                        : action == Action::Resume ? "aria2.unpause"
                                                   : "aria2.remove";
    job->sent = action;
    sendRpc(
        action == Action::Cancel && job->commandPolls >= 6
            ? QStringLiteral("aria2.forceRemove")
            : QString::fromLatin1(method),
        {task->gid_},
        [this, job, action](const QJsonValue &result, const QString &error) {
          if (!live(job))
            return;
          job->rpcBusy = false;
          if (action == job->task->pending_ &&
              (!error.isEmpty() || result.toString() != job->task->gid_))
            job->commandPolls = qMax(5, job->commandPolls);
          drive(job);
        });
    return;
  }
  job->lastPoll.start();
  static const QJsonArray fields{
      "gid",         "status",        "completedLength",
      "totalLength", "downloadSpeed", "errorCode"};
  sendRpc("aria2.tellStatus", {task->gid_, fields},
          [this, job](const QJsonValue &result, const QString &error) {
            if (!live(job))
              return;
            job->rpcBusy = false;
            const auto status = result.toObject();
            if (!error.isEmpty() || status.value("gid") != job->task->gid_) {
              if (error.contains("GID") && error.contains("not found"))
                return settle(job, State::Failed,
                              tr("aria2 已找不到该下载任务。"));
              if (++job->errors >= 3)
                return stopUnresponsive();
              job->task->error_ = tr("暂时无法查询下载状态，正在重连…");
              job->task->bytesPerSecond_ = 0;
              emit taskChanged(job->task);
              return;
            }
            const QPointer<AriaManager> guard(this);
            inspect(job, status);
            if (guard && live(job) && job->task->pending_ != Action::None &&
                job->sent != job->task->pending_)
              drive(job);
          });
}

void AriaManager::inspect(const Job &job, const QJsonObject &status) {
  const auto &task = job->task;
  const QString name = status.value("status").toString();
  bool totalOk = false, completedOk = false;
  const auto total =
      status.value("totalLength").toString().toLongLong(&totalOk);
  const auto completed =
      status.value("completedLength").toString().toLongLong(&completedOk);
  const auto speed = status.value("downloadSpeed").toString().toLongLong();
  if (name == "removed")
    return settle(job, State::Removed, tr("已取消下载。"));
  if (name == "error") {
    const auto code = status.value("errorCode").toString().toInt();
    return settle(job, State::Failed, downloadFailure(code), true);
  }
  if (name == "complete") {
    if (task->pending_ == Action::Cancel)
      return settle(job, State::Removed, tr("已取消下载。"));
    const QFileInfo file(job->scratch->filePath("payload"));
    const QFileInfo target(QDir(task->directory()), task->fileName());
    if (!completedOk || !totalOk || completed < 0 || completed != total ||
        !file.isFile() || file.isSymLink() || file.isJunction() ||
        file.size() != completed ||
        QFileInfo::exists(file.filePath() + ".aria2"))
      return settle(job, State::Failed, tr("下载文件不完整，未发布。"), true);
    if (target.exists() || target.isSymLink() || target.isJunction() ||
        targetKey(task) != job->key ||
        !QFile::rename(file.filePath(), target.filePath()))
      return settle(job, State::Failed,
                    tr("目标发生变化或文件无法保存，未覆盖已有文件。"));
    task->completedBytes_ = completed;
    task->totalBytes_ = total;
    return settle(job, State::Complete);
  }
  if ((name != "paused" && name != "active" && name != "waiting") ||
      !completedOk || !totalOk || completed < 0 || total < 0) {
    if (++job->errors >= 3)
      stopUnresponsive();
    return;
  }
  job->errors = 0;
  // 低频复查已暂停的远端 GID，识别其他 RPC 调用造成的移除或恢复。
  // 查询在途时用户也可能已经请求恢复并排队，不能让旧快照抢占并发名额。
  if (job->phase == Transfer::Phase::Queued)
    return;
  const bool paused = name == "paused";
  if (job->phase == Transfer::Phase::Paused && !paused) {
    job->phase = Transfer::Phase::Running;
    job->slot = true;
    ++occupied_;
  }
  const auto action = task->pending_;
  QString warning;
  if ((action == Action::Pause && paused) ||
      (action == Action::Resume && !paused)) {
    task->pending_ = Action::None;
    job->sent = Action::None;
  } else if (action != Action::None && job->sent == action &&
             ++job->commandPolls >= 6) {
    if (action == Action::Cancel) {
      // 取消已经受理，绝不允许迟到的 complete 发布文件。
      if (job->commandPolls >= 12)
        return stopUnresponsive();
      job->sent = Action::None;
    } else {
      warning = action == Action::Pause ? tr("暂停未生效，请重试。")
                                        : tr("恢复未生效，请重试。");
      task->pending_ = Action::None;
      job->sent = Action::None;
    }
  }
  if (paused && task->pending_ == Action::None) {
    job->phase = Transfer::Phase::Paused;
    releaseSlot(job);
    schedule();
  }
  const State state = paused             ? State::Paused
                      : name == "active" ? State::Active
                                         : State::Waiting;
  updateTask(task, state, completed, total, warning, speed);
}

void AriaManager::settle(const Job &job, State state, const QString &message,
                         bool retryable) {
  if (!live(job))
    return;
  const auto task = job->task;
  const bool cancelled = task->pending_ == Action::Cancel;
  if (cancelled)
    state = State::Removed;
  if (ready_ && !task->gid_.isEmpty() &&
      job->phase != Transfer::Phase::Retryable)
    sendRpc("aria2.removeDownloadResult", {task->gid_}, {});
  job->scratch.reset();
  releaseSlot(job);
  queue_.removeOne(job);
  task->pending_ = Action::None;
  if (state == State::Failed && task->isManaged() && retryable) {
    // 业务层一旦收到终态就会释放临时目录和事务。有限等待期间只重试传输，
    // 不会重放安装、验证或提交回调。无人操作时自动失败，避免一直持锁。
    job->phase = Transfer::Phase::Retryable;
    task->retryUntil_.setRemainingTime(retryMs);
    state = State::Retryable;
  } else {
    targets_.remove(job->key);
    jobs_.remove(task.data());
  }
  schedule();
  updateTask(task, state, task->completedBytes_, task->totalBytes_,
             cancelled ? tr("已取消下载。") : message);
}

void AriaManager::stopUnresponsive() {
  if (!stoppingReason_.isEmpty())
    return;
  stoppingReason_ = tr("无法确认 aria2 RPC 状态，下载服务已断开。");
  ready_ = false;
  // 仅关闭本管理器启动的进程。等 finished 后才能让业务清理暂存目录。
  if (ariaProcess_.state() != QProcess::NotRunning)
    ariaProcess_.kill();
  else
    disconnected(std::exchange(stoppingReason_, {}));
}

void AriaManager::disconnected(const QString &reason) {
  ready_ = false;
  rpcSecret_.clear();
  ++startupEpoch_;
  const auto snapshot = jobs_.values();
  const QPointer<AriaManager> guard(this);
  for (const auto &job : snapshot) {
    settle(job, State::Failed, reason);
    if (!guard)
      return;
  }
  emit engineStopped(reason);
}
