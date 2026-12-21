#include "AppContext/AppContext.hpp"
#include <QStandardPaths>
#include <algorithm>
#include <qdir.h>
#include <qjsonarray.h>
#include <qjsonobject.h>
#include <qstandardpaths.h>
#include <QSysInfo>
#include <qsysinfo.h>

void jvmInfo::configureConfig(ArrayConfigManager<jvmInfo> &manager) {
    manager.bind("path", &jvmInfo::path);
    manager.bind("version", &jvmInfo::version);
    manager.bind("name", &jvmInfo::name);
}

namespace {
QDir defaultConfigDirectory() {
    const QDir current(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation));
    // 沿用已有配置，避免改名后用户丢失账号和游戏目录列表。
    const QDir legacy(QDir::cleanPath(current.filePath("../ZMinecraftLauncher")));
    if (current.dirName() == "ZML Launcher" && !current.exists() && legacy.exists())
        return legacy;
    return current;
}
}

AppContext::AppContext() : AppContext(defaultConfigDirectory()) {}

AppContext::AppContext(const QDir &configDirectory){
    // 使用 Qt 的应用配置目录，集中确定各配置文件的位置。
    launcherProfileDir=QDir(configDirectory.absolutePath());
    launcherProfileDir.mkpath(".");
    launcherConfig=launcherProfileDir.filePath("launcher.json");
    javaConfig=launcherProfileDir.filePath("java.json");
    dotMinecraftConfig=launcherProfileDir.filePath("dotMinecraft.json");
    osName=QSysInfo::prettyProductName();
    osType=QSysInfo::kernelType();
    osVersion=QSysInfo::kernelVersion();
    cpuArch=QSysInfo::currentCpuArchitecture();
    requireInit = !QFile::exists(launcherConfig);

    const QString onlineFile = launcherProfileDir.filePath("onlineProfiles.json");
    auto onlineManager = std::make_unique<ArrayConfigManager<MicrosoftOnlineProfile>>(
        onlineFile, OnlineProfiles);
    onlineProfilesManager = onlineManager.get();
    configManagers.emplace_back(std::move(onlineManager));

    const QString offlineFile = launcherProfileDir.filePath("offlineProfiles.json");
    auto offlineManager = std::make_unique<ArrayConfigManager<OfflineProfile>>(
        offlineFile, OfflineProfiles);
    configManagers.emplace_back(std::move(offlineManager));

    configManagers.emplace_back(
        std::make_unique<ArrayConfigManager<DotMinecraft>>(
            dotMinecraftConfig, minecraftDirs, [this] { return DotMinecraft(*this); }));

    configManagers.emplace_back(
        std::make_unique<ArrayConfigManager<jvmInfo>>(javaConfig, jvmList));

    // 加载所有已注册的配置；缺失文件由管理器保留列表默认值。
    readConfig();
}
void AppContext::readConfig(){
    onlineProfilesLoaded = false;
    for (const auto &manager : configManagers) {
        if (manager.get() == onlineProfilesManager && onlineProfilesManager) {
            onlineProfilesManager->readAsync([this](bool ok, const QString &error) {
                onlineProfilesLoaded = true;
                onlineProfilesOk = ok;
                onlineProfilesError = error;
                auto waiters = std::move(onlineReadyWaiters);
                onlineReadyWaiters.clear();
                for (const auto &waiter : waiters)
                    if (waiter) waiter(ok, error);
            });
        } else {
            manager->read();
        }
    }
    minecraftDirs.removeIf([](const DotMinecraft &directory) {
        return !directory.dotMinecraftDirectory.exists();
    });
    for (auto &directory : minecraftDirs)
        initializeInstances(directory);
}
void AppContext::writeConfig(){
    for (const auto &manager : configManagers)
        manager->write();
    for (auto &directory : minecraftDirs) {
        if (const auto saved = directory.writeInstanceNodes(); !saved)
            qWarning() << "Failed to save instance nodes:" << saved.error();
        for (auto &instance : directory.instances) {
            instance.writeConfig();
            instance.writeJvmArgsConfig();
        }
    }
}

