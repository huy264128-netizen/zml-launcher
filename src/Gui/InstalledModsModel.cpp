#include "Gui/InstalledModsModel.hpp"
#include "ModLibrary/ModMetadata.hpp"
#include "GameInstance/LoaderDisplayName.hpp"
#include "InstalledIconLoader_p.hpp"
#include <QDateTime>
#include <QFileInfo>

namespace {
QImage loadIcon(const InstalledModInfo &item) {
  const QFileInfo file(item.absolutePath);
  const auto id = regularFileIdentity(file.filesystemFilePath());
  if (!id || item.record.identity != *id ||
      file.size() != item.record.fileSize ||
      file.lastModified().toMSecsSinceEpoch() != item.record.lastModifiedMs)
    return {};

  for (const auto &bytes : readModIcons(item.absolutePath)) {
    auto image = InstalledIconLoader::decode(bytes);
    if (!image.isNull())
      return image;
  }
  return {};
}
} // namespace

InstalledModsModel::InstalledModsModel(QObject *parent)
    : QAbstractTableModel(parent), icons(new InstalledIconLoader(this)) {}

void InstalledModsModel::replace(QList<InstalledModInfo> rows) {
  beginResetModel();
  icons->reset(rows.isEmpty());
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
  if (record.sourceId == "curseforge")
    return QStringLiteral("CurseForge");
  if (!record.sourceId.isEmpty())
    return record.sourceId;
  return record.libraryEntry.isEmpty() ? tr("本地文件") : tr("来源未知");
}

QString InstalledModsModel::storageLabel(ModStorage storage) {
  switch (storage) {
  case ModStorage::LibraryLinked:
    return tr("与共享资源库共用文件（硬链接）");
  case ModStorage::Local:
    return tr("本地文件");
  case ModStorage::Unknown:
    return tr("无法确认是否为共享文件");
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
  if (role == Qt::DecorationRole && index.column() == Name) {
    if (item.storage == ModStorage::Unknown || !rec.identity)
      return {};
    return icons->get(index, {item.absolutePath, rec.identity, rec.fileSize, rec.lastModifiedMs},
                      [item] { return loadIcon(item); });
  }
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
  if (role == BadgeRole)
    return item.warnings.isEmpty() ? rec.version : tr("有警告");
  if (role == SummaryRole) {
    QStringList parts;
    if (!item.warnings.isEmpty() && !rec.version.isEmpty())
      parts << rec.version;
    if (!rec.loader.isEmpty())
      parts << zml::loaderDisplayName(rec.loader);
    parts << sourceLabel(rec);
    if (!rec.displayName.isEmpty() && rec.displayName != rec.fileName)
      parts << rec.fileName;
    else if (!item.warnings.isEmpty())
      parts << item.warnings.first();
    return parts.join(QStringLiteral("  ·  "));
  }
  if (role == Qt::ToolTipRole || role == Qt::AccessibleTextRole) {
    QStringList lines{rec.displayName, rec.fileName, rec.version, rec.loader,
                      sourceLabel(rec), rec.enabled ? tr("已启用") : tr("已禁用"),
                      rec.modIds.join(", "), storageLabel(item.storage)};
    lines.append(item.warnings);
    lines.removeAll({});
    if (role == Qt::AccessibleTextRole)
      return lines.join(QStringLiteral(", "));
    return lines.join('\n').toHtmlEscaped().replace('\n', "<br>");
  }
  if (role != Qt::DisplayRole)
    return {};
  switch (index.column()) {
  case State:
    return rec.enabled ? tr("已启用") : tr("已禁用");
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
