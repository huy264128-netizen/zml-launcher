#pragma once

#include "File/HardLink.hpp"
#include "Storage/StorageAudit.hpp"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QMap>
#include <set>
#include <algorithm>
#include <utility>

namespace zml::storage::detail {
struct Failure {
  QString message;
};

inline void require(bool ok, const QString &message) {
  if (!ok)
    throw Failure{message};
}

inline void checkCancel(const Cancel &stop) {
  if (stop && stop->load())
    throw Failure{QCoreApplication::translate("Storage", "已取消存储操作。")};
}

template <class F> auto run(F &&f) -> Result<decltype(f())> {
  try {
    return f();
  } catch (const Failure &error) {
    return std::unexpected(error.message);
  } catch (const std::exception &) {
    return std::unexpected(QCoreApplication::translate("Storage", "无法完成存储操作，请检查目录权限和可用内存。"));
  } catch (...) {
    return std::unexpected(QCoreApplication::translate("Storage", "存储操作或文件占用检查失败。"));
  }
}

inline QByteArray sha256(QByteArrayView data) {
  return QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex();
}

inline QString key(const QString &name) {
  return name.normalized(QString::NormalizationForm_C).toCaseFolded();
}

bool safeName(const QString &name);
bool safeRelative(const QString &path);
bool validHash(const QString &hash);
bool libraryKey(const QString &name);
bool beneath(const QString &path, const QString &parent);
void checkDirectory(const QString &path);

// 目录只校验身份。取得锁和新建隔离目录都会改变父目录的时间戳。
struct Stamp {
  FileIdentity id{};
  bool directory = false;
  qint64 size = 0;
  qint64 allocated = 0;
  qint64 links = 0;
  qint64 modified = 0;
  quint64 mountId = 0; // Linux 的挂载边界独立于设备号，尤其是 bind mount。
  bool operator==(const Stamp &) const = default;
};

using Catalog = QMap<QString, Stamp>;
using Exclusions = QMap<QString, FileIdentity>;
Stamp inspect(const QString &path);
QByteArray readFile(const QString &path, const Stamp &stamp, const Cancel &cancel, qsizetype limit = 0,
                    QCryptographicHash::Algorithm algorithm = QCryptographicHash::Sha256);
void verifyParents(const Catalog &catalog, const QString &path);
void checkSession(const QString &path);

struct Unit {
  Kind kind;
  QStringList files;
  QStringList emptyAfter;
  bool operator==(const Unit &) const = default;
};

struct Plan {
  Request request;
  Report report;
  QMap<QString, References> refs;
  Catalog entries;
  QMap<QString, QByteArray> hashes;
  QSet<QString> games;
  QSet<QString> locks;
  QMap<QString, Unit> candidates;
};

Catalog inventory(const Request &request, const Exclusions &ours, const Cancel &cancel,
                  QStringList &warnings);
std::shared_ptr<Plan> scan(Request request, const Exclusions &ours, const Cancel &cancel);
void verifyReferences(const Plan &plan);

struct Root {
  Plan &plan;
  const QString base;
  const Cancel &stop;
  const References &external;
  QSet<QByteArray> requirements;
  QSet<QString> namedVersions;
  QSet<QString> libraries;
  QSet<QString> objects;
  QSet<QString> retained;
  QSet<QString> historyKeys;
  QSet<QString> readIndexes;
  QSet<QString> countedObjects;
  std::set<FileIdentity> &reused;
  std::set<FileIdentity> rootReused;

  Root(Plan &plan, QString path, const Cancel &cancel, const References &refs, std::set<FileIdentity> &shared)
      : plan(plan), base(std::move(path)), stop(cancel), external(refs), reused(shared) {}
  [[nodiscard]] QString path(const QString &name) const { return base + '/' + name; }
  [[nodiscard]] bool present(const QString &file) const;
  [[nodiscard]] QStringList children(const QString &directory) const;
  [[nodiscard]] QStringList files(const QString &directory) const;
  [[nodiscard]] const Stamp &entry(const QString &path, bool directory = false) const;
  [[nodiscard]] QByteArray read(const QString &path, qsizetype limit = 48 * 1024 * 1024);
  [[nodiscard]] QJsonObject json(const QString &path, qsizetype limit = 48 * 1024 * 1024);
  [[nodiscard]] QByteArray hash(const QString &path);
  void collectReferences();
  void collectHistory(const QString &directory, const QString &instance = {});
  void recordMods(const QString &file);
  void recordLibrary(const QJsonObject &object);
  void instance(const QString &game, const QString &name, bool version, bool live);
  void versionLinks(const QJsonObject &doc, const QString &name);
  void classify();
  void version(const QString &dir);
  void library(const QString &file);
  void object(const QString &file);
  void download(const QString &file, bool known);
  void add(Kind kind, const QString &path, State state, QString reason, QStringList files,
           QStringList emptyAfter = {}, bool reusable = false);
};
QByteArray spec(const QJsonObject &object);
} // namespace zml::storage::detail
