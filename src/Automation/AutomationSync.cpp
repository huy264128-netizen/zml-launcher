#include "AutomationService_p.hpp"
#include <QCoreApplication>
#include <QFileInfo>
#include <QLocale>

namespace zml::automation {
using namespace zml::storage;
namespace {
QString reviewReason(const SyncPlan &plan, SyncMode mode) {
  if (plan.needsRevisionChoice() || plan.mergesBranches() || plan.heads().size() > 1)
    return QCoreApplication::translate("Automation", "云端有多个版本，请在「云同步」中手动选择。");
  if (plan.needsModTrust())
    return QCoreApplication::translate("Automation", "接收模组需要单独确认来源，请手动检查。");
  for (const auto &item : plan.items()) {
    if (item.conflict || item.action == SyncAction::PreserveBoth)
      return QCoreApplication::translate("Automation", "发现冲突，请在云同步中核对双方副本。");
    const bool upload = item.action == SyncAction::Upload;
    if ((upload && mode == SyncMode::Download) || (!upload && mode == SyncMode::Upload))
      return QCoreApplication::translate("Automation", "部分文件需要按未授权的方向同步，本次未传输任何文件。");
    // 世界和模组整组发布，不能只检查新增文件。版本清单没有文件数，必须单独判断。
    const auto files = upload ? item.remoteFiles : item.localFiles;
    const bool manifest = item.group == "instance" &&
        !(upload ? plan.remoteVersion() : plan.localVersion()).isEmpty();
    if (files > 0 || manifest)
      return QCoreApplication::translate("Automation", "同步可能替换已有内容，请手动预览并确认。");
    for (const auto &diff : item.differences) {
      if (!(upload ? diff.remoteHash : diff.localHash).isEmpty() || (diff.sharingChanged && !upload))
        return QCoreApplication::translate("Automation", "同步会改变已有文件或共享链接，请手动确认。");
    }
  }
  return {};
}

QString transferSize(qint64 bytes) {
  const QLocale locale;
  // Qt 对小于 1 KiB 的值使用系统语言的字节名称，可能与界面语言不同。
  if (bytes < 1024) return locale.toString(bytes) + QStringLiteral(" B");
  return locale.formattedDataSize(bytes);
}

QString summary(const SyncPlan &plan, const QString &detail) {
  const auto estimate = plan.estimate();
  return QCoreApplication::translate("Automation", "预览 %1 组变更，预计上传 %2，下载 %3。%4")
      .arg(QLocale().toString(plan.items().size()), transferSize(estimate.uploadBytes),
           transferSize(estimate.downloadBytes), detail);
}
} // namespace

bool InstanceAutomation::Private::verify(const Job &job) {
  if (!current(job)) return false;
  if (job->stop->load()) {
    cancelled(job);
    return false;
  }
  const auto &r = job->request;
  if (!storage || storage->state() != StorageManager::State::Ready) {
    finish(job, Outcome::Failed, QCoreApplication::translate("Automation", "存储服务不可用或正忙，请稍后重试。"));
    return false;
  }
  const auto target = resolve ? resolve(r.game) : std::nullopt;
  const auto confirmed = q->approval(r.game, r.settings.policy.sync);
  if (!confirmed || confirmed->stamp != r.settings.approval || detail::readSettings(profile, r.game) != r.settings) {
    finish(job, Outcome::NeedsReview, QCoreApplication::translate("Automation", "实例、自动化设置、同步绑定或账号授权已更改，请重新核对并保存。"));
    return false;
  }
  const auto &binding = confirmed->binding;
  const auto root = QFileInfo(QFileInfo(r.game.absolutePath()).dir().absolutePath()).dir();
  if (!target || !target->root.isAbsolute() || !target->game.isAbsolute() ||
      detail::keyFor(target->game) != detail::keyFor(r.game) || detail::keyFor(target->root) != detail::keyFor(root) ||
      (!job->binding.accountId.isNull() && (job->binding != binding || target->version != job->target.version))) {
    finish(job, Outcome::NeedsReview, QCoreApplication::translate("Automation", "实例路径、版本或绑定发生变化，请重新选择并检查。"));
    return false;
  }
  if (runs.contains(detail::keyFor(r.game)) || !InstanceModLock::acquire(r.game)) {
    finish(job, Outcome::Failed, QCoreApplication::translate("Automation", "实例正在运行或修改，请稍后重试。"));
    return false;
  }
  job->target = *target;
  job->binding = binding;
  return true;
}

void InstanceAutomation::Private::pump() {
  if (manual || cloud || waiting.isEmpty()) return;
  const auto job = cloud = waiting.takeFirst();
  if (!stage(job, Stage::Checking) || !verify(job)) return;
  // 与运行会话、实例迁移及存储回收使用同一把跨进程锁。同步内部仍会独立复核和锁定文件。
  auto lock = detail::reservePublication(job->request.game);
  if (!lock) return finish(job, Outcome::Failed, lock.error());
  job->progress->publication = std::move(*lock);
  job->checking = true;
  if (!storage->check(job->binding.accountId, true)) {
    job->checking = false;
    finish(job, Outcome::Failed, QCoreApplication::translate("Automation", "存储检测未能启动，请稍后重试。"));
  }
}

void InstanceAutomation::Private::checked(Job job, const QUuid &id, const QString &error) {
  job->checking = false;
  if (!verify(job)) return;
  if (id != job->binding.accountId || !error.isEmpty()) {
    return finish(job, Outcome::Failed, QCoreApplication::translate("Automation", "账号检测失败，请检查授权和网络后重试。"));
  }
  for (const auto &account : storage->accounts()) {
    if (account.uuid == id && account.provider == Provider::S3) {
      // 只验证现有清单的读取权限，决不在桶内静默创建测试对象。
      auto future = InstanceSync::verifyS3(*storage, job->request.game, job->binding,
                                           S3Verification::ReadExisting, job->progress);
      follow(job, std::move(future), [this, job](const Result<S3SyncAccess> &access) {
        if (!verify(job)) return;
        if (!access) return finish(job, Outcome::NeedsReview, QCoreApplication::translate("Automation", "请在云同步中手动验证 S3 对象权限。"));
        preview(job, *access);
      });
      return;
    }
  }
  preview(job);
}

void InstanceAutomation::Private::preview(const Job &job, S3SyncAccess access) {
  if (!stage(job, Stage::Previewing) || !verify(job)) return;
  // 强制单向预览会隐藏已删除的组，或把单侧旧数据判为优先。始终先比较三方状态。
  const SyncOptions options{SyncDirection::Both, {}, std::move(access)};
  auto future = InstanceSync::preview(*storage, job->target, options, job->progress);
  follow(job, std::move(future), [this, job](const Result<SyncPlan> &result) { planned(job, result); });
}

void InstanceAutomation::Private::planned(const Job &job, const Result<SyncPlan> &result) {
  if (!verify(job)) return;
  if (!result)
    return finish(job, Outcome::Failed, QCoreApplication::translate("Automation", "同步预览失败。%1").arg(result.error()));
  const auto &plan = *result;
  QPointer guard(q);
  emit q->previewReady(job->report.id, job->request.game, plan);
  if (!guard || !verify(job)) return;
  const auto mode = job->request.settings.policy.sync;
  const auto problem = reviewReason(plan, mode);
  if (!problem.isEmpty()) return finish(job, Outcome::NeedsReview, summary(plan, problem));
  if (mode == SyncMode::Preview)
    return finish(job, Outcome::Previewed, summary(plan, QCoreApplication::translate("Automation", "未传输。")));
  // 首次比对时内容可能恰好相同。让原同步服务记录基线，之后才能辨别用户的主动删除。
  const bool baselineOnly = plan.items().isEmpty();
  if (baselineOnly && !plan.canApply())
    return finish(job, Outcome::Unchanged, QCoreApplication::translate("Automation", "没有需要传输的变更。"));
  if (!plan.canApply() || plan.id().isNull())
    return finish(job, Outcome::NeedsReview, QCoreApplication::translate("Automation", "请手动重新预览此同步计划。"));

  if (!stage(job, Stage::Applying) || !verify(job)) return;
  const SyncConsent consent{plan.id(), true, false};
  auto future = InstanceSync::apply(*storage, plan, consent, job->progress);
  follow(job, std::move(future), [this, job, baselineOnly](const Result<SyncStats> &transfer) {
    // 最终发布不可中断。即使取消请求与提交交错，成功提交也必须如实报告。
    if (transfer) {
      job->report.transfer = *transfer;
      if (baselineOnly)
        return finish(job, Outcome::Unchanged, QCoreApplication::translate("Automation", "两端内容相同，已记录比对结果，未传输实例内容。"));
      return finish(job, Outcome::Synced, QCoreApplication::translate("Automation", "已同步。上传 %1，下载 %2。")
          .arg(transferSize(transfer->uploadBytes), transferSize(transfer->downloadBytes)));
    }
    if (job->stop->load()) return cancelled(job);
    if (!verify(job)) return;
    finish(job, Outcome::Failed, QCoreApplication::translate("Automation", "同步失败，重试将重新预览。%1").arg(transfer.error()));
  });
}
} // namespace zml::automation
