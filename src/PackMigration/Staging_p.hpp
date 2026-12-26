#pragma once

#include "Migration_p.hpp"
#include "ModUpdate/UpdatePlan.hpp"

namespace PackMigration {
struct Stage {
  Stage(Plan plan, ModLibrary library);
  Plan plan;
  ModLibrary library;
  QTemporaryDir workspace;
  QDir work, result;
  QMap<QString, QString> entries;
  ModUpdate::Plan update;
};

Result<std::shared_ptr<Stage>> prepare(Plan plan, ModLibrary library,
                                       Cancellation cancel);
Result<Outcome> publish(const std::shared_ptr<Stage> &stage, Version runtime,
                        bool reused, Cancellation cancel);
} // namespace PackMigration
