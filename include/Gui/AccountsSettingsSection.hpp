#pragma once

#include "Gui/SettingsPage.hpp"
#include <QUuid>
#include <functional>
#include <memory>

class AppContext;
class SkinService;

// 首页持有认证会话和账号写锁。子页只传请求标识和玩家 UUID。
class AccountsSettingsSection final : public SettingsSection {
  Q_OBJECT
public:
  enum class AuthResult { Saved, Cancelled, Failed, SaveFailed };
  using AuthDone = std::function<void(AuthResult, QUuid)>;
  struct Access {
    bool writable = false;
    bool canRetryLoad = false;
    bool savingProfiles = false;
    QUuid cancellableRequest; // 仅限可由本页取消的那次手动认证
  };
  struct Services {
    QPointer<QObject> owner;
    std::function<Access()> access;
    // 使用 receiver 作为连接上下文，权限、账号和偏好变化时通知。
    std::function<void(QObject *receiver, std::function<void()>)> observe;

    // 空 target 表示登录。返回 false 表示未受理。等待 saveOnlineProfiles
    // 和必要的回滚完成后，才用最终结果和实际玩家 UUID 调用 done。
    std::function<bool(QUuid request, QUuid target, AuthDone done)>
        authenticate;
    // true 表示首页已经作废该请求。不能取消其他页面或游戏的认证。
    std::function<bool(QUuid request)> cancel;
    // 只移除指定账号并保存在线资料，不改启动器偏好或实例。
    std::function<bool(QUuid target, std::function<void(bool)> done)> remove;
    // 可选。重启账号读取后返回 true，完成状态由 whenOnlineProfilesReady 提供。
    std::function<bool()> retryLoad;
    // 同步提交这一个字段，检查基线，保留 initialized，成功后更新 context。
    // 未提供时仅在已完成首次设置后使用 AppContext::saveLauncherSettings。
    std::function<bool(QString baseline, QString desired)> saveDefault;
    std::function<void(QUuid, const QImage &)> skinChanged;
    QPointer<SkinService> skins; // 本页独占请求通道，生命周期由装配方管理
  };

  explicit AccountsSettingsSection(AppContext &context, Services services,
                                   QWidget *parent = nullptr);
  ~AccountsSettingsSection() override;

signals:
  void defaultAccountSaved();

protected:
  void resizeEvent(QResizeEvent *event) override;
  void showEvent(QShowEvent *event) override;

private:
  struct Form;
  std::unique_ptr<Form> form;
};

[[nodiscard]] SettingsPage::Page
makeAccountsSettingsPage(AppContext &context,
                         AccountsSettingsSection::Services services);
