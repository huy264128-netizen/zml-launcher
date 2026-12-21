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
  };

  // 首次调用可省略下载文件。未命中时返回 NeedsDownload，下载完成后用
  // 同一份元数据和暂存路径重试。暂存文件始终归调用方管理。
  [[nodiscard]] std::expected<InstallResult, QString>
  install(const ModRef &ref, const ModFile &file, const QDir &targetDirectory,
          const QString &downloadedPath = {}, bool reuseByHash = false) const;

  // 只删除与库文件身份匹配的实例链接。最后一个外部链接移除后回收库文件。
  [[nodiscard]] std::expected<void, QString>
  uninstall(const QString &entryName, const QDir &targetDirectory) const;

  // 直接读取系统链接数并扣除库文件自身。库外的所有硬链接都会计入。
  [[nodiscard]] std::expected<std::uintmax_t, QString>
  referenceCount(const QString &entryName) const;

  // 用户手动删除实例后可执行扫描。返回本次回收的文件数。
  [[nodiscard]] std::expected<qsizetype, QString> collectUnused() const;

private:
  QDir library;
  ModHashIndex index;
  static std::expected<ModHashIndex::Hashes, QString>
  checkFile(const QString &path, const ModFile &file);
};
