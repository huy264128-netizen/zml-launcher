#include "AppContext/AppContext.hpp"
#include "GameRunner/RunSessionManager.hpp"
#include "InstanceTools_p.hpp"

// 与迁移测试相同，只使用内存里的目录和实例，不初始化账号或扫描真实配置。
AppContext::AppContext() = default;

// 仅替代与模组无关的入口。实例工厂、模组索引、锁、事务和审批均使用正式实现。
std::expected<RunSessionManager::Reservation, QString>
RunSessionManager::reserve(const QDir &, const QDir &) {
  qFatal("Unexpected non-mod file operation");
}

namespace zml::agent::detail {
void attachInventory(InstanceTarget &, const ModLibrary &) {}
void attachInstanceActions(InstanceTarget &, const InstanceServices &) {}
void attachRuntime(InstanceTarget &, const AppContext &, const Instance &,
                   const InstanceServices &) {
  qFatal("Unexpected game service");
}
} // namespace zml::agent::detail
