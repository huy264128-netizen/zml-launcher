#pragma once

#include "ModLibrary/ModHashIndex.hpp"
#include "ModSource/ModInfo.hpp"
#include <QDir>
#include <cstdint>
#include <expected>

// 每个游戏根目录共享一个 .modlib。同步文件操作，安装器应在后台调用。
// 调用方保证操作期间目录和文件不会被外部程序替换或原地写入。
class ModLibrary {
public:
  explicit ModLibrary(const QDir &minecraftRoot, const ModHashIndex &index = {})
      : library(minecraftRoot.absoluteFilePath(".modlib")), index(index) {}

  enum class Status { NeedsDownload, Linked, AlreadyLinked, AlreadyPresent };
  struct InstallResult {
    QString entryName; // 实例可持久化此键，卸载时无需重新查询来源。
    Status status;
    QString existingFileName; // AlreadyPresent 可能命中用户改名的本地文件。
  };

  // 首次调用可省略下载文件。未命中时返回 NeedsDownload，下载完成后用
  // 同一份元数据和暂存路径重试。暂存文件始终归调用方管理。
  [[nodiscard]] std::expected<InstallResult, QString>
  install(const ModRef &ref, const ModFile &file, const QDir &targetDirectory,
          const QString &downloadedPath = {}, bool reuseByHash = false) const;

  // 只删除与库文件身份匹配的实例链接。最后一个外部链接移除后回收库文件。
  [[nodiscard]] std::expected<void, QString>
  uninstall(const QString &entryName, const QDir &targetDirectory) const;

  // 返回实际关联的库键，空字符串表示本地文件。声明的键与文件不符时失败。
  [[nodiscard]] std::expected<QString, QString>
  linkedEntry(const QString &path, const QString &claimed = {}) const;

  // 两目录之间只移动目录项并同步索引，不改变硬链接数。
  [[nodiscard]] std::expected<void, QString>
  moveMod(const QString &fileName, const QDir &from, const QDir &to,
          const QString &entryName) const;

  // 直接读取系统链接数并扣除库文件自身。库外的所有硬链接都会计入。
  [[nodiscard]] std::expected<std::uintmax_t, QString>
  referenceCount(const QString &entryName) const;

  // 用户手动删除实例后可执行扫描。返回本次回收的文件数。
  [[nodiscard]] std::expected<qsizetype, QString> collectUnused() const;

  // 核对普通文件、大小和支持的摘要。调用方应先确认来源提供了所需的摘要。
  static std::expected<ModHashIndex::Hashes, QString>
  checkFile(const QString &path, const ModFile &file);

private:
  friend class InstanceModManager;
  QDir library;
  ModHashIndex index;
};
