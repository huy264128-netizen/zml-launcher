#include "GameInstance/dotMinecraft.hpp"
#include "AppContext/AppContext.hpp"
#include <stdexcept>
#include <utility>

DotMinecraft::DotMinecraft(QDir directory, AppContext &context)
    : appContext(context), dotMinecraftDirectory(directory.absolutePath()),
      configPath(dotMinecraftDirectory.filePath("zml")) {}

std::optional<DotMinecraft> DotMinecraft::open(QDir directory, AppContext &context) {
    if (!directory.exists())
        return std::nullopt;
    DotMinecraft result(std::move(directory), context);
    for (const auto &saved : context.minecraftDirs)
        if (saved.dotMinecraftDirectory.absolutePath() == result.dotMinecraftDirectory.absolutePath()) {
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
    DotMinecraft result(std::move(directory), context);
    context.initializeInstances(result);
    return result;
}

void DotMinecraft::configureConfig(ArrayConfigManager<DotMinecraft> &manager) {
    manager.bind("path", &DotMinecraft::dotMinecraftDirectory);
    manager.bind("launchMode", &DotMinecraft::launchMode);
}
