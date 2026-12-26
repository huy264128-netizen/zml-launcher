#pragma once

#include <QByteArray>
#include <QDir>
#include <QJsonObject>
#include <QList>
#include <QSet>
#include <expected>
#include <memory>
#include <stop_token>
#include <utility>

// 只读实例快照。preview 和 write 在后台执行，预览成功后不持有实例锁。
// 仅显式选择在线模式才向官方 API 发送摘要和项目 ID。不下载或打包 JAR。
class PackExport {
public:
  enum class Lookup { Offline, Modrinth, IncludeUnknown };
  struct File {
    QString path;
    QString projectId;
    QString releaseId;
    QString version;
    QJsonObject entry; // 清单 files 中的原始条目
  };
  struct Issue {
    QString path;
    QString reason;
    bool operator==(const Issue &) const = default;
  };
  struct Override {
    QString path; // 相对实例目录，写入 overrides/<path>
    QByteArray utf8;
    bool operator==(const Override &) const = default;
  };
  struct Selection {
    QString name;
    QString versionId;
    QSet<QString> overrides; // 仅可从本次预览的 candidates 中选取
    bool allowIncomplete = false;
  };

  [[nodiscard]] static std::expected<PackExport, QString>
  preview(const QDir &game, Lookup lookup = Lookup::Offline, std::stop_token cancel = {});

  [[nodiscard]] const QJsonObject &dependencies() const;
  [[nodiscard]] const QList<File> &files() const;
  [[nodiscard]] const QList<Issue> &unresolved() const;
  [[nodiscard]] const QList<Issue> &excluded() const;
  [[nodiscard]] const QList<Override> &candidates() const;
  [[nodiscard]] QString manualChecklist() const;

  // 未解析项使用标准 name / summary 标出不完整，清单中不记录私人路径或原因。
  [[nodiscard]] std::expected<QJsonObject, QString> manifest(const QString &name,
                                                             const QString &versionId) const;

  // 仅创建新文件。重新核对本地快照，无需再次联网。
  [[nodiscard]] std::expected<void, QString> write(const Selection &selection, const QString &absolutePath,
                                                   std::stop_token cancel = {}) const;

private:
  struct Plan;
  explicit PackExport(std::shared_ptr<const Plan> plan) : plan(std::move(plan)) {}
  std::shared_ptr<const Plan> plan;
};
