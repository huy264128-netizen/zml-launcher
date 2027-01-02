#include "AppContext/AppContext.hpp"
#include "Agent/AssistantSettings.hpp"
#include "CloudStorage/StorageManager.hpp"
#include "GameInstance/LaunchMode.hpp"
#include <QCoreApplication>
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

void LauncherSettings::bind(KVConfigManager &manager) {
    manager.bind("initialized", initialized);
    manager.bind("language", language);
    manager.bind("theme", theme);
    manager.bind("frostedGlass", frostedGlass);
    manager.bind("wallpaper", wallpaper);
    manager.bind("wallpaperTransparency", wallpaperTransparency);
    manager.bind("visualEffect", visualEffect);
    manager.bind("defaultDirectory", defaultDirectory);
    manager.bind("defaultAccount", defaultAccount);
    manager.bind("defaultLaunchMode", defaultLaunchMode);
    manager.bind("preferredJava", preferredJava);
    manager.bind("scanJavaOnStartup", scanJavaOnStartup);
    manager.bind("checkLauncherUpdates", checkLauncherUpdates);
    manager.bind("autoInstallJava", autoInstallJava);
    manager.bind("autoUpdateJava", autoUpdateJava);
}

namespace {
bool validLanguage(const QString &language) {
    return language == "system" || language == "zh_CN" || language == "en";
}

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
    auto launcherManager = std::make_unique<KVConfigManager>(launcherConfig);
    settings.bind(*launcherManager);
    configManagers.emplace_back(std::move(launcherManager));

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
            dotMinecraftConfig, minecraftDirs, [this] {
                DotMinecraft root(*this);
                root.launchMode = settings.defaultLaunchMode;
                return root;
            }));

    configManagers.emplace_back(
        std::make_unique<ArrayConfigManager<jvmInfo>>(javaConfig, jvmList));

    // 加载所有已注册的配置；缺失文件由管理器保留列表默认值。
    readConfig();
}
zml::storage::StorageManager &AppContext::storageAccounts() {
    if (!storage) storage = std::make_shared<zml::storage::StorageManager>(launcherProfileDir);
    return *storage;
}

zml::agent::AssistantSettings &AppContext::assistantSettings() {
    if (!assistant) assistant = std::make_shared<zml::agent::AssistantSettings>(launcherProfileDir);
    return *assistant;
}

void AppContext::readConfig(){
    if (storage) storage->reload();
    if (assistant && assistant->state() != zml::agent::AssistantSettings::State::Unloaded)
        assistant->reload();
    for (const auto &manager : configManagers) {
        if (manager.get() == onlineProfilesManager && onlineProfilesManager) {
            (void)startOnlineProfilesLoad();
        } else {
            manager->read();
        }
    }
    requireInit = !settings.initialized;
    if (!validLanguage(settings.language)) settings.language = "system";
    settings.defaultLaunchMode = LaunchModes::migrateKey(settings.defaultLaunchMode);
    if (!LaunchModes::parse(settings.defaultLaunchMode)) settings.defaultLaunchMode = "process";
    if (!QDir::isAbsolutePath(settings.preferredJava)) settings.preferredJava.clear();
    if (!QDir::isAbsolutePath(settings.defaultDirectory)) settings.defaultDirectory.clear();
    minecraftDirs.removeIf([](const DotMinecraft &directory) {
        return !directory.dotMinecraftDirectory.isAbsolute() || !directory.dotMinecraftDirectory.exists();
    });
    for (auto &directory : minecraftDirs) {
        directory.launchMode = LaunchModes::migrateKey(directory.launchMode);
        initializeInstances(directory);
    }
}

QString AppContext::initialGameDirectory() const {
    if (!settings.defaultDirectory.isEmpty() && QDir(settings.defaultDirectory).exists())
        return settings.defaultDirectory;
    if (!minecraftDirs.isEmpty())
        return minecraftDirs.first().dotMinecraftDirectory.absolutePath();
#ifdef Q_OS_WIN
    return QDir(qEnvironmentVariable("APPDATA", QDir::homePath())).filePath(".minecraft");
#else
    return QDir::home().filePath(".minecraft");
#endif
}

