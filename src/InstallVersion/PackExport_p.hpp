#pragma once

#include "File/HardLink.hpp"
#include "InstallVersion/PackExport.hpp"
#include <QCoreApplication>
#include <QMap>

namespace zml::packexport {
template <class T> using Result = std::expected<T, QString>;
inline auto cancelled() { return std::unexpected(QCoreApplication::translate("InstallVersion", "已取消导出操作。")); }

struct Artifact {
  QString path;
  QString sha1;
  QString sha512;
  qint64 size = 0;
  QString project;
  QString release;
  bool known = false;
  bool operator==(const Artifact &) const = default;
};

struct Snapshot {
  FileIdentity identity{};
  QJsonObject dependencies;
  QList<Artifact> artifacts;
  QList<PackExport::Issue> unresolved;
  QList<PackExport::Issue> excluded;
  QList<PackExport::Override> candidates;
  bool operator==(const Snapshot &) const = default;
};

// 调用方持有 InstanceModLock；仅解析本地来源线索，不能用它构造下载链接。
Result<Snapshot> scan(const QDir &game, std::stop_token cancel);
Result<QList<PackExport::File>> resolve(const Snapshot &snapshot, PackExport::Lookup lookup,
                                        QList<PackExport::Issue> &unresolved, std::stop_token cancel);

#ifdef ZML_PACK_EXPORT_TESTS
// 测试构建仅允许连接环回 fixture，未设置端口时不发出请求。
void setFixturePort(quint16 port);
#endif
} // namespace zml::packexport
