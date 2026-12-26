#pragma once

#include "ModLibrary/InstanceResources.hpp"
#include <QWidget>

class InstalledIconLoader;
class QComboBox;
class QLineEdit;
class QTableWidget;
class QLabel;
class QPushButton;

class InstanceResourcesWidget final : public QWidget {
  Q_OBJECT
public:
  explicit InstanceResourcesWidget(ResourceKind kind, QWidget *parent = nullptr);
  [[nodiscard]] ResourceKind resourceKind() const { return kind; }
  void setInstance(const QDir &game, ModLibrary library);
  [[nodiscard]] bool hasActiveWork() const { return busy; }
  void clearInstance();
  void refreshIfCurrent(const QString &gameDirectory);
  void importZip(const QString &path, const QString &mapName = {});

signals:
  void downloadRequested(const QString &gameDirectory, ResourceKind kind,
                         const QString &world);

protected:
  void showEvent(QShowEvent *event) override;

private:
  using Change =
      std::function<std::expected<QString, QString>(const InstanceResources &)>;
  void refresh(bool reloadWorlds = true);
  void run(Change change = {});
  void showRows(bool refreshIcons = true);
  void toggleResource(const InstalledResource &item);
  void updateActions();
  ResourceTarget selectedTarget() const;
  const InstalledResource *selected() const;

  std::optional<InstanceResources> resources;
  QList<InstalledResource> rows;
  const ResourceKind kind;
  QComboBox *worldPicker;
  QLineEdit *search;
  QTableWidget *table;
  InstalledIconLoader *icons;
  QLabel *empty;
  QLabel *hint;
  QLabel *status;
  QPushButton *add;
  QPushButton *download;
  QPushButton *backup = nullptr;
  QPushButton *toggle;
  QPushButton *remove;
  QPushButton *open;
  QPushButton *reload;
  bool busy = false;
  bool refreshPending = false;
};
