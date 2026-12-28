#include "Gui/LauncherStyle.hpp"
#include "LauncherIcon_p.hpp"

// Qt 会为输入框和对话框自行请求图标。保留平台是否显示按钮图标的偏好，
// 仅替换启动器使用的图形，文件选择等其余请求仍交给平台样式。
QIcon LauncherStyle::standardIcon(StandardPixmap icon,
                                  const QStyleOption *option,
                                  const QWidget *widget) const {
  switch (icon) {
  case SP_LineEditClearButton:
    return LauncherIcon::make(LauncherIcon::Clear);
  case SP_MessageBoxInformation:
    return LauncherIcon::make(LauncherIcon::Information);
  case SP_MessageBoxQuestion:
    return LauncherIcon::make(LauncherIcon::Question);
  case SP_MessageBoxWarning:
    return LauncherIcon::make(LauncherIcon::Warning);
  case SP_MessageBoxCritical:
    return LauncherIcon::make(LauncherIcon::Critical);
  case SP_DialogOkButton:
  case SP_DialogYesButton:
  case SP_DialogApplyButton:
    return LauncherIcon::make(LauncherIcon::Confirm);
  case SP_DialogCancelButton:
  case SP_DialogNoButton:
  case SP_DialogCloseButton:
    return LauncherIcon::make(LauncherIcon::Clear);
  case SP_DialogSaveButton:
    return LauncherIcon::make(LauncherIcon::Save);
  case SP_DialogDiscardButton:
    return LauncherIcon::make(LauncherIcon::Discard);
  case SP_DialogResetButton:
  case SP_DialogRetryButton:
    return LauncherIcon::make(LauncherIcon::Refresh);
  default:
    return QProxyStyle::standardIcon(icon, option, widget);
  }
}
