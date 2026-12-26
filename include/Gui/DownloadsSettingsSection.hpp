#pragma once

#include "Gui/SettingsPage.hpp"
#include <functional>

class DownloadManager;
class QLabel;
class QPushButton;
class QSpinBox;

class DownloadsSettingsSection final : public SettingsSection {
  Q_OBJECT
public:
  using WriteAccess = std::function<bool()>;
  using Bind = std::function<void(DownloadsSettingsSection &)>;

  explicit DownloadsSettingsSection(DownloadManager *downloads,
                                    WriteAccess mayWrite,
                                    QWidget *parent = nullptr);

  // mayWrite 必须是无副作用的实时权限查询。bind 在首次创建时连接宿主通知。
  [[nodiscard]] static SettingsPage::Page
  page(DownloadManager &downloads, WriteAccess mayWrite, Bind bind = {});

public slots:
  void refreshAvailability();

private:
  bool authorized() const;
  void changeConcurrency(int value);
  void updateControls();

  QPointer<DownloadManager> manager;
  WriteAccess mayWrite;
  int confirmedLimit = 0;
  bool limitRejected = false;
  QLabel *accessNotice;
  QPushButton *checkAccess;
  QWidget *limitRow;
  QSpinBox *limit;
  QLabel *limitNotice;
};
