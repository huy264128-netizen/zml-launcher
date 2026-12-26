#pragma once

#include "Gui/SettingsPage.hpp"
#include <functional>
#include <memory>

class AppContext;

class CloudSettingsSection final : public SettingsSection {
  Q_OBJECT
public:
  // 回调在 GUI 线程执行。未注入的权限默认关闭。watch 可将宿主的权限
  // 变化信号连接到 refreshAccess，接收者必须是传入的子页。
  struct Access {
    std::function<bool()> canManage;
    std::function<bool()> canAuthorize;
    std::function<void(CloudSettingsSection &)> watch;
  };

  [[nodiscard]] static SettingsPage::Page makePage(AppContext &context,
                                                   Access access = {});
  explicit CloudSettingsSection(AppContext &context, Access access,
                                QWidget *parent = nullptr);
  ~CloudSettingsSection() override;

  void refreshAccess();

protected:
  void changeEvent(QEvent *event) override;
  void resizeEvent(QResizeEvent *event) override;

private:
  struct Private;
  std::unique_ptr<Private> ui;
};
