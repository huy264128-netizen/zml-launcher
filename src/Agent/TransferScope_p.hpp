#pragma once

#include "InstanceTools_p.hpp"
#include <QFileInfo>

namespace zml::agent::detail::transfers {
// 目录由实例工厂或业务回调给出。目录、上级容器和游戏根均需保持原身份。
struct Scope {
  QString game, root;
  FileIdentity gameId, parentId, rootId;
  bool operator==(const Scope &) const = default;

  static std::optional<Scope> from(const QDir &game) {
    if (!game.isAbsolute() || game.isRoot())
      return {};
    const QFileInfo dir(game.absolutePath());
    const auto parent = dir.dir();
    const auto root = QFileInfo(parent.absolutePath()).dir();
    if ((parent.dirName() != "instances" && parent.dirName() != "versions") ||
        root.isRoot() || root.absolutePath().startsWith("//") ||
        dir.absoluteFilePath() != dir.canonicalFilePath())
      return {};
    const auto gameId = directoryIdentity(dir.filesystemFilePath());
    const auto parentId = directoryIdentity(parent.filesystemAbsolutePath());
    const auto rootId = directoryIdentity(root.filesystemAbsolutePath());
    if (!gameId || !parentId || !rootId)
      return {};
    return Scope{dir.absoluteFilePath(), root.absolutePath(), *gameId,
                 *parentId, *rootId};
  }

  static std::optional<Scope> from(const InstanceTarget &target) {
    if (!target.identity)
      return {};
    const auto result = from(QDir(target.directory));
    if (!result || result->game != target.directory ||
        result->gameId != *target.identity)
      return {};
    return result;
  }

  [[nodiscard]] bool valid() const { return from(QDir(game)) == *this; }
};
} // namespace zml::agent::detail::transfers
