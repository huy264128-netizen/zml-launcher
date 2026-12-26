#pragma once

#include "Download/DownloadManager.hpp"
#include "ModLibrary/InstanceResources.hpp"
#include <QTemporaryDir>
#include <functional>

// 独占暂存目录，持有到整合包解析结束。仅接受可校验的客户端归档。
bool isModpackArchive(const ModFile &file, const QString &sourceId);
using ArchiveDownload = std::expected<std::shared_ptr<QTemporaryDir>, QString>;
QFuture<ArchiveDownload>
downloadModpackArchive(DownloadManager &downloads, const QString &sourceId,
                       const ModFile &file,
                       std::function<void(DownloadTaskPtr)> added);

// 与 DownloadManager 同线程。命中共享资源库时不创建下载任务。
void installResource(
    DownloadManager &downloads, InstanceResources resources,
    ResourceTarget target, ModRef ref, ModFile file,
    std::function<void(DownloadTaskPtr)> added,
    std::function<void(std::expected<ResourceInstall, QString>)> done);
