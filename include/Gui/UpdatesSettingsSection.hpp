#pragma once

#include "Gui/SettingsPage.hpp"
#include <QByteArray>
#include <expected>

class AppContext;
class LauncherUpdater;
class QCheckBox;
class QMessageBox;
class QProgressBar;
class QTextEdit;

class UpdatesSettingsSection final : public SettingsSection {
  Q_OBJECT
public:
  struct Bindings {
    // 同步查询首页的真实写权限。未提供时只读。
    std::function<bool()> canModify;
    // 可选的同步事务。再核对基线，只提交启动检查开关并更新 AppContext。
    // 未完成首次引导时，必须由此入口保留 initialized。
    std::function<std::expected<void, QString>(bool baseline, bool enabled)>
        saveStartupCheck;
    // 只读取与当前版本、原始 SHA-256 匹配的已缓存发行说明，无正文返回空串。
    std::function<QString(const QString &version, const QByteArray &sha256)>
        releaseNotes;
    // 懒创建时连接首页权限和外部配置变更到 refresh()，以子页为接收者。
    std::function<void(UpdatesSettingsSection &)> observe;
  };

  UpdatesSettingsSection(AppContext &context, LauncherUpdater *updater,
                         Bindings bindings, QWidget *parent = nullptr);

public slots:
  void refresh();

private:
  bool permitted() const;
  bool canSavePreference() const;
  void submit(const std::function<void()> &action);
  void savePreference();
  void confirmInstall();
  void showRelease();

  AppContext &context;
  QPointer<LauncherUpdater> updater;
  Bindings bindings;
  bool baseline = false;
  bool draft = false;
  bool submitting = false;
  bool startedHere = false;
  bool saveFailed = false;
  bool confirmationExpired = false;
  QPointer<QMessageBox> confirmation;

  QCheckBox *startup;
  QPushButton *save, *discard, *check, *download, *cancel, *install;
  QLabel *permission, *preferenceStatus;
  QWidget *details;
  QLabel *version, *package;
  QTextEdit *status, *hash, *target, *notes;
  QProgressBar *progress;
};

// updater 由首页持有。工厂和子页均不延长其生命周期。
[[nodiscard]] SettingsPage::Page
makeUpdatesSettingsPage(AppContext &context, LauncherUpdater *updater,
                        UpdatesSettingsSection::Bindings bindings = {});