void AppContext::initializeInstances(DotMinecraft &directory) {
    directory.instances.clear();
    directory.versions.clear();
    directory.dotMinecraftDirectory = QDir(directory.dotMinecraftDirectory.absolutePath());
    directory.configPath = directory.dotMinecraftDirectory.filePath("zml");
    if (!directory.dotMinecraftDirectory.exists()) {
        directory.modHashIndex = {};
        return;
    }

    const QDir versions(directory.dotMinecraftDirectory.filePath("versions"));
    const auto entries = versions.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QString &name : entries) {
        const QDir versionDirectory(versions.absoluteFilePath(name));
        if (!QFileInfo(versionDirectory.filePath(name + ".json")).isFile())
            continue;
        Instance instance(*this);
        instance.versionAsInstance = true;
        instance.minecraftDirectory = directory.dotMinecraftDirectory;
        instance.versionDirectory = versionDirectory;
        instance.config = versionDirectory.filePath("zml/config.json");
        instance.readConfig();
        instance.directory = versionDirectory;
        instance.readJvmArgsConfig();
        const auto associated = instance.associateVersion(versionDirectory);
        if (associated) {
            directory.versions.append(*instance.usingVersion);
            if (instance.usingVersion->IsManaged) continue;
        }
        instance.initializeMods();
        directory.instances.append(std::move(instance));
    }
    const QDir independent(directory.dotMinecraftDirectory.filePath("instances"));
    for (const auto &name : independent.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
        if (std::any_of(directory.instances.cbegin(), directory.instances.cend(), [&](const Instance &entry) { return entry.name() == name; })) continue;
        const QDir storage(independent.filePath(name));
        if (!QFileInfo::exists(storage.filePath("zml/config.json")) || QFileInfo(storage.path()).isSymLink() || QFileInfo(storage.path()).isJunction()) continue;
        Instance instance(*this);
        instance.instanceDirectory = storage;
        instance.directory = storage;
        instance.minecraftDirectory = directory.dotMinecraftDirectory;
        instance.config = storage.filePath("zml/config.json");
        instance.readConfig();
        instance.readJvmArgsConfig();
        const auto required = instance.requiredVersion;
        for (const auto &version : std::as_const(directory.versions)) {
            auto actual = version.spec;
            auto expected = required;
            actual.managed = expected.managed = false;
            if (version.canUseForIndependentInstance() && actual == expected) {
                const auto associated = instance.associateVersion(version.directory);
                Q_UNUSED(associated);
                break;
            }
        }
        instance.requiredVersion = required;
        instance.initializeMods();
        directory.instances.append(std::move(instance));
    }
    QStringList instanceDirectories;
    for (const auto &instance : std::as_const(directory.instances))
        instanceDirectories.append(instance.directory.absolutePath());
    directory.modHashIndex.initialize(directory.dotMinecraftDirectory, instanceDirectories);
    if (const auto loaded = directory.readInstanceNodes(); !loaded)
        qWarning() << "Failed to load instance nodes:" << loaded.error();
    if (const auto loaded = directory.readSelectedInstance(); !loaded)
        qWarning() << "Failed to load selected instance:" << loaded.error();
}

std::expected<void, QString> AppContext::saveOfflineProfiles() {
    ArrayConfigManager<OfflineProfile> manager(
        launcherProfileDir.filePath("offlineProfiles.json"), OfflineProfiles);
    std::expected<void, QString> result;
    // 此类型没有 Keychain 字段，完成回调会在当前调用内执行。
    manager.writeAsync([&result](bool ok, const QString &error) {
        if (!ok)
            result = std::unexpected(error);
    });
    return result;
}

void AppContext::saveOnlineProfiles(std::function<void(bool, const QString &)> done) {
    if (!onlineProfilesManager) {
        if (done)
            done(false, QStringLiteral("Online profile manager is not initialized."));
        return;
    }
    onlineProfilesManager->writeAsync(std::move(done));
}

void AppContext::whenOnlineProfilesReady(std::function<void(bool, const QString &)> done) {
    if (!done)
        return;
    if (onlineProfilesLoaded) {
        done(onlineProfilesOk, onlineProfilesError);
        return;
    }
    onlineReadyWaiters.append(std::move(done));
}

std::expected<void, QString> AppContext::saveGameDirectories() {
    ArrayConfigManager<DotMinecraft> manager(launcherProfileDir.filePath("dotMinecraft.json"),
        minecraftDirs, [this] { return DotMinecraft(*this); });
    std::expected<void, QString> result;
    manager.writeAsync([&result](bool ok, const QString &error) {
        if (!ok)
            result = std::unexpected(error);
    });
    return result;
}
