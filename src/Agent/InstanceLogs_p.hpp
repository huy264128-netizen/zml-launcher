#pragma once

#include "InstanceTools_p.hpp"

namespace zml::agent::detail {
enum class LogKind { Latest, Launcher, Crash, HotSpot };

struct LogWindow {
  QByteArray bytes;
  FileIdentity id;
  qint64 modifiedMs = 0;
  bool truncated = false;
};

// 只接受固定实例文件和规范报告名。窗口由来源决定，调用者不能传入偏移或长度。
bool validLogName(LogKind kind, const QString &name);
std::optional<LogWindow> readLogWindow(const Folder &game, LogKind kind,
                                       const QString &name);
QString logExcerpt(QString line);
} // namespace zml::agent::detail
