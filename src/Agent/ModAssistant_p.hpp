#pragma once

#include "../ModUpdate/SourceModReview_p.hpp"
#include "InstanceTools_p.hpp"
#include <QCoreApplication>
#include <QJsonArray>

namespace zml::agent::detail::mods {
using Target = ModUpdate::Target;
using Preview = std::expected<ToolReview, QJsonObject>;
using Planner = decltype(&ModUpdate::reviewSourceMods);
using CheckJars = void (*)(const VersionSpec &, const QMap<QString, QString> &,
                           QStringList &, QStringList &,
                           const ModUpdate::Cancellation &);
QStringList availableSources();

// 仅由实例工厂绑定。来源和下载服务不接受模型传入的凭证、地址或文件路径。
QList<ToolSpec> attach(InstanceTarget &instance, Target target,
                       const ModServices &services, Planner plan,
                       CheckJars check);
bool indexMatches(const Target &target,
                  const QList<InstalledModRecord> &records);
bool singleLine(const QString &value);
bool validId(const QString &source, const QString &value);
bool validVersion(const QString &value);
QString channelName(ModRelease::Channel channel);
QString relationName(ModDependency::Kind kind);
QJsonObject sourceError(ModSourceError::Code code);

struct Page {
  int offset, limit;
  qsizetype total = 0;
  QJsonArray items;
  void add(QJsonObject value) {
    if (total++ >= offset && items.size() < limit)
      items.append(std::move(value));
  }
  QJsonObject finish(QJsonObject result) const {
    result["previewOnly"] = true;
    result["total"] = total;
    result["items"] = items;
    if (offset + items.size() < total)
      result["nextOffset"] = offset + items.size();
    return result;
  }
};

struct Cancel {
  ModUpdate::Cancellation flag = std::make_shared<std::atomic_bool>(false);
  std::stop_callback<std::function<void()>> callback;
  explicit Cancel(std::stop_token token)
      : callback(token, [cancel = flag] { cancel->store(true); }) {}
};

QJsonObject catalog(const Target &target, const QJsonObject &args,
                    std::stop_token token);
ModUpdate::Source sourceFor(const QString &id, std::stop_token token,
                            ModUpdate::Cancellation cancel);
QJsonObject impact(const Target &target, CheckJars check,
                   const QJsonObject &args, std::stop_token token);
QJsonObject updates(const Target &target, Planner plan, const QJsonObject &args,
                    std::stop_token token);
QJsonObject undoPreview(const Target &target, int offset,
                        std::stop_token token);
Preview review(const Target &target, const ModServices &services,
               QPointer<DownloadManager> manager, Planner plan,
               const QJsonObject &args, std::stop_token token);
} // namespace zml::agent::detail::mods
