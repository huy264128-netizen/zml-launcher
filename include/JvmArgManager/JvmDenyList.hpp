#pragma once

#include <QSet>
#include <QStringList>

class QDir;
struct JvmArg;

// 参数标识只限制低优先级来源。库排除作用于整个运行环境，包括实例显式指定的路径。
class JvmDenyList {
public:
  [[nodiscard]] const QSet<QString> &argumentKeys() const { return identities; }
  [[nodiscard]] const QSet<QString> &libraryCoordinates() const { return libraries; }
  void denyArgument(const QString &identity) { identities.insert(identity); }
  [[nodiscard]] bool deniesArgument(const JvmArg &argument) const;

  // 调用方在解析版本元数据时校验坐标和相对路径，保留原始文档用于 MMC 校验。
  void denyLibrary(const QString &coordinate);
  void denyLibraryPath(const QString &relative);
  [[nodiscard]] bool deniesLibrary(const QString &coordinate) const;
  [[nodiscard]] bool deniesNative(const QString &coordinate, const QString &classifier) const;
  [[nodiscard]] bool hasLibraryPaths() const { return !paths.isEmpty(); }

  void unite(const JvmDenyList &other);
  // 路径占位符展开后调用。仍被安装计划使用的文件优先于被排除的同路径别名。
  void filterLibraryPaths(QStringList &argv, const QDir &game, const QDir &globalLibraries,
                          const QDir &localLibraries, const QString &separator,
                          const QSet<QString> &retained) const;

private:
  QSet<QString> identities;
  QSet<QString> libraries;
  QSet<QString> paths;
};