namespace {
std::expected<void, QString> validateSettings(const LauncherSettings &candidate) {
    if ((!candidate.defaultDirectory.isEmpty() && (!QDir::isAbsolutePath(candidate.defaultDirectory)
            || !QDir(candidate.defaultDirectory).exists())) ||
        (!candidate.preferredJava.isEmpty() && !QDir::isAbsolutePath(candidate.preferredJava)) ||
        (!candidate.defaultAccount.isEmpty() && (candidate.defaultAccount.size() != 32 ||
            QUuid::fromRfc4122(QByteArray::fromHex(candidate.defaultAccount.toLatin1())).isNull())) ||
        !LaunchModes::parse(candidate.defaultLaunchMode) || !validLanguage(candidate.language))
        return std::unexpected(QCoreApplication::translate("AppContext", "无效的启动器默认设置。"));
    return {};
}
}

std::expected<void, QString> AppContext::saveLauncherSettings(LauncherSettings candidate) {
    if (auto valid = validateSettings(candidate); !valid) return valid;
    candidate.initialized = true;
    return commitLauncherSettings(std::move(candidate));
}

std::expected<void, QString> AppContext::saveJavaSettings(const LauncherSettings &javaFields,
        QList<jvmInfo> runtimes) {
    if (!javaFields.preferredJava.isEmpty() && !QDir::isAbsolutePath(javaFields.preferredJava))
        return std::unexpected(QCoreApplication::translate("AppContext", "无效的首选 Java 路径。"));
    auto candidate = settings;
    candidate.preferredJava = javaFields.preferredJava;
    candidate.scanJavaOnStartup = javaFields.scanJavaOnStartup;
    candidate.autoInstallJava = javaFields.autoInstallJava;
    candidate.autoUpdateJava = javaFields.autoUpdateJava;
    ConfigWriteBatch batch;
    ArrayConfigManager<jvmInfo> manager(javaConfig, runtimes);
    if (auto staged = manager.stage(batch); !staged) return staged;
    // 保留 initialized 与其他分类字段，不代替常规页完成首次引导。
    if (auto saved = commitLauncherSettings(std::move(candidate), &batch); !saved) return saved;
    jvmList = std::move(runtimes);
    return {};
}

std::expected<void, QString> AppContext::saveDefaultAccount(const QString &baseline,
        const QString &desired) {
    if (settings.defaultAccount != baseline)
        return std::unexpected(QCoreApplication::translate("AppContext", "默认账号已在其他位置更改。"));
    if (!desired.isEmpty()) {
        if (desired.size() != 32)
            return std::unexpected(QCoreApplication::translate("AppContext", "无效的默认账号标识。"));
        const auto parsed = QUuid::fromRfc4122(QByteArray::fromHex(desired.toLatin1()));
        if (parsed.isNull() || parsed.toString(QUuid::Id128) != desired)
            return std::unexpected(QCoreApplication::translate("AppContext", "无效的默认账号标识。"));
    }
    auto candidate = settings;
    candidate.defaultAccount = desired;
    return commitLauncherSettings(std::move(candidate));
}

std::expected<void, QString> AppContext::saveCheckLauncherUpdates(bool baseline, bool enabled) {
    if (settings.checkLauncherUpdates != baseline)
        return std::unexpected(QCoreApplication::translate("AppContext", "启动检查偏好已在其他位置更改。"));
    auto candidate = settings;
    candidate.checkLauncherUpdates = enabled;
    return commitLauncherSettings(std::move(candidate));
}

std::expected<void, QString> AppContext::saveWallpaper(const QString &choice, int transparency) {
    auto candidate = settings;
    candidate.wallpaper = choice;
    candidate.wallpaperTransparency = qBound(0, transparency, 100);
    return commitLauncherSettings(std::move(candidate));
}

std::expected<void, QString> AppContext::saveVisualEffect(VisualEffect effect) {
    auto candidate = settings;
    candidate.frostedGlass = effect != VisualEffect::Off;
    candidate.visualEffect = effect == VisualEffect::Off ? "off" :
                             effect == VisualEffect::Liquid ? "liquid" : "frosted";
    return commitLauncherSettings(std::move(candidate));
}

std::expected<void, QString> AppContext::saveLauncherTheme(const QString &baseline,
        const QString &desired) {
    if (settings.theme != baseline || requireInit == settings.initialized)
        return std::unexpected(QCoreApplication::translate("AppContext", "主题设置已更改，请重新打开外观设置中心。"));
    // 与其他独立偏好共用原子写入。不得替常规页完成首次设置。
    auto candidate = settings;
    candidate.theme = desired;
    return commitLauncherSettings(std::move(candidate));
}

