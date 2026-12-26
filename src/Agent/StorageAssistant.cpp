#include "DownloadAssistant_p.hpp"
#include "TransferScope_p.hpp"

#include <QCoreApplication>
#include <QJsonArray>
#include <QThread>
#include <QtConcurrentRun>
#include <algorithm>
#include <array>

namespace zml::agent::detail {
namespace {
using storage::Kind;
using storage::State;
using transfers::Scope;

constexpr std::array kinds{Kind::ModLibrary, Kind::ManagedVersion,
                           Kind::SnapshotObject, Kind::Download,
                           Kind::CloudHistory};

QString label(Kind kind) {
  switch (kind) {
  case Kind::ModLibrary:
    return "library";
  case Kind::ManagedVersion:
    return "managedVersion";
  case Kind::SnapshotObject:
    return "snapshot";
  case Kind::Download:
    return "temporaryDownload";
  case Kind::CloudHistory:
    return "localSync";
  }
  return {};
}

QJsonObject unavailable() {
  return error(QCoreApplication::translate(
      "Agent", "无法安全核对本次存储扫描，或目录和任务已变化。请在「设置 → "
               "存储与备份」重新扫描。"));
}

// 容量与引用只取当前实例所在游戏根。其他配置根仅做列表与嵌套检查，绝不遍历。
// 不能把根内的另一个配置根当作普通子目录，也不沿用根外的安装器临时工作区。
bool allowed(const StorageInput &input, const Scope &scope) {
  if (!input.request.readReferences ||
      !input.request.roots.contains(scope.root))
    return false;
  const auto key =
      scope.root.normalized(QString::NormalizationForm_C).toCaseFolded();
  for (const auto &path : input.request.roots) {
    if (path == scope.root)
      continue;
    if (!QDir::isAbsolutePath(path) || QDir::cleanPath(path) != path ||
        path.contains(QChar::Null) || path.endsWith('/'))
      return false;
    const auto other =
        path.normalized(QString::NormalizationForm_C).toCaseFolded();
    if (other == key || key.startsWith(other + '/') ||
        other.startsWith(key + '/'))
      return false;
  }
  return true;
}

std::optional<StorageInput> snapshot(const StorageSource &source) {
  try {
    return source();
  } catch (...) {
    return {};
  }
}

QJsonObject estimate(const storage::Estimate &value) {
  return {{"items", value.items},
          {"files", value.files},
          {"logicalBytes", value.logicalBytes},
          {"allocatedBytes", value.allocatedBytes}};
}

struct Group {
  qint64 entries = 0, files = 0, logical = 0, allocated = 0;
  int referenced = 0, uncertain = 0, reportOnly = 0;
};

QJsonObject summarize(const storage::Report &report, const QJsonObject &args,
                      bool idle, bool supported,
                      const storage::Cancel &cancel) {
  const auto &usage = report.total;
  const bool verified = idle && supported && report.warnings.isEmpty();
  const auto filter = args["kind"].toString();
  const int offset = args["offset"].toInt();
  QMap<Kind, Group> groups;
  QJsonArray rows;
  int matches = 0;
  // 无法取得完整引用、活动锁或下载尚未结束时不列候选。路径、原因原文、原始警告仅留本机。
  for (const auto &item : report.items) {
    if (cancel->load())
      return QJsonObject{};
    auto &group = groups[item.kind];
    ++group.entries;
    group.files += item.files;
    group.logical += item.logicalBytes;
    group.allocated += item.allocatedBytes;
    switch (item.state) {
    case State::Referenced:
      ++group.referenced;
      break;
    case State::ReportOnly:
      ++group.reportOnly;
      break;
    case State::Uncertain:
      ++group.uncertain;
      break;
    case State::Eligible:
      if (!verified || item.kind == Kind::CloudHistory) {
        ++group.uncertain;
        break;
      }
      if (!filter.isEmpty() && filter != label(item.kind))
        break;
      if (matches++ >= offset && rows.size() < 16)
        rows.append(QJsonObject{{"kind", label(item.kind)},
                                {"files", item.files},
                                {"logicalBytes", item.logicalBytes},
                                {"allocatedBytes", item.allocatedBytes}});
      break;
    }
  }
  QJsonObject breakdown;
  QSet<Kind> selection;
  for (const auto kind : kinds) {
    const auto group = groups.value(kind);
    const bool eligible = verified && kind != Kind::CloudHistory;
    if (eligible)
      selection.insert(kind);
    // 按条目相加可能重复计入硬链接。只有整个游戏根的 Usage
    // 是按文件身份去重的用量。
    breakdown[label(kind)] =
        QJsonObject{{"entries", group.entries},
                    {"files", group.files},
                    {"entryLogicalBytes", group.logical},
                    {"entryAllocatedBytes", group.allocated},
                    {"referenced", group.referenced},
                    {"uncertain", group.uncertain},
                    {"reportOnly", group.reportOnly},
                    {"candidates", estimate(eligible ? report.estimate({kind})
                                                     : storage::Estimate{})}};
  }
  QJsonObject result{
      {"scope", "instanceGameRoot"},
      {"previewOnly", true},
      {"changed", false},
      {"warningCount", report.warnings.size()},
      {"busy", !idle},
      {"estimateAvailable", verified},
      {"byKind", breakdown},
      {"usage", QJsonObject{{"paths", usage.paths},
                            {"uniqueFiles", usage.uniqueFiles},
                            {"pathBytes", usage.pathBytes},
                            {"logicalBytes", usage.logicalBytes},
                            {"allocatedBytes", usage.allocatedBytes},
                            {"hardLinkSavingsBytes", usage.hardLinkSavings},
                            {"reusableObjects", usage.reusableObjects},
                            {"reusableBytes", usage.reusableBytes},
                            {"snapshotReuseBytes", usage.snapshotReuseBytes}}},
      {"candidates", estimate(report.estimate(selection))},
      {"matches", matches},
      {"items", rows}};
  if (offset + rows.size() < matches)
    result["nextOffset"] = offset + rows.size();
  return result;
}

QJsonObject scan(StorageInput input, const Scope &scope,
                 const QJsonObject &args, const storage::Cancel &cancel) {
  if (cancel->load() || !scope.valid())
    return QJsonObject{};
  auto &request = input.request;
  request.roots = {scope.root};
  request.installerWorkspaces.clear();
  // 同一份引用参与扫描。扫描结束再经协调器核对一次，拒绝过期的保留策略或任务状态。
  const auto read = std::move(request.readReferences);
  const auto refs = read(scope.root);
  if (!refs || cancel->load())
    return QJsonObject{};
  request.readReferences =
      [root = scope.root,
       refs](const QString &current) -> storage::Result<storage::References> {
    if (root != current)
      return std::unexpected(QString{});
    return refs;
  };
  const auto preview = storage::preview(request, cancel);
  if (!preview || cancel->load() || !scope.valid() || read(scope.root) != refs)
    return QJsonObject{};
  return summarize(preview->report(), args, input.idle, bool(request.reserve),
                   cancel);
}
} // namespace

ToolSpec storagePreview(const InstanceTarget &target, StorageSource source) {
  const auto scope = Scope::from(target);
  return {
      "storage_preview",
      QCoreApplication::translate("Agent", "预览共享存储"),
      QStringLiteral(
          "只读检查本实例所属游戏目录的共享库、托管版本、快照、下载临时文件和本"
          "地同步副本。"
          "usage 为该游戏根去重用量，byKind 的 entry "
          "字节数按条目相加，可能重复计入硬链接。"
          "candidates 为估算，非实际释放量。estimateAvailable=false "
          "时无法核实，不能断言没有候选。"
          "items 仅列匿名候选，每页 16 "
          "项。没有删除工具，清理请用户在设置的存储与备份页重新扫描并确认。"),
      QCoreApplication::translate(
          "Agent", "检查共享资源库占用，预估可能清理的空间，保留所有文件。"),
      {{"kind", QStringLiteral("只筛选候选明细，汇总仍覆盖整个游戏根"),
        ChoiceField{
            {"library", "managedVersion", "snapshot", "temporaryDownload"}}},
       offsetField()},
      {},
      {},
      [scope,
       source = std::move(source)](QObject *owner, const QJsonObject &args,
                                   std::stop_token token, ToolCompletion done) {
        if (!owner || !scope || !source || token.stop_requested() ||
            !scope->valid() || owner->thread() != QThread::currentThread() ||
            !QCoreApplication::instance() ||
            QCoreApplication::instance()->thread() != QThread::currentThread())
          return done(unavailable());
        const auto input = snapshot(source);
        if (!input || !allowed(*input, *scope))
          return done(unavailable());
        const auto cancel = std::make_shared<std::atomic_bool>(false);
        const auto destroyed = QObject::connect(
            owner, &QObject::destroyed, [cancel] { cancel->store(true); });
        (void)QtConcurrent::run(
            [input = *input, scope = *scope, token, args, cancel] {
              std::stop_callback stop(token, [cancel] { cancel->store(true); });
              try {
                return scan(input, scope, args, cancel);
              } catch (...) {
                return QJsonObject{};
              }
            })
            .then(owner, [scope = *scope, input = *input, token, source,
                          destroyed,
                          done = std::move(done)](QJsonObject result) {
              QObject::disconnect(destroyed);
              if (token.stop_requested())
                return;
              const auto current = snapshot(source);
              // 工作线程失败时只返回空对象，由界面线程统一生成脱敏提示。
              if (result.isEmpty() || !current || !scope.valid() ||
                  !allowed(*current, scope) ||
                  current->revision != input.revision ||
                  current->idle != input.idle ||
                  current->request.roots != input.request.roots ||
                  bool(current->request.reserve) != bool(input.request.reserve))
                return done(unavailable());
              done(std::move(result));
            });
      }};
}
} // namespace zml::agent::detail
