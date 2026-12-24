#pragma once

#include "ModLibrary/InstanceModManager.hpp"
#include <QWidget>

class InstalledModsModel;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSortFilterProxyModel;
class QTableView;

class InstalledModsWidget final : public QWidget {
  Q_OBJECT
public:
  explicit InstalledModsWidget(QWidget *parent = nullptr);
  void setInstance(const QDir &instance, ModLibrary library,
                   InstanceModIndex index, const QString &loader);
  void clearInstance();
  void refreshIfCurrent(const QString &gameDirectory);

signals:
  void downloadRequested(const QString &gameDirectory);

protected:
  void showEvent(QShowEvent *event) override;
  void dragEnterEvent(QDragEnterEvent *event) override;
  void dropEvent(QDropEvent *event) override;

private:
  using Action = InstanceModManager::Action;
  void run(Action action, QList<InstalledModInfo> rows = {},
           QStringList paths = {});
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
  InstalledModsModel *model;
  QSortFilterProxyModel *proxy;
  QTableView *table;
  QLineEdit *search;
  QComboBox *filter;
  QLabel *empty;
  QLabel *counts;
  QLabel *status;
  QPushButton *enable;
  QPushButton *disable;
  QPushButton *remove;
  QPushButton *details;
  QPushButton *add;
  QPushButton *download;
  QPushButton *refresh;
};
