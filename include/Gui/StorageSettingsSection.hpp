#pragma once

#include "File/HardLink.hpp"
#include "Gui/SettingsPage.hpp"
#include "Storage/StorageAudit.hpp"
#include <functional>
#include <memory>
#include <optional>

class AppContext;

class StorageSettingsSection final : public SettingsSection {
  Q_OBJECT
public:
  struct Snapshot {
    // 包含所有已登记根（包括离线根）和安装暂存区。两个服务回调在后台反复调用。
    zml::storage::Request request;
    // 目录来源、服务、授权或策略发生改变时更新，旧租约回调也须拒绝过期请求。
    quint64 revision = 0;
    bool allowReclaim = false;
    // 仅提供明确选中的实例绝对路径，不从默认目录或首个实例推断。
    QString selectedGame;
    bool allowLifecycle = false;
    bool allowAutomation = false;
  };

  struct Target {
    QString root;
    QString game;
    FileIdentity identity;
    bool operator==(const Target &) const = default;
  };

  // 仅请求转到实例入口。接收方重新解析目标、检查权限并负责后续操作及其完成通知。
  using OpenInstance = std::function<bool(const Target &, QWidget *parent)>;
  struct Services {
    // 除 Request 内的回调外都在 GUI 线程调用。snapshot 只读取内存快照。
    std::function<std::optional<Snapshot>()> snapshot;
    // 每次已确认回收结束后刷新相关实例和索引，包括取消及部分失败。
    std::function<void(const QStringList &roots)> afterReclaim;
    OpenInstance openLifecycle;
    OpenInstance openAutomation;
    // 在惰性创建时连接权限、目录等变更通知到 invalidate()。
    std::function<void(StorageSettingsSection &)> observe;
  };

  explicit StorageSettingsSection(const AppContext &context, Services services, QWidget *parent = nullptr);
  ~StorageSettingsSection() override;

public slots:
  void invalidate();

private:
  struct Private;
  std::unique_ptr<Private> d;
};

[[nodiscard]] SettingsPage::Page makeStorageSettingsPage(const AppContext &context,
                                                         StorageSettingsSection::Services services);
