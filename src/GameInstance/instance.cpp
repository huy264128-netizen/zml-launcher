#include "GameInstance/instance.hpp"
#include "AppContext/ConfigManager.hpp"
#include "JvmArgManager/JvmArgParser.hpp"
#include "Account/Profile.hpp"
#include <QCoreApplication>
#include <QFileInfo>
#include <stdexcept>

QString Instance::name() const {
  if (versionAsInstance) return versionDirectory.dirName();
  if (instanceDirectory.path() != ".") return instanceDirectory.dirName();
  return directory.path() == "." ? QString{} : directory.dirName();
}

void Instance::readConfig() {
  KVConfigManager manager(config);
  manager.bind("selectedJvm", selectedJvm, QString{});
  manager.bind("useGraalVM", useGraalVM, false);
  manager.bind("useSandbox", useSandbox, false);
  manager.bind("usePrimeRun", usePrimeRun, false);
  manager.bind("selectedOfflineAccount", selectedOfflineAccount, QString{});
  manager.bind("selectedOnlineAccount", selectedOnlineAccount, QString{});
  manager.bind("selectedAccountType", selectedAccountType, QString{});
  manager.bind("minecraftVersion", requiredVersion.minecraftVersion, QString{});
  manager.bind("forgeVersion", requiredVersion.forgeVersion, QString{});
  manager.bind("neoforgeVersion", requiredVersion.neoforgeVersion, QString{});
  manager.bind("fabricVersion", requiredVersion.fabricVersion, QString{});
  manager.bind("quiltVersion", requiredVersion.quiltVersion, QString{});
  manager.bind("optifineVersion", requiredVersion.optifineVersion, QString{});
  manager.bind("liteloaderVersion", requiredVersion.liteloaderVersion, QString{});
  manager.bind("riftVersion", requiredVersion.riftVersion, QString{});
  manager.bind("cleanroomLoaderVersion", requiredVersion.cleanroomLoaderVersion, QString{});
  manager.bind("mmcPatchHash", requiredVersion.mmcPatchHash, QString{});
  manager.initialize();

  QString timestamp;
  KVConfigManager usage(QFileInfo(config).dir().filePath("usage.json"));
  usage.bind("lastOpenedMs", timestamp);
  usage.read();
  const auto value = timestamp.toLongLong();
  lastOpenedMs = value > 0 ? value : 0;
}

void Instance::recordOpened(qint64 timestampMs) {
  if (timestampMs <= 0 || config.isEmpty()) return;
  lastOpenedMs = timestampMs;
  // 启动快照可能比当前设置旧，单独写入时间以免覆盖用户的修改。
  auto timestamp = QString::number(timestampMs);
  KVConfigManager usage(QFileInfo(config).dir().filePath("usage.json"));
  usage.bind("lastOpenedMs", timestamp);
  if (auto saved = usage.save(); !saved)
    qWarning() << "Failed to save instance usage" << saved.error();
}

void Instance::writeConfig() {
  if (auto saved = saveConfig(); !saved)
    qWarning() << "Failed to save instance config" << config << saved.error();
}

std::expected<void, QString> Instance::saveConfig(ConfigWriteBatch *batch) {
  KVConfigManager manager(config);
  manager.bind("selectedJvm", selectedJvm);
  manager.bind("useGraalVM", useGraalVM);
  manager.bind("useSandbox", useSandbox);
  manager.bind("usePrimeRun", usePrimeRun);
  manager.bind("selectedOfflineAccount", selectedOfflineAccount);
  manager.bind("selectedOnlineAccount", selectedOnlineAccount);
  manager.bind("selectedAccountType", selectedAccountType);
  manager.bind("minecraftVersion", requiredVersion.minecraftVersion);
  manager.bind("forgeVersion", requiredVersion.forgeVersion);
  manager.bind("neoforgeVersion", requiredVersion.neoforgeVersion);
  manager.bind("fabricVersion", requiredVersion.fabricVersion);
  manager.bind("quiltVersion", requiredVersion.quiltVersion);
  manager.bind("optifineVersion", requiredVersion.optifineVersion);
  manager.bind("liteloaderVersion", requiredVersion.liteloaderVersion);
  manager.bind("riftVersion", requiredVersion.riftVersion);
  manager.bind("cleanroomLoaderVersion", requiredVersion.cleanroomLoaderVersion);
  manager.bind("mmcPatchHash", requiredVersion.mmcPatchHash);
  return batch ? manager.stage(*batch) : manager.save();
}

QString Instance::jvmArgsConfigPath() const {
  if (!config.isEmpty())
    return QFileInfo(config).dir().filePath("jvmArgs.json");
  return directory.filePath("zml/jvmArgs.json");
}

void Instance::readJvmArgsConfig() {
  // 局部管理器仅在本次读写期间绑定，实例被 QList 移动或复制不会遗留引用。
  ArrayConfigManager<JvmArgConfig> manager(jvmArgsConfigPath(), jvmArguments);
  manager.read();
}

void Instance::writeJvmArgsConfig() {
  if (auto saved = saveJvmArguments(jvmArguments); !saved)
    qWarning() << "Failed to save JVM arguments" << jvmArgsConfigPath() << saved.error();
}

