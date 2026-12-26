#pragma once

#include "ModUpdate/CurseForgeUpdates.hpp"
#include "Update_p.hpp"
#include <QJsonArray>

namespace ModUpdate::cf {
inline const QString id = QStringLiteral("curseforge");

struct Pin {
  ModRef ref;
  ResourceKind kind;
  QString title;
  ModRelease release;
};
// CurseForge 文件 ID 全局唯一，且同一项目可能同时有旧版和新版。
using Pins = QMap<QString, Pin>;

struct Origin {
  std::optional<ModFile> digest;
  QJsonObject pack; // 未记录或来自其他来源时为空
  QSet<QString> managed;
  QSet<QString> fixedProjects;
};

struct Archive {
  std::shared_ptr<Modpack> pack;
  QString sha512;
  QJsonArray files;
  QJsonObject overrides;
  QStringList skipped;
  bool jsonOnly = false;
};

bool validId(const QString &value);
Result<void> captureTarget(Target &target);
bool disabledConflict(const QDir &game, const QString &path);
QString detectedLoader(const VersionSpec &spec);
bool matchesLoader(const Target &target);
bool sameRelease(const ModRelease &lhs, const ModRelease &rhs);
Result<QString> destination(const Target &target, ResourceKind kind,
                            const ModRelease &release);
Result<Pins> resolve(const Target &target, const QList<ModRef> &refs,
                     const Cancellation &cancel);
Result<Origin> origin(const Target &target);
QJsonObject dependencies(const VersionSpec &spec);
Result<void> validateFiles(const QJsonObject &files);
bool overlay(const QString &path);
Result<Archive> readArchive(const Target &target, const QString &path,
                            const Cancellation &cancel);
} // namespace ModUpdate::cf

namespace ModUpdate {
struct SourcePlanData {
  Plan plan;
  cf::Pins pins;

  static SourcePlan wrap(Plan plan, cf::Pins pins) {
    return SourcePlan(std::make_shared<const SourcePlanData>(
        SourcePlanData{std::move(plan), std::move(pins)}));
  }
  Result<Plan> recheck(const Cancellation &cancel) const;
};
} // namespace ModUpdate
