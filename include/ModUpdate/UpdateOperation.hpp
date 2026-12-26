#pragma once

#include "Download/DownloadManager.hpp"
#include "ModUpdate/UpdatePlan.hpp"

namespace ModUpdate {
using TaskAdded = std::function<void(DownloadTaskPtr)>;

// 在下载管理器所属线程调用。远程整合包需要先下载并核验包本身才能列出变更。
void previewRemotePack(DownloadManager &downloads, Target target,
                       ModRelease release, QString originalSha512,
                       TaskAdded added, std::function<void(Plan)> finished,
                       Cancellation cancelled = {});

// 一个实例一次事务。多实例调用方逐个执行并分别报告结果。
// 可在发布之前请求取消，已提交的下载持有暂存目录直至结束。
void apply(DownloadManager &downloads, Plan plan, TaskAdded added,
           std::function<void(Result<void>)> finished,
           Cancellation cancelled = {}, ModWriteGuard beforeWrite = {});
} // namespace ModUpdate
