#pragma once

#include <QByteArray>
#include <QFuture>
#include <QHash>
#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <QPointer>
#include "Download/DownloadTask.hpp"
#include <bitset>
#include <expected>

class DownloadManager;
class DotMinecraft;
class Version;

struct VanillaVersion {
  QString id;
  QString type;
  QUrl url;
  QString sha1;
  QString releaseTime;
};

// 原版、JSON 修复及 Forge/NeoForge/Fabric 客户端安装；其余加载器 install* 仍为预留接口。
// downloadManager 必须比 GameInstaller 存活更久；两者应在同一 Qt 线程使用。
class GameInstaller : public QObject {
  Q_OBJECT

  DownloadManager &downloadManager;
  QHash<QString, QObject *> pendingRequests;
  QPointer<QObject> activeInstallation;
  friend class GameInstallOperation;

  using ManifestResult = std::expected<QList<QByteArray>, QString>;
  // 异步返回完整清单文件；每个 fetch*Manifest 自行解析并更新缓存。
  QFuture<ManifestResult> fetchManifest(const QString &source, const QList<QUrl> &urls);

public:
  // 加载器处理器所用 Java 安装目录/可执行文件；空时使用 AppContext 已扫描的兼容 Java 或 PATH。
  QString javaHome;
  // 编号同时用于 ready(int) 的参数和 completedManifests 的位索引。
  enum ManifestType {
    Vanilla = 0, Forge = 1, NeoForge = 2, Fabric = 3,
    OptiFine = 4, LiteLoader = 5, Rift = 6, CleanroomLoader = 7,
    ManifestCount = 8
  };
  Q_ENUM(ManifestType)

  // 初始全为 0；开始刷新时清零对应位，缓存更新成功后置 1，再发出 ready。
  // 失败时保持 0，但仍保留旧缓存；all() 表示八种清单最近一次获取均成功。
  std::bitset<ManifestCount> completedManifests;

  // 清单与 GameInstaller 在同一线程访问；直接修改成员不会自动发出信号。
  QList<VanillaVersion> release, snapshot, old_beta, old_alpha;
  // 键为 Minecraft 版本号，值为兼容的加载器版本号列表。
  // 成功获取清单后，缺少某个键表示该清单不包含此 Minecraft 版本。
  // 是否获取成功应通过 completedManifests 或信号判断，不能仅检查容器是否为空。
  // QHash 不保证键的遍历顺序。
  QHash<QString, QStringList> forge, neoforge, fabric, liteloader, optifine,
      rift, cleanroomLoader;
  // 构造时启动全部清单获取，不等待结果；通过 ready/manifestFetchFailed 接收结果。
  explicit GameInstaller(DownloadManager &downloadManager,
                         QObject *parent = nullptr, bool fetchAllManifests = true);
  [[nodiscard]] bool isInstalling() const { return !activeInstallation.isNull(); }

  void fetchVanillaManifest();

  // 异步获取每种加载器的完整清单，按 Minecraft 版本分组后整体替换对应 QHash，
  // 再发出 ready(ManifestType)；失败时保留旧缓存，发出 manifestFetchFailed 信号。
  // 清单统一通过 DownloadManager 获取，不回退到 Qt Network。
  // 同一加载器的在途下载请求会合并；查询 QHash 不触发网络请求。
  // Rift 仅查询原项目的 1.13 构建；CleanroomLoader 仅支持 1.12.2。
  // NeoForge 的一次获取合并官方 neoforge/forge 两份完整 Maven XML。
  void fetchForgeManifest();
  void fetchNeoForgeManifest();
  void fetchFabricManifest();
  void fetchOptiFineManifest();
  void fetchLiteLoaderManifest();
  void fetchRiftManifest();
  void fetchCleanroomLoaderManifest();

  // 所有安装接口显式接收 managed 并同步保存；供独立实例引用时还需 [Managed] 名称前缀。
  // vanillaVersion 指定来源版本，versionName 指定 versions 下的目标名称。
  // 异步安装版本及其依赖；同一安装器同时仅接受一个安装。
  // 校验通过后才发布版本 JSON；失败保留已验证的缓存文件以供重试。
  void installVanilla(DotMinecraft &minecraft,
                      const VanillaVersion &vanillaVersion,
                      const QString &versionName, bool managed);

  // 根据本地 JSON（含已有父版本）修复客户端、libraries、assets/native JAR 和日志配置。
  // minecraft 提供共享资源根目录，version 提供目标版本目录。
  // version 必须保持有效且不被移动到安装完成；成功时更新其 managed 状态。
  void installJson(DotMinecraft &minecraft, Version &version, bool managed);

  // 向已有的干净原版目标安装 Forge/NeoForge/Fabric 客户端。
  // Forge/NeoForge 通过官方 installer 校验并在后台执行客户端处理器；Fabric 从官方 Meta API 拉取 profile JSON 并下载依赖。
  // version 必须保持有效且不被移动到完成/失败；javaHome 用于处理器，不创建内嵌 JVM。
  void installForge(DotMinecraft &minecraft, Version &version,
                    const QString &loaderVersion, bool managed);
  void installNeoForge(DotMinecraft &minecraft, Version &version,
                       const QString &loaderVersion, bool managed);
  void installFabric(DotMinecraft &minecraft, Version &version,
                     const QString &loaderVersion, bool managed);
  // 以下加载器的安装接口尚未实现。
  void installOptiFine(DotMinecraft &minecraft, Version &version,
                       const QString &loaderVersion, bool managed);
  void installLiteLoader(DotMinecraft &minecraft, Version &version,
                         const QString &loaderVersion, bool managed);
  void installRift(DotMinecraft &minecraft, Version &version,
                   const QString &loaderVersion, bool managed);
  void installCleanroomLoader(DotMinecraft &minecraft, Version &version,
                              const QString &loaderVersion, bool managed);

signals:
  void installationStarted(const QString &versionName);
  // 包括本次下载和校验后复用的文件；资源索引解析后 total 会增加。
  void installationProgress(const QString &versionName, qint64 completedFiles, qint64 totalFiles);
  void installationTaskAdded(const QString &versionName, DownloadTaskPtr task);
  void installationFinished(const QString &versionName);
  void installationFailed(const QString &versionName, const QString &error);
  // type 为 ManifestType 编号；缓存与对应完成位均已更新。
  void ready(int type);

  // manifest 为 vanilla/forge/neoforge/fabric/optifine/liteloader/rift/
  // cleanroomLoader；失败时保留该清单的全部旧缓存。
  void manifestFetchFailed(const QString &manifest, const QString &error);
};