std::expected<void, QString> AppContext::commitLauncherSettings(LauncherSettings candidate, ConfigWriteBatch *pending) {
    KVConfigManager manager(launcherConfig);
    candidate.bind(manager);
    if (pending) {
        if (auto staged = manager.stage(*pending); !staged) return staged;
        if (auto saved = pending->commit(); !saved) return saved;
    } else if (auto saved = manager.save(); !saved) return saved;
    settings = std::move(candidate);
    requireInit = !settings.initialized;
    return {};
}

std::expected<void, QString> AppContext::saveLauncherSetup(LauncherSettings candidate,
        QList<jvmInfo> runtimes, const DotMinecraft &directory) {
    if (auto valid = validateSettings(candidate); !valid) return valid;
    if (candidate.defaultDirectory.isEmpty() ||
        QDir(candidate.defaultDirectory).canonicalPath() != directory.dotMinecraftDirectory.canonicalPath())
        return std::unexpected(QCoreApplication::translate("AppContext", "默认目录与选择的游戏目录不一致。"));
    ConfigWriteBatch batch;
    auto directories = stageGameDirectory(directory, batch);
    if (!directories) return std::unexpected(directories.error());
    ArrayConfigManager<jvmInfo> manager(javaConfig, runtimes);
    if (auto staged = manager.stage(batch); !staged) return staged;
    candidate.initialized = true;
    if (auto saved = commitLauncherSettings(std::move(candidate), &batch); !saved) return saved;
    jvmList = std::move(runtimes);
    minecraftDirs = std::move(*directories);
    return {};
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

void AppContext::saveOnlineProfiles(std::function<void(bool, const QString &)> done,
        const QList<MicrosoftOnlineProfile> &persisted) {
    if (!onlineProfilesManager) {
        if (done)
            done(false, QCoreApplication::translate("AppContext", "游戏账号列表尚未就绪，请稍后重试。"));
        return;
    }
    onlineProfilesManager->writeAsync(std::move(done), persisted);
}

bool AppContext::lastOnlineProfilesCommitted() const {
    return onlineProfilesManager && onlineProfilesManager->lastWriteCommitted();
}

bool AppContext::startOnlineProfilesLoad() {
    if (!onlineProfilesManager || onlineProfilesLoading)
        return false;
    onlineProfilesLoading = true;
    onlineProfilesLoaded = false;
    onlineProfilesManager->readAsync([this](bool ok, const QString &error) {
        onlineProfilesLoading = false;
        onlineProfilesLoaded = true;
        onlineProfilesOk = ok;
        onlineProfilesError = error;
        auto waiters = std::move(onlineReadyWaiters);
        onlineReadyWaiters.clear();
        for (const auto &waiter : waiters)
            if (waiter) waiter(ok, error);
    });
    return true;
}

bool AppContext::reloadOnlineProfiles() {
    return startOnlineProfilesLoad();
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

std::expected<QList<DotMinecraft>, QString> AppContext::stageGameDirectory(
        const DotMinecraft &directory, ConfigWriteBatch &batch) {
    const auto path = directory.dotMinecraftDirectory.canonicalPath();
    if (path.isEmpty()) return std::unexpected(QCoreApplication::translate("AppContext", "游戏目录不存在。"));
    auto directories = minecraftDirs;
    directories.removeIf([&](const DotMinecraft &entry) {
        return entry.dotMinecraftDirectory.canonicalPath() == path;
    });
    directories.prepend(directory);
    ArrayConfigManager<DotMinecraft> manager(dotMinecraftConfig, directories,
        [this] { return DotMinecraft(*this); });
    if (auto staged = manager.stage(batch); !staged) return std::unexpected(staged.error());
    return directories;
}

std::expected<void, QString> AppContext::rememberGameDirectory(const DotMinecraft &directory,
        ConfigWriteBatch *pending) {
    ConfigWriteBatch local;
    auto &batch = pending ? *pending : local;
    auto directories = stageGameDirectory(directory, batch);
    if (!directories) return std::unexpected(directories.error());
    if (auto saved = batch.commit(); !saved) return saved;
    minecraftDirs = std::move(*directories);
    return {};
}