std::expected<void, QString> Instance::saveJvmArguments(QList<JvmArgConfig> candidate) {
  if (!QDir().mkpath(QFileInfo(jvmArgsConfigPath()).absolutePath())) {
    return std::unexpected(QCoreApplication::translate("GameInstance", "无法创建实例配置目录。"));
  }
  ArrayConfigManager<JvmArgConfig> manager(jvmArgsConfigPath(), candidate);
  std::expected<void, QString> result;
  manager.writeAsync([&](bool ok, const QString &error) {
    if (!ok) result = std::unexpected(error);
  });
  if (result) jvmArguments = std::move(candidate);
  return result;
}

JvmArgs Instance::getJvmArgs() const {
  QStringList arguments;
  for (const auto &entry : jvmArguments)
    arguments.append(entry.arguments);
  auto result = parseJvmArgs(arguments);
  for (const auto &entry : jvmArguments)
    if (!entry.blocked.isEmpty()) result.blockInherited(entry.blocked);
  return result;
}

QString Instance::modsConfigPath() const {
  if (!config.isEmpty())
    return QFileInfo(config).dir().filePath("mods.json");
  return directory.filePath("zml/mods.json");
}

void Instance::initializeMods() {
  if (directory.path().isEmpty() || directory.path() == ".")
    return;
  mods.initialize(directory, modsConfigPath());
}

void Instance::refreshMods() {
  if (mods.isInitialized())
    mods.rebuild();
  else
    initializeMods();
}

QList<InstalledModRecord> Instance::installedMods() const {
  return mods.records();
}

QSet<QString> Instance::installedModIds() const {
  return mods.modIds();
}

void Instance::recordInstalledMod(InstalledModRecord record) const {
  if (auto saved = mods.upsert(std::move(record)); !saved)
    qWarning() << saved.error();
}

std::expected<void, VersionError> Instance::associateVersion(const QDir &source) {
  versionDirectory = QDir(source.absolutePath());
  Version version(appContext.get());
  version.directory = versionDirectory;
  auto loaded = version.loadJson();
  if (!loaded) {
    usingVersion.reset();
    versionError = loaded.error();
    return std::unexpected(*versionError);
  }
  if (!versionAsInstance && !version.canUseForIndependentInstance()) {
    usingVersion.reset();
    versionError = VersionError{VersionErrorCode::UnmanagedVersion, versionDirectory.path(),
        QCoreApplication::translate("GameInstance", "独立实例需要匹配的托管版本。请在「基本设置」中核对版本和加载器。")};
    return std::unexpected(*versionError);
  }
  requiredVersion = version.spec;
  usingVersion = std::make_shared<const Version>(std::move(version));
  versionError.reset();
  return {};
}

std::expected<LaunchPlan, VersionError> Instance::generateBootArg(const LaunchAccount &account, LaunchTarget target) const {
  if (!account.isVerified())
    return std::unexpected(VersionError{VersionErrorCode::InvalidContext, {},
        QCoreApplication::translate("GameInstance", "账号尚未验证或登录已过期，请重新登录。")});
  if (versionError)
    return std::unexpected(*versionError);
  if (!usingVersion)
    return std::unexpected(VersionError{VersionErrorCode::NotLoaded, versionDirectory.path(),
        QCoreApplication::translate("GameInstance", "此实例尚未关联游戏版本，请在「基本设置」中选择版本。")});
  if (!versionAsInstance && !usingVersion->canUseForIndependentInstance())
    return std::unexpected(VersionError{VersionErrorCode::UnmanagedVersion, usingVersion->directory.path(),
        QCoreApplication::translate("GameInstance", "独立实例只能使用托管版本启动，请在「基本设置」中重新选择版本。")});
  LaunchContext input;
  input.minecraftDirectory = minecraftDirectory;
  input.gameDirectory = directory;
  input.javaHome = selectedJvm;
  input.target = target;
  input.account = account;
  if (!quickPlayMultiplayer.isEmpty()) {
    if (!usingVersion->supportsQuickPlayMultiplayer())
      return std::unexpected(VersionError{VersionErrorCode::InvalidContext, {},
          QCoreApplication::translate("GameInstance", "此版本不支持快速加入服务器。请复制地址，在游戏内手动加入。")});
    input.platform.features.insert("is_quick_play_multiplayer", true);
    input.extraPlaceholders.insert("quickPlayMultiplayer", quickPlayMultiplayer);
  }
  try {
    input.instanceJvmArguments = getJvmArgs();
  } catch (const std::invalid_argument &) {
    return std::unexpected(VersionError{VersionErrorCode::InvalidContext, jvmArgsConfigPath(),
        QCoreApplication::translate("GameInstance", "实例的 JVM 参数缺少对应的值，请检查「启动设置」。")});
  }
  // 只使用不可变版本和输入值；可在后台对实例快照调用，不访问 AppContext。
  return usingVersion->prepareLaunch(input);
}

std::expected<LaunchPlan, VersionError> Instance::generateBootArg(const Profile &profile) const {
  const auto account = profile.launchAccount();
  if (!account)
    return std::unexpected(VersionError{VersionErrorCode::InvalidContext, {}, account.error()});
  return generateBootArg(*account);
}
