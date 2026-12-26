#pragma once

#include "ModLibrary/InstanceModManager.hpp"
#include <QPointer>
#include <QWidget>
#include <stop_token>

namespace ModDependencyAudit {
struct Report;
}
class InstalledModsModel;
class QComboBox;
class QDialog;
class QLabel;
class QLineEdit;
class QPushButton;
class QSortFilterProxyModel;
class QTableView;

class InstalledModsWidget final : public QWidget {
  Q_OBJECT
public:
  explicit InstalledModsWidget(QWidget *parent = nullptr);
  ~InstalledModsWidget() override;
  void setInstance(const QDir &instance, ModLibrary library,
                   InstanceModIndex index, const QString &loader);
  void setChangeGuards(ModChangeGuards guards) { protection = std::move(guards); }
  [[nodiscard]] bool hasActiveWork() const { return busy; }
  void clearInstance();
  void refreshIfCurrent(const QString &gameDirectory);
  // 已从可信来源取得的本地发布记录，切换实例时清空。审计不发起请求。
  void setTrustedModReleases(const QDir &directory, QList<ModInfo> releases);

signals:
  void downloadRequested(const QString &gameDirectory);
  void updatesRequested(const QString &gameDirectory, const QStringList &selectedFiles);

protected:
  void showEvent(QShowEvent *event) override;
  void dragEnterEvent(QDragEnterEvent *event) override;
  void dropEvent(QDropEvent *event) override;

private:
  using Action = InstanceModManager::Action;
  void run(Action action, QList<InstalledModInfo> rows = {},
           QStringList paths = {}, bool previewOnly = false);
  void checkDependencies(Action action, QList<InstalledModInfo> rows,
                         bool previewOnly);
  void finishCheck(const QString &message);
  void apply(Action action, QList<InstalledModInfo> rows, QStringList paths,
             std::shared_ptr<const ModDependencyAudit::Report> audit = {});
  void importFiles(const QStringList &paths);
  void updateActions();
  void updateCounts();
  void contextMenu(const QPoint &position);
  void showDetails(const InstalledModInfo &item);
  [[nodiscard]] QList<InstalledModInfo> selection() const;

  QDir instance;
  std::optional<InstanceModManager> manager;
  quint64 generation = 0;
  bool busy = false;
  bool refreshPending = false;
  ModChangeGuards protection;
  std::shared_ptr<std::atomic_bool> pendingWrite;
  QList<ModInfo> trustedReleases;
  std::stop_source auditStop;
  QPointer<QDialog> dependencyPreview;
  InstalledModsModel *model;
  QSortFilterProxyModel *proxy;
  QTableView *table;
  QLineEdit *search;
  QComboBox *filter;
  QLabel *empty;
  QLabel *counts;
  QLabel *selectedCount;
  QLabel *status;
  QPushButton *enable;
  QPushButton *disable;
  QPushButton *preview;
  QPushButton *cancelCheck;
  QPushButton *remove;
  QPushButton *details;
  QPushButton *add;
  QPushButton *download;
  QPushButton *updates;
  QPushButton *refresh;
};
