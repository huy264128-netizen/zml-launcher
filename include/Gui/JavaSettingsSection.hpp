#pragma once

#include "AppContext/AppContext.hpp"
#include "Download/DownloadTask.hpp"
#include "Gui/SettingsPage.hpp"
#include <QFutureWatcher>
#include <expected>
#include <functional>
#include <optional>

class DownloadManager;
class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QProgressBar;
class QPushButton;
namespace zml::java {
class JavaRuntimeInstaller;
}

class JavaSettingsSection final : public SettingsSection {
  Q_OBJECT
public:
  struct Bindings {
    // GUI 线程的实时授权。缺省时只读，须覆盖游戏会话、安装、认证和修复等锁。
    std::function<bool()> writable;
    // 同步提交仅含 Java 差异的最新偏好和候选列表。保留 initialized，
    // 事务成功后再更新同一 AppContext。缺省时禁用草稿编辑。
    std::function<std::expected<void, QString>(LauncherSettings,
                                               QList<jvmInfo>)>
        saveJava;
    // 懒创建时连接首页的任务、权限和刷新通知。
    std::function<void(JavaSettingsSection &)> connectSection;
    // 缺省扫描系统常用目录。可注入隔离目录或自定义目录选择器。
    std::optional<QStringList> searchPaths;
    std::function<QString(QWidget *)> chooseHome;
  };

  JavaSettingsSection(AppContext &context, DownloadManager *downloads,
                      Bindings bindings, QWidget *parent = nullptr);

public slots:
  // 权限或共享设置变化时调用。保留未应用的草稿。
  void contextChanged();
  // 其他安装入口在已登记到同一 AppContext 后调用。
  void runtimeAdded(const QString &home);

signals:
  void taskAdded(DownloadTaskPtr task);
  void javaChanged();     // 已应用 Java 偏好或本页已完成安装。

private:
  struct Data {
    QString preferred;
    bool scan = true;
    bool autoInstall = false;
    bool autoUpdate = false;
    QList<jvmInfo> candidates;
    bool operator==(const Data &other) const;
  };
  enum class Activity { Idle, Scanning, Installing, Saving };

  Data currentData() const;
  bool authorized() const;
  bool allowEdit();
  void load();
  void render(const QString &selected = {});
  void showDetails();
  void updateControls();
  void apply();
  void scan();
  void add();
  void remove();
  void install();
  void cancel();
  void report(Error error, const QString &message);

  AppContext &context;
  QPointer<DownloadManager> downloads;
  Bindings bindings;
  Data baseline, draft;
  bool loaded = false;
  bool retryInstall = false;
  Activity activity = Activity::Idle;
  Error error = Error::None;
  QFutureWatcher<QList<jvmInfo>> *scanner = nullptr;
  zml::java::JavaRuntimeInstaller *installer = nullptr;
  QLabel *access, *message, *details, *installStatus, *downloadHint;
  QLineEdit *path;
  QComboBox *preferred, *versions;
  QListWidget *runtimes;
  QPushButton *retryAccess, *scanButton, *addButton, *removeButton,
      *installButton, *cancelButton;
  QCheckBox *scanOnStartup, *autoInstall, *autoUpdate;
  QProgressBar *progress;
};

[[nodiscard]] SettingsPage::Page
makeJavaSettingsPage(AppContext &context, DownloadManager &downloads,
                     JavaSettingsSection::Bindings bindings = {});
