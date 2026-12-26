#pragma once
#include "Update_p.hpp"
#include <QTemporaryDir>

namespace ModUpdate {
struct History {
  QString id;
  QJsonObject files;
  QString inventory;
  QString runtime;
};
QString inventoryId(const QList<InstalledModRecord> &records);
QString runtimeId(const Target &target);
Result<History> readHistory(const Target &target);
void retireHistory(const Target &target, const History &history);

class Transaction {
public:
  explicit Transaction(Plan plan, Cancellation cancelled, ModWriteGuard beforeWrite = {})
      : plan(std::move(plan)), cancel(std::move(cancelled)), beforeWrite(std::move(beforeWrite)) {}
  Result<void> prepare();
  Result<void> accept(const QString &path, const QString &downloaded);
  Result<void> commit();
  QList<QString> missing;
  Plan plan;
  Cancellation cancel;

private:
  Result<void> checkState(bool final) const;
  Result<void> stage(const QString &path, const Payload &item,
                     const QString &download);
  Result<void> prepareIndex();
  Result<void> writeReceipt();
  Result<void> publish();
  Result<void> restore();
  Result<void> move(const QString &path, const QDir &from, const QDir &to);
  ModWriteGuard beforeWrite;
  InstanceModLock::Ptr lock;
  std::optional<QTemporaryDir> workspace;
  QDir incoming, backup;
  History previous;
  QMap<QString, QString> entries;
  QMap<QString, ModFile> before, after;
  QList<InstalledModRecord> records;
  QStringList saved, published, created;
};
} // namespace ModUpdate
