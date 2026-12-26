#pragma once

#include "Download/AriaInstaller.hpp"
#include "Download/DownloadManager.hpp"
#include <QElapsedTimer>
#include <QHash>
#include <QJsonArray>
#include <QJsonValue>
#include <QNetworkAccessManager>
#include <QProcess>
#include <QTemporaryFile>
#include <QTimer>
#include <functional>
#include <memory>
#include <vector>

// 自行管理 aria2c 子进程，通过仅监听本机的 JSON-RPC 操作下载任务。
class AriaManager final : public DownloadManager {
  Q_OBJECT
public:
  using Completion = std::function<void(bool, const QString &)>;
  using RpcCompletion = std::function<void(const QJsonValue &, const QString &)>;

  explicit AriaManager(QObject *parent = nullptr);
  ~AriaManager() override;

  bool isReady() const { return ready_; }
  // 仅在缺少 aria2c 时请求平台安装，完成后通过回调返回结果。
  void installAria2(Completion done);
  // 检测、按需安装并启动私有 RPC 进程；同一启动过程可等待多个回调。
  void ensureReady(Completion done);
  // params 不包含认证令牌，管理器会自动添加。
  void sendRpc(const QString &method, const QJsonArray &params,
               RpcCompletion done);
  DownloadTaskPtr download(QStringList urls, QString directory,
                           QString fileName = {}) override;
  DownloadTaskPtr downloadFor(Category category, QStringList urls,
                              QString directory, QString fileName,
                              QString displayName = {}) override;
  void refreshTask(const DownloadTaskPtr &task) override;
  bool supportsMetadataRanges() const override { return true; }
  bool ownsPolling() const override { return true; }
  int concurrency() const override { return concurrency_; }
  bool setConcurrency(int value) override;

signals:
  void engineStopped(const QString &reason);

private:
  struct Transfer;
  using Job = std::shared_ptr<Transfer>;
  QHash<const DownloadTask *, Job> jobs_;
  QHash<QString, Job> targets_;
  QList<Job> queue_;
  QTimer pollTimer_;
  int concurrency_ = 32;
  int occupied_ = 0;
  bool pumpScheduled_ = false;
  bool waitingForEngine_ = false;
  QString stoppingReason_;

  bool supports(Action action) const override { return action != Action::None; }
  bool perform(const DownloadTaskPtr &task, Action action) override;
  DownloadTaskPtr submit(const DownloadTaskPtr &task);
  bool live(const Job &job) const;
  void schedule();
  void pump();
  void startTransfer(const Job &job);
  void drive(const Job &job);
  void inspect(const Job &job, const QJsonObject &status);
  void releaseSlot(const Job &job);
  void settle(const Job &job, DownloadTask::State state,
              const QString &message = {}, bool retryable = false);
  void disconnected(const QString &reason);
  void stopUnresponsive();

  QNetworkAccessManager network_;
  QProcess ariaProcess_;
  AriaInstaller installer_;
  QTimer startupTimer_;
  QElapsedTimer startupElapsed_;
  std::unique_ptr<QTemporaryFile> rpcConfig_;
  std::vector<Completion> pendingReady_;
  QString rpcSecret_;
  quint16 rpcPort_ = 0;
  quint64 nextRequestId_ = 0;
  quint64 startupEpoch_ = 0;
  bool ready_ = false;
  bool starting_ = false;
  bool probing_ = false;

  void startAria();
  void probeAria();
  void finishStartup(bool success, const QString &error = {});
  void postRpc(const QString &method, const QJsonArray &params,
               RpcCompletion done);
};
