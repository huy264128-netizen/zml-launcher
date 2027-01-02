#pragma once

#include "GameInstance/InstanceLifecycle.hpp"
#include <QFileInfo>
#include <QJsonDocument>
#include <QLockFile>
#include <QMap>
#include <QSet>
#include <QTemporaryDir>

namespace zml::lifecycle::detail {
// 只在同步实现内部抛出。公开边界始终返回 expected，暂存目录由 RAII 回收。
struct Failure {
  QString message;
};
inline void require(bool condition, const QString &message) {
  if (!condition)
    throw Failure{message};
}
template <typename F> auto run(F &&f) -> Result<decltype(f())> {
  try {
    if constexpr (std::is_void_v<decltype(f())>) {
      f();
      return {};
    } else {
      return f();
    }
  } catch (const Failure &error) {
    return std::unexpected(error.message);
  }
}

constexpr qint64 maxBytes = 32LL * 1024 * 1024 * 1024;
constexpr qsizetype maxEntries = 200000;
constexpr qsizetype maxManifest = 48 * 1024 * 1024;
constexpr qsizetype chunkSize = 256 * 1024;
constexpr auto manifestName = "zml-instance.json";
constexpr auto configName = "zml/config.json";
constexpr auto jvmName = "zml/jvmArgs.json";
constexpr auto fullKind = "full";
constexpr auto versionKind = "configuration";

struct Location {
  QDir root;
  QDir game;
  bool version = false;
  QString name() const { return game.dirName(); }
  QString clientName() const { return version ? name() : QString{}; }
  QDir saves() const { return QDir(game.filePath("saves")); }
  QDir history() const;
};
struct Entry {
  QString source;
  qint64 size;
  QByteArray sha256;
  QJsonObject mod{};
  qint64 modified = -1; // 恢复模组索引依赖的时间戳，不把普通文件时间当作内容变化
  bool operator==(const Entry &rhs) const {
    return size == rhs.size && sha256 == rhs.sha256 && mod == rhs.mod && modified == rhs.modified;
  }
};
struct Tree {
  QString instance;
  QString world;
  QString kind;
  QString label;
  QDateTime created;
  QJsonObject versions;
  QJsonObject prismDocument;
  bool caseSensitiveConfig = false;
  QJsonObject runtime;
  QMap<QString, Entry> files;
  QHash<QString, QString> spellings;
  QSet<QString> protectedPaths; // 仅保留相对路径，恢复时不删除跳过的敏感配置
  qint64 bytes = 0;
  QByteArray configHash;
  QByteArray runtimeHash;
  QByteArray jvmHash;
  bool excluded = false;
  bool localSnapshot() const { return kind == fullKind || kind == versionKind; }
  void add(const QString &relative, Entry entry);
  bool matches(const Tree &other) const;
};

bool link(const QFileInfo &file);
bool occupied(const QFileInfo &file);
bool safeName(const QString &name);
bool safeRelative(const QString &relative);
bool included(const QString &relative, bool world, bool portable = false, bool directory = false);
bool localMetadata(const QString &relative);
void checkDirectory(const QDir &directory, bool optional = false);
void checkParents(const QDir &base, const QString &relative);
Location locate(const QDir &game);
Location newLocation(const QDir &root, const QString &name);
Reservation reserve(const QDir &game, Reservation existing);
// InstanceModLock 协调进程内操作。跨进程锁覆盖从暂存到最终发布或回退的整个写入阶段。
std::unique_ptr<QLockFile> publicationLock(const Location &loc, bool creatingInstance = false);
QByteArray readSmall(const QString &path, qint64 maxSize = 1024 * 1024);
QJsonObject parseObject(const QByteArray &json);
QJsonObject spec(const QJsonObject &input);
QByteArray digest(const QString &path);
void writeNew(const QString &path, const QByteArray &data);
void moveDirectory(const QString &from, const QString &to);
void verifyWorldName(const Location &loc, const QString &name, bool mustExist);
Tree capture(const Location &loc, const QString &world = {}, bool portable = false,
             const QString &snapshotKind = {});
bool snapshotPath(const QString &relative, const QString &kind, const QString &clientName,
                  bool directory = false);
void excludePrivateText(Tree &tree);
void describeTextChanges(const Tree &before, const Tree &after, QList<SnapshotChange> &changes);
void captureSettings(const Location &loc, Tree &tree);
void validateSettings(const QJsonObject &runtime);
QString saveSnapshot(const Location &loc, const Tree &tree, const QString &label, SnapshotSource source);
Tree readLocalSnapshot(const Location &loc, const QString &path);
Snapshot readLocalHeader(const Location &loc, const QString &path);
Tree scanWorld(const QDir &directory, bool withHashes = true);
bool caseSensitiveDirectory(const QDir &directory);
Tree readPrism(const QDir &directory, bool sensitive);
bool prismComponentFile(const QString &name);
void parsePrismSettings(Tree &tree, const QByteArray &bytes);
void parsePrism(Tree &tree, const QJsonObject &document);
void convertPrism(Tree &tree, Tree &runtime, const Location &target, const QDir &workspace, QMap<QString, QByteArray> &dependencies);
void validatePrismJar(const QString &path);
void mergePrismJar(const QString &base, const QStringList &mods, const QString &output);
QJsonObject prismManifest(const QJsonObject &versions);
QString prismPath(const QString &relative);
void copyFiles(const QDir &root, const Tree &tree, const QStringList &names, const QDir &output,
               bool matchLibraryByContent = false);
QJsonObject manifest(const Tree &tree);
Tree readSnapshot(const Location &loc, const QString &path);
QList<Snapshot> readHistory(const Location &loc);
void writeZip(const Tree &tree, const QString &path, const QDir &game);
Tree readZip(const QString &path, const QDir &output, bool world);
} // namespace zml::lifecycle::detail
