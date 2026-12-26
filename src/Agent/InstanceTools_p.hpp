#pragma once
#include "Agent/InstanceTools.hpp"

class ModLibrary;
class Instance;

namespace zml::agent::detail {
// 只允许实例目录及调用点预先限定的相对路径。任何路径段均不跟随链接。
struct Folder {
  QString path;
  std::optional<FileIdentity> id;
  InstanceTarget::ReserveFiles reserveFiles;
  explicit Folder(const InstanceTarget &target);
  [[nodiscard]] bool valid() const;
  [[nodiscard]] bool allows(const QString &relative,
                            bool directory = false) const;
};
bool sensitive(const QString &value);
QString publicLabel(const QString &value, qsizetype limit = 96);
QJsonObject error(const QString &message);
QString digest(const QByteArray &bytes);
ToolField offsetField();
void addFileTools(QList<ToolSpec> &tools, const Folder &folder,
                  const std::shared_ptr<FileEdits> &edits);
void addLogTools(QList<ToolSpec> &tools, const Folder &folder);
void attachInventory(InstanceTarget &target, const ModLibrary &library);
void attachInstanceActions(InstanceTarget &target,
                           const InstanceServices &services);
void attachRuntime(InstanceTarget &target, const AppContext &context,
                   const Instance &instance, const InstanceServices &services);
QString historyRef(bool full, const QString &path);
} // namespace zml::agent::detail
