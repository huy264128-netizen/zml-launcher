#pragma once
#include "InstanceTools_p.hpp"
#include "ModLibrary/InstanceResources.hpp"
#include "ModUpdate/UpdatePlan.hpp"

namespace zml::agent::detail::resources {
using Target = ModUpdate::Target;
using Review = std::expected<ToolReview, QJsonObject>;
using Guard = std::function<bool(const InstanceModLock::Ptr &)>;
using Open = std::function<InstanceResources(Guard)>;

// 实例工厂提供唯一写入口。平台、实例、资源库和下载服务均不从工具参数构造。
struct Context {
  Target target;
  Open open;
  QPointer<DownloadManager> downloads;
  std::function<void(DownloadTaskPtr)> taskAdded;
  ModChangeGuards protection;
};

QList<ToolSpec> tools(Target target, const ModServices &services, Open open);
QString worldRef(const Folder &folder, const QString &world);
QString resourceRef(const Folder &folder, const InstalledResource &item);

struct Archive {
  QString ref, path;
  qint64 bytes = 0;
};
struct Selection {
  ModRef ref;
  ModFile file;
  QString title, version;
  ModRelease::Channel channel;
  QJsonObject dependencies;
  QByteArray evidence;
  std::optional<QList<InstalledModRecord>> dependencyIndex;
};

bool current(const Target &target, std::stop_token token);
Folder folderFor(const Target &target);
bool validName(const QString &name);
bool only(const QJsonObject &args, const QStringList &keys);
std::optional<ResourceTarget> resolve(const Target &target,
                                      const QJsonObject &args);
std::optional<Archive> archive(const Target &target, const QString &ref);
bool sourceAvailable(const QString &id, ResourceKind kind);
QJsonObject catalog(const Target &target, const QJsonObject &args,
                    std::stop_token token);
std::expected<Selection, QJsonObject> select(const Target &target,
                                             ResourceKind kind,
                                             const QJsonObject &args,
                                             std::stop_token token);
QJsonObject preview(const Target &target, const QJsonObject &args,
                    std::stop_token token);
Review backup(const Target &target, const QJsonObject &args,
              std::stop_token token);
Review manage(const Context &context, const QJsonObject &args,
              std::stop_token token);
} // namespace zml::agent::detail::resources
