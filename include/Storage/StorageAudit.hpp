#pragma once

#include <QJsonObject>
#include <QMap>
#include <QSet>
#include <QStringList>
#include <atomic>
#include <expected>
#include <functional>
#include <memory>
#include <utility>

namespace zml::storage {
template <typename T> using Result = std::expected<T, QString>;
using Cancel = std::shared_ptr<std::atomic_bool>;

enum class Kind { ManagedVersion, ModLibrary, SnapshotObject, Download, CloudHistory };
enum class State { Eligible, Referenced, Uncertain, ReportOnly };
enum class Confirmation { Cancel, DeletePermanently };

struct Usage {
  qint64 paths = 0;
  qint64 uniqueFiles = 0;
  qint64 pathBytes = 0;       // 按文件名累计，含重复目录项
  qint64 logicalBytes = 0;    // 按文件身份去重
  qint64 allocatedBytes = 0;  // 同一文件的物理块只加一次
  qint64 hardLinkSavings = 0; // 假设每个额外目录项改用同等分配量的副本
  qint64 reusableObjects = 0;
  qint64 reusableBytes = 0;
  qint64 snapshotReuseBytes = 0; // 多个恢复点对同一内容对象的额外逻辑引用
};

struct Item {
  Kind kind;
  State state;
  QString root;
  QString path;
  QString reason;
  qint64 files = 0;
  qint64 logicalBytes = 0;
  qint64 allocatedBytes = 0;
};

struct Estimate {
  qsizetype items = 0;
  qint64 files = 0;
  qint64 logicalBytes = 0;
  qint64 allocatedBytes = 0;
};

struct Report {
  Usage total;
  QMap<QString, Usage> byRoot;
  QList<Item> items;
  QStringList warnings;
  [[nodiscard]] Estimate estimate(const QSet<Kind> &selection) const;
};

// 外部模块只能增加保留项。无法完整读取其清单时须返回 unexpected。
// 除 releasedDownloads 的绝对路径外，路径都相对当前游戏根。
struct References {
  QStringList retainedPaths;
  QList<QJsonObject> versionRequirements;
  QStringList libraryEntries;
  QStringList snapshotHashes;
  QStringList coveredMetadata;                 // 已完整解释的外部保留/回收站目录或清单
  QMap<QString, QByteArray> releasedDownloads; // 已终止且放弃续传的暂存文件 → SHA-256 小写十六进制
  bool operator==(const References &) const = default;
};

struct Request {
  QStringList roots; // 全部已配置游戏根的绝对路径
  // 安装器明确登记的 zml-install-XXXXXX 绝对目录 → 所属游戏根。绝不枚举系统临时区。
  QMap<QString, QString> installerWorkspaces;
  // 后台同步回调。每次重新读取磁盘，不捕获 GUI、账号或非线程安全对象。
  std::function<Result<References>(const QString &root)> readReferences;
  // 回收前阻止新任务并检查活动租约。成功令牌持有至提交或回退结束。
  using Lease = std::shared_ptr<const void>;
  std::function<Result<Lease>(const QStringList &roots)> reserve;
};

namespace detail {
struct Plan;
}

// 只读预览。提交接口不接受外部传来的删除路径。
class Preview {
public:
  [[nodiscard]] const Report &report() const;

private:
  explicit Preview(std::shared_ptr<const detail::Plan> data) : plan(std::move(data)) {}
  std::shared_ptr<const detail::Plan> plan;
  friend Result<Preview> preview(const Request &, Cancel);
  friend Result<Estimate> reclaim(const Preview &, const QSet<Kind> &, Confirmation, Cancel);
};

// 同步本机 I/O，调用方应在后台执行。预览不创建目录、改写配置或访问云端。
[[nodiscard]] Result<Preview> preview(const Request &request, Cancel cancel = {});
[[nodiscard]] Result<Estimate> reclaim(const Preview &preview, const QSet<Kind> &selection,
                                       Confirmation confirmation, Cancel cancel = {});
} // namespace zml::storage
