#pragma once

#include "../GameInstance/InstanceLifecycle_p.hpp"
#include <QCoreApplication>
#include "InstallVersion/Modpack.hpp"
#include "ModLibrary/ModLibrary.hpp"
#include "PackMigration/PackMigration.hpp"

namespace PackMigration {
namespace fs = zml::lifecycle::detail;
using fs::require;

inline void checkCancel(const Cancellation &cancel) {
  require(!cancel || !cancel->load(), QCoreApplication::translate("PackMigration", "操作已取消。"));
}

template <typename T> T checked(Result<T> result) {
  if (!result)
    throw fs::Failure{result.error()};
  if constexpr (!std::is_void_v<T>)
    return std::move(*result);
}

struct File {
  ModFile expected;
  ModRef ref;
  QString local; // 覆盖文件、已解析来源，或摘要与目标完全一致的本地文件
};

struct PlanData {
  Preview view;
  FileIdentity sourceId;
  fs::Tree original;
  QStringList copies;
  QMap<QString, File> incoming;
  QJsonObject manifest;
  std::shared_ptr<const Modpack> lease;
};

struct UndoData {
  QDir root, source, target;
  FileIdentity sourceId, targetId;
  fs::Tree published;
};

bool sameName(const QString &a, const QString &b);
void checkSelection(const QDir &root, const QString &name);
FileIdentity identity(const QDir &dir);
QJsonObject config(const VersionSpec &spec);
QString loader(const VersionSpec &spec);
void checkJars(const VersionSpec &target, const QMap<QString, QString> &jars,
               QStringList &blockers, QStringList &warnings,
               const Cancellation &cancel);
void verifySource(const PlanData &plan);
void verifyRuntimeMetadata(const QDir &root, Version version,
                           VersionSpec target);
void verifyRuntime(const QDir &root, const Version &version,
                   const VersionSpec &target, const Cancellation &cancel);
} // namespace PackMigration
