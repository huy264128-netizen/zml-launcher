#pragma once

#include "Download/DownloadManager.hpp"
#include "ModLibrary/InstanceResources.hpp"
#include <functional>

// 与 DownloadManager 同线程。命中共享资源库时不创建下载任务。
void installResource(
    DownloadManager &downloads, InstanceResources resources,
    ResourceTarget target, ModRef ref, ModFile file,
    std::function<void(DownloadTaskPtr)> added,
    std::function<void(std::expected<ResourceInstall, QString>)> done);
