#pragma once

#include "AppContext/ConfigManager.hpp"
#include "GameInstance/instance.hpp"
#include "ModLibrary/ModLibrary.hpp"
#include <optional>

class AppContext;
class GameInstaller;
class OfflineLaunchController;

// 逻辑目录关系：child 属于 parent；空 parent 表示根目录。
// 非实例名称视为集合，根目录空集合可用 {"", "集合名"} 声明。
struct InstanceNode {
  QString parent;
  QString child;
  static void configureConfig(ArrayConfigManager<InstanceNode> &manager);
};

class DotMinecraft {
private:
  explicit DotMinecraft(QDir directory, AppContext &context);

public:
  explicit DotMinecraft(AppContext &context) : appContext(context) {}
  // 非拥有引用；上下文必须比游戏目录及其副本存活更久。
  std::reference_wrapper<AppContext> appContext;
  QDir dotMinecraftDirectory;
  QString configPath; // 游戏目录的 zml 配置目录。
  QString launchMode = "process"; // 持久化键见 LaunchModes::choices。
  QString selectedInstance; // 当前选中的真实实例名称，不保存实例指针。
  // 版本绑定实例在 versions/<版本名> 运行，独立实例在 instances/<实例名> 运行。
  // 各实例共享游戏根目录下的 libraries、assets 和 .modlib。
  ModHashIndex modHashIndex;
  [[nodiscard]] ModLibrary modLibrary() const { return ModLibrary(dotMinecraftDirectory, modHashIndex); }
  QList<Instance> instances;
  QList<Version> versions;
  QList<InstanceNode> instanceNodes;
  [[nodiscard]] QString instanceNodesConfigPath() const;
  // 所有节点补齐到隐式根后必须为树：单父、无环、全部可从根访问。
  [[nodiscard]] std::expected<void, QString> validateInstanceNodes() const;
  // 读取失败或非树结构时清空内存关系；缺少配置文件时保留合法的当前列表。
  [[nodiscard]] std::expected<void, QString> readInstanceNodes();
  [[nodiscard]] std::expected<void, QString> writeInstanceNodes();
  // 校验并保存候选关系；保存成功后才替换内存数据。
  [[nodiscard]] std::expected<void, QString> setInstanceNodes(QList<InstanceNode> nodes);
  // 创建逻辑集合，只修改内存；通过 writeInstanceNodes() 保存。
  [[nodiscard]] std::expected<void, QString> createInstanceFolder(const QString &name,
                                                                const QString &parent = {});
  [[nodiscard]] std::expected<void, QString> renameInstanceFolder(const QString &name,
                                                                const QString &newName);
  [[nodiscard]] std::expected<void, QString> removeEmptyInstanceFolder(const QString &name);
  [[nodiscard]] std::expected<void, QString> moveInstanceNode(const QString &name,
                                                            const QString &parent = {});
  [[nodiscard]] QStringList instanceFolderNames() const;
  [[nodiscard]] QString selectedInstanceConfigPath() const;
  [[nodiscard]] std::expected<void, QString> readSelectedInstance();
  // 只允许真实实例；原子保存成功后更新 selectedInstance。
  [[nodiscard]] std::expected<void, QString> selectInstance(const QString &name);
  // 依赖须为匹配的托管版本；版本绑定实例只允许新建，已有独立实例可修改版本要求。
  [[nodiscard]] std::expected<void, QString> storeInstance(const QString &name, const VersionSpec &required,
                                                         bool asVersion, const Version &dependency, bool create,
                                                         const QString &stagedGame = {},
                                                         const QJsonObject &packManifest = {},
                                                         InstanceModLock::Ptr held = {});
  // 未出现在任何父节点下的实例/集合自动位于根目录。返回直接子节点名称。
  [[nodiscard]] QStringList instanceChildren(const QString &parent = {}) const;
  static std::optional<DotMinecraft> open(QDir directory, AppContext &context);
  static DotMinecraft create(QDir directory, AppContext &context);
  static void configureConfig(ArrayConfigManager<DotMinecraft> &manager);
  // 检查磁盘版本，缺失时异步补装原版及实例指定的单个加载器，再按 launchMode 启动。
  // controller/installer 在其所属 Qt 线程调用，AppContext 必须活到操作结束。
  void launchInstance(const Instance &instance, const Profile &profile,
                      OfflineLaunchController &controller, GameInstaller &installer) const;
};
