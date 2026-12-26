#pragma once

#include "Download/DownloadManager.hpp"
#include <QDir>
#include <QThread>
#include <utility>

// 业务直接提供本次操作的实例。不能从临时目录、显示名、当前选中项或 URL
// 推断归属。
// 未启用观察器的独立页面仍沿用原有通知，不要求链接助手或保存任务记录。
namespace zml::downloads {
using Added = std::function<void(DownloadTaskPtr)>;

class InstanceTaskObserver : public QObject {
public:
  explicit InstanceTaskObserver(DownloadManager &manager) : QObject(&manager) {}
  virtual Added bind(const QDir &game, Added next) = 0;

  static InstanceTaskObserver *find(DownloadManager &manager) {
    if (manager.thread() != QThread::currentThread())
      return nullptr;
    for (auto *child : manager.children())
      if (auto *observer = dynamic_cast<InstanceTaskObserver *>(child))
        return observer;
    return nullptr;
  }
};

inline Added forInstance(DownloadManager &manager, const QDir &game,
                         Added next = {}) {
  if (auto *observer = InstanceTaskObserver::find(manager))
    return observer->bind(game, std::move(next));
  return next;
}
} // namespace zml::downloads
