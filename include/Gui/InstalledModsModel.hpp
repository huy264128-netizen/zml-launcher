#pragma once

#include "ModLibrary/InstanceModManager.hpp"
#include <QAbstractTableModel>

class InstalledIconLoader;

class InstalledModsModel final : public QAbstractTableModel {
  Q_OBJECT
public:
  enum Column { State, Name, Version, Loader, Source, File, ColumnCount };
  enum Role {
    SearchRole = Qt::UserRole + 1,
    EnabledRole,
    WarningRole,
    BadgeRole,
    SummaryRole
  };
  explicit InstalledModsModel(QObject *parent = nullptr);
  int rowCount(const QModelIndex &parent = {}) const override;
  int columnCount(const QModelIndex &parent = {}) const override;
  QVariant data(const QModelIndex &index, int role) const override;
  QVariant headerData(int section, Qt::Orientation orientation,
                      int role) const override;
  Qt::ItemFlags flags(const QModelIndex &index) const override;
  bool setData(const QModelIndex &index, const QVariant &value,
               int role) override;

  void replace(QList<InstalledModInfo> rows);
  const InstalledModInfo &at(int row) const { return items.at(row); }
  static QString sourceLabel(const InstalledModRecord &record);
  static QString storageLabel(ModStorage storage);

signals:
  void toggleRequested(int row, bool enabled);

private:
  InstalledIconLoader *icons;
  QList<InstalledModInfo> items;
};
