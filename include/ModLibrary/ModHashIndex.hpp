#pragma once

#include <QDir>
#include <QFuture>
#include <QHash>
#include <QStringList>
#include <expected>
#include <memory>

// 一个游戏根目录的内存索引。副本共享扫描任务及后续安装、卸载的结果。
class ModHashIndex {
public:
  using Hashes = QHash<QString, QString>;
  struct Locations {
    QStringList libraryFiles;
    QStringList modFiles; // 仅已启用项
    QStringList disabledFiles;
  };

  // instanceDirectories 是已发现实例的游戏目录。扫描只读取文件，不创建目录。
  void initialize(const QDir &root, const QStringList &instanceDirectories);
  // 外部程序更改文件后，强制重新扫描上次初始化时的目录。
  void rebuild();
  [[nodiscard]] QFuture<void> ready() const;

  // 查询会等待本次扫描完成。GUI 应先用 QFutureWatcher 监听 ready()。
  [[nodiscard]] Locations find(const QString &hexDigest) const;
  [[nodiscard]] Hashes hashes(const QString &path) const;

private:
  friend class ModLibrary;
  friend class InstanceModManager;
  struct Table;
  struct State;
  std::shared_ptr<State> state;
  [[nodiscard]] std::shared_ptr<Table> table() const;
  static std::expected<Hashes, QString> hashFile(const QString &path);
  void record(const QString &stored, const QString &target,
              const Hashes &hashes) const;
  void recordMod(const QString &path, const Hashes &hashes) const;
  void forget(const QString &path) const;
};
