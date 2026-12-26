#pragma once

#include "ConfigAssistant_p.hpp"
#include "TransferScope_p.hpp"

namespace zml::agent::detail::config {
inline constexpr int maxFiles = 8, maxChanges = 16;
struct Context {
  Folder game;
  transfers::Scope scope;
  FileAccess access;
  [[nodiscard]] bool current() const {
    return game.valid() && game.id == scope.gameId && game.path == scope.game &&
           scope.valid();
  }
};

struct Edit {
  QString key, type;
  QByteArray before, after;
};
struct Change {
  QString path, format, directories;
  Contents before;
  QByteArray after;
  QList<Edit> edits;
};
struct Plan {
  Context context;
  Contents journal;
  std::optional<FileIdentity> journalParent;
  QList<Change> files;
  QByteArray pending, finished;
  bool undo = false, recovery = false;
};

// pending 写在首个文件发布前。重启后按需检查，不自动恢复任何文件。
struct Journal {
  QJsonObject ready, pending;
  QJsonObject active() const { return pending.isEmpty() ? ready : pending; }
  QByteArray bytes(const Context &) const;
};
QString parents(const Context &, const QString &path);
QString reference(const QJsonObject &batch);
std::optional<Journal> loadJournal(Plan &plan);
bool matches(const Plan &plan);

// 仅已批准的读取操作会向模型返回标量。事务预览及错误不能充当文件读取接口。
QJsonObject values(const Context &, const QJsonObject &, std::stop_token);
std::expected<Plan, QJsonObject> prepare(const Context &, const QJsonObject &,
                                         std::stop_token);
QJsonObject publish(const Plan &, std::stop_token);
} // namespace zml::agent::detail::config
