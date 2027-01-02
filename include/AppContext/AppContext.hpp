#pragma once
#include "VisualEffect.hpp"

#include "Account/Profile.hpp"
#include "GameInstance/dotMinecraft.hpp"
#include "AppContext/ConfigManager.hpp"
#include <QDir>
#include <QList>
#include <QString>
#include <functional>
#include <memory>
#include <optional>
#include <vector>
#include <qchar.h>
#include <qdir.h>
#include <qdirlisting.h>
#include <qlist.h>
namespace zml::storage { class StorageManager; }
namespace zml::agent { class AssistantSettings; }
// 已发现的 Java 运行时信息；path 指向对应的安装目录。
struct jvmInfo {
  QDir path;
  QString version; // JDK 版本字符串，例如 21.0.2 或 1.8.0_402。
  QString name;
  static void configureConfig(ArrayConfigManager<jvmInfo> &manager);
};

// 只保存默认选择，账号凭据仍由在线账号管理器单独维护。
struct LauncherSettings {
  QString defaultDirectory;
  QString preferredJava;
  QString defaultAccount; // QUuid::Id128
  QString defaultLaunchMode = "process";
  QString language = "system";
  QString theme; // 空值为默认，旧主题用目录名，新包用 package:id 或 builtin:id。
  bool scanJavaOnStartup = true;
  bool checkLauncherUpdates = false; // 只检查稳定版，下载和替换均需用户操作。
  bool autoInstallJava = false;
  bool autoUpdateJava = false;
  bool initialized = false;
  bool frostedGlass = true; // 兼容旧版开关。
  QString wallpaper; // 空值跟随主题，固定背景使用内置键、#RRGGBB 或本地图片绝对路径。
  int wallpaperTransparency = 0;
  QString visualEffect;
  [[nodiscard]] VisualEffect effect() const {
    if (visualEffect == "liquid") return VisualEffect::Liquid;
    if (visualEffect == "off") return VisualEffect::Off;
    if (visualEffect == "frosted") return VisualEffect::Frosted;
    return frostedGlass ? VisualEffect::Frosted : VisualEffect::Off;
  }
  void bind(KVConfigManager &manager);
};
// 保存启动器运行环境、账号列表及其配置管理器。
class AppContext {
public:
  // Qt 提供的当前系统与 CPU 信息。
  QString osName;
  QString osType;
  QString osVersion;
  QString cpuArch;
  QList<jvmInfo> jvmList;
  QList<std::unique_ptr<Profile>> profiles;
  QList<MicrosoftOnlineProfile> OnlineProfiles;
  QList<OfflineProfile> OfflineProfiles;
  QList<DotMinecraft> minecraftDirs;
  // 启动器配置位于 Qt 的 AppConfigLocation；实例配置位于各实例目录。
  QDir launcherProfileDir;
  QString javaConfig;
  QString launcherConfig;
  QString dotMinecraftConfig;
  LauncherSettings settings;
  bool requireInit=false;
  AppContext();
  explicit AppContext(const QDir &configDirectory);
  // 读写已注册的账号、JDK 和游戏目录列表。
  void writeConfig();
  void readConfig();
  // 同步扫描常见安装目录，合并到 jvmList；不自动写配置、不删除未发现的旧条目。
  void scanJvm();
  // 一次提交首次设置或全局设置中的三个普通 JSON 配置，不触碰凭据。
  [[nodiscard]] std::expected<void, QString> saveLauncherSetup(LauncherSettings candidate,
      QList<jvmInfo> runtimes, const DotMinecraft &directory);
  [[nodiscard]] std::expected<void, QString> saveLauncherSettings(LauncherSettings candidate);
  [[nodiscard]] std::expected<void, QString> saveJavaSettings(const LauncherSettings &javaFields,
      QList<jvmInfo> runtimes);
  [[nodiscard]] std::expected<void, QString> saveDefaultAccount(const QString &baseline,
      const QString &desired);
  [[nodiscard]] std::expected<void, QString> saveCheckLauncherUpdates(bool baseline, bool enabled);
  [[nodiscard]] std::expected<void, QString> saveWallpaper(const QString &choice, int transparency);
  [[nodiscard]] std::expected<void, QString> saveVisualEffect(VisualEffect effect);
  [[nodiscard]] std::expected<void, QString> saveLauncherTheme(const QString &baseline,
      const QString &desired);
  [[nodiscard]] QString initialGameDirectory() const;
  // 按所需最低 Java 主版本与当前架构，从 jvmList 中择优匹配兼容运行时。
  [[nodiscard]] std::optional<jvmInfo> findCompatibleJvm(const JavaRequirement &requirement) const;
  // 仅保存离线账号；不会触发在线账号或 Keychain 写入。
  [[nodiscard]] std::expected<void, QString> saveOfflineProfiles();
  // 异步保存微软在线账号元数据与 Keychain 中的 refreshToken。
  // 传入刚读取的快照时，跳过未变化的钥匙串凭据。
  void saveOnlineProfiles(std::function<void(bool, const QString &)> done,
      const QList<MicrosoftOnlineProfile> &persisted = {});
  [[nodiscard]] bool lastOnlineProfilesCommitted() const;
  [[nodiscard]] bool reloadOnlineProfiles();
  // 在初始在线账号（含 Keychain）读取完成后回调；若已完成则立即执行。
  void whenOnlineProfilesReady(std::function<void(bool, const QString &)> done);
  // 首次使用时独立读取存储账号。游戏登录和全局设置保存不触碰云端凭据。
  zml::storage::StorageManager &storageAccounts();
  zml::agent::AssistantSettings &assistantSettings();
  [[nodiscard]] std::expected<void, QString> saveGameDirectories();
  // 保存目录列表。可将当前实例已暂存的设置一同提交。
  [[nodiscard]] std::expected<void, QString> rememberGameDirectory(const DotMinecraft &directory,
      ConfigWriteBatch *pending = nullptr);
  // 从 versions 子目录发现实例，加载配置并关联不可变版本快照。
  void initializeInstances(DotMinecraft &directory);

private:
  [[nodiscard]] std::expected<void, QString> commitLauncherSettings(LauncherSettings candidate,
      ConfigWriteBatch *pending = nullptr);
  [[nodiscard]] std::expected<QList<DotMinecraft>, QString> stageGameDirectory(
      const DotMinecraft &directory, ConfigWriteBatch &batch);
  bool startOnlineProfilesLoad();
  // 管理器持有各配置列表的引用，因此必须先于这些列表销毁。
  std::vector<std::unique_ptr<ConfigManager>> configManagers;
  ArrayConfigManager<MicrosoftOnlineProfile> *onlineProfilesManager = nullptr;
  bool onlineProfilesLoading = false;
  bool onlineProfilesLoaded = false;
  bool onlineProfilesOk = true;
  QString onlineProfilesError;
  QList<std::function<void(bool, const QString &)>> onlineReadyWaiters;
  std::shared_ptr<zml::storage::StorageManager> storage;
  std::shared_ptr<zml::agent::AssistantSettings> assistant;
};
