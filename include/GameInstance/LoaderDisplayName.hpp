#pragma once

#include <QString>

namespace zml {
// 仅用于显示。未知加载器保留原标识，避免将其误标为原版。
inline QString loaderDisplayName(const QString &loader) {
  if (loader == "vanilla")
    return QStringLiteral("Minecraft");
  if (loader == "fabric")
    return QStringLiteral("Fabric");
  if (loader == "quilt")
    return QStringLiteral("Quilt");
  if (loader == "neoforge")
    return QStringLiteral("NeoForge");
  if (loader == "forge")
    return QStringLiteral("Forge");
  if (loader == "optifine")
    return QStringLiteral("OptiFine");
  if (loader == "liteloader")
    return QStringLiteral("LiteLoader");
  if (loader == "rift")
    return QStringLiteral("Rift");
  if (loader == "cleanroomLoader" || loader == "cleanroomloader")
    return QStringLiteral("CleanroomLoader");
  return loader;
}
} // namespace zml
