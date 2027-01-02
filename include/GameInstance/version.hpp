#pragma once

#include <QDir>
#include <QString>
#include <cstddef>
#include <functional>
#include <expected>
#include <memory>
#include "GameInstance/LaunchPlan.hpp"
#include "GameInstance/JavaRequirement.hpp"
#include "GameInstance/VersionInstallPlan.hpp"
class AppContext;
#include <qchar.h>
struct VersionSpec {
  QString minecraftVersion;
  QString forgeVersion;
  QString fabricVersion;
  QString optifineVersion;
  QString liteloaderVersion;
  QString riftVersion;
  QString cleanroomLoaderVersion;
  QString neoforgeVersion;
  bool managed = false; // 托管标志，与目录名无关
  QString quiltVersion;
  QString mmcPatchHash;
  bool operator==(const VersionSpec &) const;
  friend size_t qHash(const VersionSpec &v, size_t seed);
};
enum class VersionErrorCode {
  Io, InvalidJson, InvalidMetadata, InheritanceCycle, MissingParent, NotLoaded,
  MissingFile, ChecksumMismatch, InvalidContext, IncompatibleJava,
  UnknownPlaceholder, NativeExtraction, UnmanagedVersion
};

struct VersionError {
  VersionErrorCode code;
  QString path;
  QString message; // 不包含访问令牌或完整启动命令。
};

struct VersionData;
class Version {
private:
  std::shared_ptr<const VersionData> data;
  [[nodiscard]] std::expected<JvmArgs, VersionError>
  resolveJvmArguments(const JvmArgs &instanceArgs, const LaunchPlatform &platform) const;

public:
  explicit Version(AppContext &context) : appContext(context) {}
  // 非拥有引用；上下文必须比版本及其副本存活更久。
  std::reference_wrapper<AppContext> appContext;
  VersionSpec spec;
  bool enableLibOverride = false; // 仅当前版本，包含继承的依赖。
  bool IsManaged = false; // 托管标志，与 spec.managed 一致；独立实例资格由 canUseForIndependentInstance() 判定。
  QDir directory; // 存储版本位置
  QString config; // 存储config位置 存在directory/zml/version.json

  // 读取 directory/<目录名>.json；递归读取兄弟目录中的父版本。
  // 不修改 ZML 配置文件；失败时保留上一次成功加载的数据。
  [[nodiscard]] std::expected<void, VersionError> loadJson();
  // 常规启动的参数合并结果，尚未展开运行时路径及账号占位符。
  [[nodiscard]] std::expected<QStringList, VersionError>
  mergedJvmArguments(const JvmArgs &instanceArgs, const LaunchPlatform &platform = {}) const;
  // 同步、本地操作：校验依赖和资源，解压 natives，组装完整参数。不访问网络。
  [[nodiscard]] std::expected<LaunchPlan, VersionError>
  prepareLaunch(const LaunchContext &context) const;
  // 与启动准备共用同一套平台规则、坐标路径和 native 分类；启用局部库时检查候选路径。
  [[nodiscard]] std::expected<VersionInstallPlan, VersionError>
  installationPlan(const QDir &minecraftDirectory, const LaunchPlatform &platform = {}) const;
  [[nodiscard]] bool isLoaded() const { return bool(data); }
  [[nodiscard]] QString id() const;
  [[nodiscard]] QString mainClassName() const;
  [[nodiscard]] JvmDenyList jvmDenyList() const;
  [[nodiscard]] QStringList jvmArgsOverride() const; // 当前版本覆盖项，不含实例设置或父版本参数。
  [[nodiscard]] JavaRequirement javaRequirement() const;
  // 覆盖时仅返回最小允许值。兼容性判断使用 javaRequirement().accepts()。
  [[nodiscard]] int requiredJavaMajorVersion() const;
  [[nodiscard]] bool supportsQuickPlayMultiplayer() const;
  [[nodiscard]] bool canUseForIndependentInstance() const;
  // 用于加载器安装的已解析元数据快照；保留规则，不检查或下载文件。
  [[nodiscard]] QJsonObject resolvedJson() const;
};
