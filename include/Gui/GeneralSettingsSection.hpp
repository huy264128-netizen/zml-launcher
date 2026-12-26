#pragma once

#include "Gui/SettingsPage.hpp"

class AppContext;
class QComboBox;
class QLabel;
class QPushButton;
class QShowEvent;
class QToolButton;

class GeneralSettingsSection final : public SettingsSection {
  Q_OBJECT

public:
  struct Services {
    // 必须连接首页的真实写权限和保存后刷新。回调在 GUI 线程执行。
    std::function<bool()> canSave;
    std::function<void()> refreshHome;
    std::function<void()> setupDeferred;
    std::function<void()> setupCompleted;
    // 在惰性创建后绑定外部权限和目录变动，接收者使用传入的子页。
    std::function<void(GeneralSettingsSection &)> connectChanges;
  };

  explicit GeneralSettingsSection(AppContext &context, Services services,
                                  QWidget *parent = nullptr);

public slots:
  // 干净时读取最新配置，有草稿时只更新目录选项、权限和冲突提示。
  void contextChanged();

protected:
  void showEvent(QShowEvent *event) override;

private:
  void load();
  void updateDirectories(const QString &text);
  void rememberTarget();
  void directoryEdited(bool selected);
  void updateForm();
  void syncControls();
  void browse(bool create);
  void browseTheme();
  void loadThemes(const QString &selection);
  void save(bool finishSetup);
  void discard(bool deferSetup);
  [[nodiscard]] QString directoryPath() const;
  [[nodiscard]] QString validationError() const;
  [[nodiscard]] bool permitted() const;

  AppContext &context;
  Services services;
  QComboBox *directory;
  QComboBox *launchMode;
  QLabel *launchModeHint;
  QComboBox *language;
  QComboBox *theme;
  QPushButton *importTheme;
  QLabel *themeInfo;
  QPushButton *addExisting;
  QPushButton *newDirectory;
  QLabel *welcome;
  QLabel *deferHint;
  QToolButton *setupOptions;
  QWidget *preferencesPanel;
  QLabel *directoryInfo;
  QLabel *message;
  QPushButton *retry;
  QPushButton *submit;
  QPushButton *discardButton;

  QString savedDirectory;
  QString savedMode;
  QString savedLanguage;
  QString savedTheme;
  QString initialText;
  bool firstSetup = false;
  bool explicitlySelected = false;
  QString targetIdentity;
  bool targetExisted = false;
  bool targetRegistered = false;
  QString saveError;
};

[[nodiscard]] SettingsPage::Page
makeGeneralSettingsPage(AppContext &context,
                        GeneralSettingsSection::Services services);
