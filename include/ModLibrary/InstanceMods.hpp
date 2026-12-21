#pragma once

#include <QDir>
#include <QFuture>
#include <QList>
#include <QSet>
#include <QString>
#include <QStringList>
#include <memory>

// 单个已安装模组文件的检测记录，持久化到 <实例目录>/zml/mods.json。
struct InstalledModRecord {
  QString fileName;
  qint64 fileSize = 0;
  qint64 lastModifiedMs = 0;
  QStringList modIds;
  QString loader;
  QString displayName;
  QString version;
  QString sourceId;
  QString projectId;
  QString releaseId;
  QString libraryEntry;

  bool operator==(const InstalledModRecord &) const = default;
};

// 单个实例的已安装模组运行时索引。副本共享扫描结果与后续增删状态。
class InstanceModIndex {
public:
  // 以 instanceDirectory/mods 为扫描目录，configFilePath 为持久化 JSON 路径
  // （默认 instanceDirectory/zml/mods.json）。扫描不创建 mods/ 目录。
  void initialize(const QDir &instanceDirectory,
                  const QString &configFilePath = {});
  // 外部程序增删 mods/ 文件后，触发增量重扫并同步到磁盘记录。
  void rebuild();
  [[nodiscard]] bool isInitialized() const { return static_cast<bool>(state); }
  [[nodiscard]] QFuture<void> ready() const;

  // 以下查询均会等待当前扫描完成。
  [[nodiscard]] QList<InstalledModRecord> records() const;
  [[nodiscard]] QSet<QString> modIds() const;
  [[nodiscard]] QList<InstalledModRecord>
  findByModId(const QString &modId) const;
  [[nodiscard]] QList<InstalledModRecord>
  findByProject(const QString &sourceId, const QString &projectId) const;

  // 更新或新增一条模组记录并持久化到 mods.json。
  void upsert(InstalledModRecord record) const;
  // 按文件名移除记录并持久化到 mods.json。
  void removeByFileName(const QString &fileName) const;

private:
  struct Table;
  struct State;
  std::shared_ptr<State> state;
  [[nodiscard]] std::shared_ptr<Table> table() const;
};
