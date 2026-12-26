#pragma once

#include "Gui/SettingsPage.hpp"
#include <memory>

class QDir;
class QLineEdit;
class QTabBar;
class QVBoxLayout;

class MirrorSettingsSection final : public SettingsSection {
  Q_OBJECT
public:
  using WriteAccess = std::function<bool()>;
  using Bind = std::function<void(MirrorSettingsSection &)>;

  // 注册时加载路由，首次显示才构造控件。
  static SettingsPage::Page page(const QDir &profile, WriteAccess mayWrite,
                                 Bind bind = {});
  void selectService(const QString &id);
  void refreshAvailability();
  void externalSessionKeyChanged();

signals:
  void sourceChanged(const QString &id);

protected:
  void showEvent(QShowEvent *event) override;

private:
  struct Preferences;
  MirrorSettingsSection(std::shared_ptr<Preferences> preferences,
                        WriteAccess access, QWidget *parent);
  void showService(int row = 0);
  void moveSource(int offset);
  void saveOrder();
  void updateControls();
  void addKeyForm(QVBoxLayout *column);
  void submitKey(bool clear);
  void discardKey();

  std::shared_ptr<Preferences> preferences;
  WriteAccess mayWrite;
  QTabBar *tabs;
  QListWidget *sources;
  QLabel *scope;
  QLabel *notice;
  QPushButton *up;
  QPushButton *down;
  QWidget *keyForm;
  bool keyConfigured = false;
  bool keyConflict = false;
  Error keyError = Error::None;
  QLabel *keyStatus;
  QLineEdit *keyInput;
  QPushButton *useKey;
  QPushButton *discard;
  QPushButton *clearKey;
};
