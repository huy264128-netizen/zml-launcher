#pragma once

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
// 已发现的 Java 运行时信息；path 指向对应的安装目录。
struct jvmInfo {
  QDir path;
  QString version; // JDK 版本字符串，例如 21.0.2 或 1.8.0_402。
  QString name;
  static void configureConfig(ArrayConfigManager<jvmInfo> &manager);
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
  bool requireInit=false;
  AppContext();
  explicit AppContext(const QDir &configDirectory);
  // 读写已注册的账号、JDK 和游戏目录列表。
  void writeConfig();
  void readConfig();
  // 同步扫描常见安装目录，合并到 jvmList；不自动写配置、不删除未发现的旧条目。
  void scanJvm();
  // 按所需最低 Java 主版本与当前架构，从 jvmList 中择优匹配兼容运行时。
  [[nodiscard]] std::optional<jvmInfo> findCompatibleJvm(int requiredMajor) const;
  // 仅保存离线账号；不会触发在线账号或 Keychain 写入。
  [[nodiscard]] std::expected<void, QString> saveOfflineProfiles();
  // 异步保存微软在线账号元数据与 Keychain 中的 refreshToken。
  void saveOnlineProfiles(std::function<void(bool, const QString &)> done);
  // 在初始在线账号（含 Keychain）读取完成后回调；若已完成则立即执行。
  void whenOnlineProfilesReady(std::function<void(bool, const QString &)> done);
  [[nodiscard]] std::expected<void, QString> saveGameDirectories();
  // 从 versions 子目录发现实例，加载配置并关联不可变版本快照。
  void initializeInstances(DotMinecraft &directory);

private:
  // 管理器持有各配置列表的引用，因此必须先于这些列表销毁。
  std::vector<std::unique_ptr<ConfigManager>> configManagers;
  ArrayConfigManager<MicrosoftOnlineProfile> *onlineProfilesManager = nullptr;
  bool onlineProfilesLoaded = false;
  bool onlineProfilesOk = true;
  QString onlineProfilesError;
  QList<std::function<void(bool, const QString &)>> onlineReadyWaiters;
};
