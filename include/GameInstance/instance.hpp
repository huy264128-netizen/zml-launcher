#pragma once
#include <GameInstance/version.hpp>
#include "JvmArgManager/JvmArgConfig.hpp"
#include "JvmArgManager/JvmArgs.hpp"
#include "ModLibrary/InstanceMods.hpp"
#include <QDir>
#include <functional>
#include <optional>
class AppContext;
class ConfigWriteBatch;
class Profile;
#include <qchar.h>
#include <qcontainerfwd.h>
class Instance{
    public:
    explicit Instance(AppContext &context) : appContext(context) {}
    // 非拥有引用；上下文必须比实例及其副本存活更久。
    std::reference_wrapper<AppContext> appContext;
    QString selectedJvm; // 手动指定的 Java 路径，空字符串表示自动匹配。
    bool useGraalVM = false; // 为当前实例启用 Native Image。
    bool useSandbox = false;
    bool usePrimeRun = false; // 仅 Linux 游戏宿主使用。
    QString quickPlayMultiplayer; // 仅本次启动快照使用，不写入实例配置。
    qint64 lastOpenedMs = 0; // 游戏进程启动的 Unix 毫秒时间，0 表示没有记录。
    void recordOpened(qint64 timestampMs);
    void readConfig();
    void writeConfig();
    [[nodiscard]] std::expected<void, QString> saveConfig(ConfigWriteBatch *batch = nullptr);
    QDir directory; // 实例自己的 gameDir；不使用共享 .minecraft 根目录运行游戏。
    QDir instanceDirectory; // 独立实例的存储位置；不随关联版本变化。
    QDir minecraftDirectory; // 共享 libraries/assets 所在目录。
    QDir versionDirectory; // 版本元数据/依赖所在目录，独立实例的运行目录与之分开。
    bool versionAsInstance = false; // 扫描 versions 时设为 true；独立实例只能引用托管版本。
    QString selectedOfflineAccount; // 持久化离线账号 UUID，不保存令牌。
    QString selectedOnlineAccount; // 持久化微软在线账号 UUID，不保存令牌。
    QString selectedAccountType; // 启动时仅使用 online，保留旧配置的读取兼容性。
    VersionSpec requiredVersion; // 版本绑定实例直接使用绑定版本的元数据。
    [[nodiscard]] QString name() const;
    std::shared_ptr<const Version> usingVersion; // 不引用 QList 内元素，复制/刷新实例不会悬空。
    std::optional<VersionError> versionError;
    QString config;//存储Config文件的位置,每个游戏实例存一份自己的实例
    //一般情况下 存在directory/zml/instance.json
    QList<JvmArgConfig> jvmArguments; // ArrayConfigManager 管理的原始参数列表。
    InstanceModIndex mods; // 运行时持有的实例模组索引（共享状态，持久化到 zml/mods.json）。
    void readJvmArgsConfig();
    void writeJvmArgsConfig();
    [[nodiscard]] std::expected<void, QString> saveJvmArguments(QList<JvmArgConfig> candidate);
    [[nodiscard]] QString jvmArgsConfigPath() const;
    [[nodiscard]] JvmArgs getJvmArgs() const;
    [[nodiscard]] QString modsConfigPath() const;
    void initializeMods();
    void refreshMods();
    [[nodiscard]] QList<InstalledModRecord> installedMods() const;
    [[nodiscard]] QSet<QString> installedModIds() const;
    void recordInstalledMod(InstalledModRecord record) const;
    // 解析并关联本地版本；失败清除旧关联，避免使用过期缓存启动。
    [[nodiscard]] std::expected<void, VersionError> associateVersion(const QDir &versionDirectory);
    [[nodiscard]] std::expected<LaunchPlan, VersionError> generateBootArg(const LaunchAccount &account,
        LaunchTarget target = LaunchTarget::Jvm) const;
    [[nodiscard]] std::expected<LaunchPlan, VersionError> generateBootArg(const Profile &profile) const;
};
