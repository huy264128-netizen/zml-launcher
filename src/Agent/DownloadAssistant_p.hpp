#pragma once

#include "Agent/InstanceTools.hpp"
#include "Storage/StorageAudit.hpp"

namespace zml::agent::detail {
// 只在下载管理器线程安装。观察器由管理器拥有，清除历史时同步失效。
void observeDownloads(DownloadManager &manager);
[[nodiscard]] QList<ToolSpec> downloadTools(const InstanceTarget &target,
                                            DownloadManager &manager);

// 仅由 LauncherPages 的 StorageCoordinator 在 GUI 线程提供。后台只有值快照。
struct StorageInput {
  storage::Request request;
  quint64 revision;
  bool idle;
};
using StorageSource = std::function<std::optional<StorageInput>()>;
[[nodiscard]] ToolSpec storagePreview(const InstanceTarget &target,
                                      StorageSource source);
} // namespace zml::agent::detail
