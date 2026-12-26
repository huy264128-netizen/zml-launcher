#pragma once

#include "InstanceTools_p.hpp"
#include <QSaveFile>

namespace zml::agent::detail::config {
// 与普通文本操作共用整份文件的白名单、内容检查和禁止直接写入的临时文件。
struct Contents {
  QByteArray bytes;
  std::optional<FileIdentity> identity;
  bool operator==(const Contents &) const = default;
};
struct FileAccess {
  std::function<std::optional<Contents>(const Folder &, const QString &)> read;
  std::function<bool(const QByteArray &, const QString &)> safeText;
  std::function<std::unique_ptr<QSaveFile>(const Folder &, const QString &,
                                           const QByteArray &)>
      stage;
};

[[nodiscard]] FileAccess fileAccess();
void addTools(QList<ToolSpec> &tools, const Folder &game, FileAccess access);
} // namespace zml::agent::detail::config
