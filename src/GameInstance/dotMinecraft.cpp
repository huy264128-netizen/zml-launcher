#include "GameInstance/dotMinecraft.hpp"
#include "AppContext/AppContext.hpp"
#include <stdexcept>
#include <utility>

DotMinecraft::DotMinecraft(QDir directory, AppContext &context)
    : appContext(context), dotMinecraftDirectory(directory.absolutePath()),
      configPath(dotMinecraftDirectory.filePath("zml")), launchMode(context.settings.defaultLaunchMode) {}

std::optional<DotMinecraft> DotMinecraft::open(QDir directory, AppContext &context) {
    if (!directory.exists())
        return std::nullopt;
    DotMinecraft result(std::move(directory), context);
    for (const auto &saved : context.minecraftDirs)
        if (saved.dotMinecraftDirectory.canonicalPath() == result.dotMinecraftDirectory.canonicalPath()) {
            result.launchMode = saved.launchMode;
            result.modHashIndex = saved.modHashIndex;
            break;
        }
    context.initializeInstances(result);
    return result;
}

DotMinecraft DotMinecraft::create(QDir directory, AppContext &context) {
    if (!directory.mkpath("zml") || !directory.mkpath("versions") || !directory.mkpath("instances"))
        throw std::runtime_error("Failed to create Minecraft directory");
    auto result = open(std::move(directory), context);
    if (!result) throw std::runtime_error("Cannot open Minecraft directory");
    return std::move(*result);
}

void DotMinecraft::configureConfig(ArrayConfigManager<DotMinecraft> &manager) {
    manager.bind("path", &DotMinecraft::dotMinecraftDirectory);
    manager.bind("launchMode", &DotMinecraft::launchMode);
}
