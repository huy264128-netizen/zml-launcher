#include "Gui/InstalledModsModel.hpp"
#include <QApplication>
#include <QStyle>

InstalledModsModel::InstalledModsModel(QObject *parent)
    : QAbstractTableModel(parent) {}

void InstalledModsModel::replace(QList<InstalledModInfo> rows) {
  beginResetModel();
  items = std::move(rows);
  endResetModel();
}

int InstalledModsModel::rowCount(const QModelIndex &parent) const {
  return parent.isValid() ? 0 : static_cast<int>(items.size());
}

int InstalledModsModel::columnCount(const QModelIndex &parent) const {
  return parent.isValid() ? 0 : ColumnCount;
}

QString InstalledModsModel::sourceLabel(const InstalledModRecord &record) {
  if (record.sourceId == "modrinth")
    return QStringLiteral("Modrinth");
  if (!record.sourceId.isEmpty())
    return record.sourceId;
  return record.libraryEntry.isEmpty() ? tr("本地") : tr("未知");
}

QString InstalledModsModel::storageLabel(ModStorage storage) {
  switch (storage) {
  case ModStorage::LibraryLinked:
    return tr("共享库硬链接");
  case ModStorage::Local:
    return tr("本地文件");
  case ModStorage::Unknown:
    return tr("文件身份待确认");
  }
  return {};
}

QVariant InstalledModsModel::headerData(int section,
                                        Qt::Orientation orientation,
                                        int role) const {
  if (orientation != Qt::Horizontal || role != Qt::DisplayRole)
    return {};
  switch (section) {
  case State:
    return tr("状态");
  case Name:
    return tr("模组名称");
  case Version:
    return tr("版本");
  case Loader:
    return tr("加载器");
  case Source:
    return tr("来源");
  case File:
    return tr("文件名");
  default:
    return {};
  }
}

QVariant InstalledModsModel::data(const QModelIndex &index, int role) const {
  if (!index.isValid() || index.row() >= items.size())
    return {};
  const auto &item = items.at(index.row());
  const auto &rec = item.record;
  if (role == EnabledRole)
    return rec.enabled;
  if (role == WarningRole)
    return !item.warnings.isEmpty();
  if (role == SearchRole)
    return QStringList{rec.displayName, rec.fileName, rec.modIds.join(' '),
                       rec.projectId,   rec.version,  rec.loader,
                       sourceLabel(rec)}
        .join('\n');
  if (role == Qt::CheckStateRole && index.column() == State)
    return rec.enabled ? Qt::Checked : Qt::Unchecked;
  if (role == Qt::DecorationRole && index.column() == Name &&
      !item.warnings.isEmpty())
    return QApplication::style()->standardIcon(QStyle::SP_MessageBoxWarning);
  if (role == Qt::ToolTipRole) {
    QStringList lines{rec.displayName, rec.fileName, rec.modIds.join(", "),
                      storageLabel(item.storage)};
    lines.append(item.warnings);
    lines.removeAll({});
    return lines.join('\n').toHtmlEscaped().replace('\n', "<br>");
  }
  if (role != Qt::DisplayRole)
    return {};
  switch (index.column()) {
  case State:
    return rec.enabled ? tr("启用") : tr("禁用");
  case Name:
    return rec.displayName.isEmpty() ? rec.fileName : rec.displayName;
  case Version:
    return rec.version.isEmpty() ? QStringLiteral("—") : rec.version;
  case Loader:
    return rec.loader.isEmpty() ? QStringLiteral("—") : rec.loader;
  case Source:
    return sourceLabel(rec);
  case File:
    return rec.fileName;
  default:
    return {};
  }
}

Qt::ItemFlags InstalledModsModel::flags(const QModelIndex &index) const {
  auto flags = QAbstractTableModel::flags(index);
  if (index.isValid() && index.column() == State &&
      at(index.row()).storage != ModStorage::Unknown)
    flags |= Qt::ItemIsUserCheckable;
  return flags;
}

bool InstalledModsModel::setData(const QModelIndex &index,
                                 const QVariant &value, int role) {
  if (role != Qt::CheckStateRole || !(flags(index) & Qt::ItemIsUserCheckable))
    return false;
  // 移动和持久化完成前保持原状态，后台任务结束后替换快照。
  emit toggleRequested(index.row(), value.toInt() == Qt::Checked);
  return true;
}
