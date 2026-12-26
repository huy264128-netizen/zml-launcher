#include "InstanceModTools_p.hpp"
#include "InstanceTools_p.hpp"
#include "ModSource/ModrinthSource.hpp"
#include "ModLibrary/ModDependencyAudit.hpp"
#include "ModUpdate/UpdateOperation.hpp"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QEventLoop>
#include <QFile>
#include <QFutureWatcher>
#include <QJsonArray>
#include <QRegularExpression>
#include <QThread>
#include <QTimer>
#include <QtConcurrentRun>
#include <algorithm>

namespace zml::agent::detail {
namespace {
using Target = ModUpdate::Target;
using Preview = std::expected<ToolReview, QJsonObject>;

bool validId(const QString &id) {
  static const QRegularExpression pattern(R"(\A[A-Za-z0-9_-]{1,32}\z)");
  return pattern.match(id).hasMatch() && !sensitive(id);
}

bool singleLine(const QString &value) {
  static const QRegularExpression control(
      QStringLiteral(R"([\p{Cc}\p{Cf}\x{2028}\x{2029}])"));
  return value.size() <= 256 && !value.contains(control);
}

// 网络对象和事件循环在同一个工具线程中构造。取消时不等待网络超时。
template <class T>
std::expected<T, ModSourceError>
waitFor(QFuture<std::expected<T, ModSourceError>> request,
        std::stop_token token) {
  QEventLoop loop;
  QFutureWatcher<std::expected<T, ModSourceError>> watcher;
  QTimer timer;
  QObject::connect(&timer, &QTimer::timeout, &loop, [&] {
    if (token.stop_requested())
      loop.quit();
  });
  QObject::connect(&watcher, &QFutureWatcherBase::finished, &loop,
                   &QEventLoop::quit);
  watcher.setFuture(request);
  timer.start(100);
  if (!request.isFinished() && !token.stop_requested())
    loop.exec();
  if (token.stop_requested() || !request.isFinished() || request.isCanceled() ||
      !request.resultCount())
    return std::unexpected(
        ModSourceError{ModSourceError::Code::Network, QCoreApplication::translate("Agent", "来源查询已中断。")});
  return request.result();
}

QJsonObject catalog(const Target &target, const QJsonObject &args,
                    std::stop_token token) {
  const auto query = args["query"].toString().trimmed();
  const auto project = args["projectId"].toString();
  const auto cursor = args["cursor"].toString();
  static const QRegularExpression keyword(
      QStringLiteral(R"(\A[\p{L}\d][\p{L}\d_ .+-]{0,47}\z)"));
  static const QRegularExpression page(R"(\A[0-9]{0,6}\z)");
  if (args.contains("query") == args.contains("projectId") ||
      (args.contains("query") &&
       (!keyword.match(query).hasMatch() || sensitive(query))) ||
      (args.contains("projectId") && !validId(project)) ||
      !page.match(cursor).hasMatch())
    return error(QStringLiteral("只可提供公开模组名或有效项目 ID，分页使用 nextCursor。"));
  ModrinthSource api;
  if (token.stop_requested())
    return error(QCoreApplication::translate("Agent", "已取消查询。"));
  const ModFilter filter{target.spec.minecraftVersion, target.loader};
  QJsonArray rows;
  QString next;
  if (!query.isEmpty()) {
    const auto result = waitFor(api.search({query, filter, cursor}), token);
    if (!result)
      return error(QCoreApplication::translate("Agent", "无法搜索 Modrinth，请稍后重试。"));
    next = result->nextCursor;
    for (const auto &row : result->projects) {
      if (row.kind != ResourceKind::Mod || row.ref.sourceId != "modrinth" ||
          !validId(row.ref.projectId))
        continue;
      rows.append(QJsonObject{{"name", publicLabel(row.name)},
                              {"projectId", row.ref.projectId}});
    }
  } else {
    const auto result = waitFor(
        api.getModInfo({{"modrinth", project, {}}, filter, cursor}), token);
    if (!result || result->project.kind != ResourceKind::Mod ||
        result->project.ref.sourceId != "modrinth" ||
        result->project.ref.projectId != project)
      return error(QCoreApplication::translate("Agent", "未找到匹配项目，或来源查询失败。"));
    next = result->nextCursor;
    for (const auto &release : result->releases) {
      if (!release.minecraftVersions.contains(filter.minecraftVersion) ||
          !release.loaders.contains(filter.loader) ||
          !validId(release.releaseId))
        continue;
      using Channel = ModRelease::Channel;
      const auto channel = release.channel == Channel::Stable  ? "stable"
                           : release.channel == Channel::Beta  ? "beta"
                           : release.channel == Channel::Alpha ? "alpha"
                                                               : "unknown";
      rows.append(QJsonObject{{"version", publicLabel(release.version)},
                              {"releaseId", release.releaseId},
                              {"projectId", project},
                              {"channel", channel}});
    }
  }
  QJsonObject out{{"source", "modrinth"},
                  {"minecraft", filter.minecraftVersion},
                  {"loader", filter.loader},
                  {project.isEmpty() ? "projects" : "releases", rows}};
  if (!next.isEmpty() && page.match(next).hasMatch())
    out["nextCursor"] = next;
  return out;
}

QJsonObject failure(const QString &message) {
  return {{"status", "failed"}, {"error", message}};
}

QByteArray contentId(const Target &target, const InstalledModRecord &record,
                     std::stop_token token) {
  QFile file(instanceModDirectory(target.instance, record.enabled)
                 .filePath(record.fileName));
  if (!file.open(QIODevice::ReadOnly))
    return {};
  QCryptographicHash hash(QCryptographicHash::Sha512);
  while (!file.atEnd()) {
    if (token.stop_requested())
      return {};
    const auto chunk = file.read(256 * 1024);
    if (chunk.isEmpty() || file.error() != QFile::NoError)
      return {};
    hash.addData(chunk);
  }
  return hash.result().toHex();
}

bool indexMatches(const Target &target,
                  const QList<InstalledModRecord> &records) {
  if (!ModUpdate::checkTarget(target) ||
      records != target.index.records(ModScope::All))
    return false;
  for (bool enabled : {true, false}) {
    const auto dir = instanceModDirectory(target.instance, enabled);
    QMap<QString, const InstalledModRecord *> expected;
    for (const auto &record : records)
      if (record.enabled == enabled)
        expected.insert(record.fileName, &record);
    for (const auto &entry :
         dir.entryInfoList(QDir::Files | QDir::Hidden | QDir::System |
                           QDir::NoDotAndDotDot)) {
      if (!entry.fileName().endsWith(".jar", Qt::CaseInsensitive))
        continue;
      const auto *record = expected.take(entry.fileName());
      if (!record || !record->identity || entry.isSymLink() ||
          entry.isJunction() || !entry.isFile() ||
          entry.size() != record->fileSize ||
          entry.lastModified().toMSecsSinceEpoch() != record->lastModifiedMs ||
          regularFileIdentity(entry.filesystemFilePath()) != *record->identity)
        return false;
    }
    if (!expected.isEmpty())
      return false;
  }
  return true;
}

Preview localPlan(const Target &target, const ModWriteGuard &protect, const QJsonObject &args,
                  std::stop_token token) {
  const auto action = args["action"].toString();
  const auto id = args["modId"].toString().toLower();
  static const QRegularExpression pattern(R"(\A[a-z0-9_.-]{1,96}\z)");
  if (args.size() != 2 || !pattern.match(id).hasMatch() || sensitive(id) ||
      (action != "enable" && action != "disable" && action != "uninstall"))
    return std::unexpected(error(QStringLiteral("本地操作需要一个准确的 modId。")));
  InstanceModManager manager(target.instance, target.library(), target.index,
                             target.loader);
  const auto reservation = InstanceModLock::acquire(target.instance);
  if (!reservation || !manager.reserve(*reservation))
    return std::unexpected(error(QCoreApplication::translate("Agent", "实例正在运行、被占用或不可用。")));
  const auto records = target.index.records(ModScope::All);
  if (!indexMatches(target, records))
    return std::unexpected(error(QCoreApplication::translate("Agent", "模组目录或索引已变化，请在首页「模组管理」中刷新。")));
  QList<InstalledModRecord> matches;
  for (const auto &record : records)
    if (record.modIds.contains(id, Qt::CaseInsensitive))
      matches.append(record);
  if (matches.size() != 1)
    return std::unexpected(error(QCoreApplication::translate("Agent", "未找到唯一的模组，请核对 ID 和重复项。")));
  const auto item = matches.first();
  if (!singleLine(item.fileName) || !singleLine(item.displayName) ||
      !singleLine(item.version) || !singleLine(item.modIds.join(", ")))
    return std::unexpected(error(QCoreApplication::translate("Agent", "模组信息无法安全显示，请在首页「模组管理」中核对。")));
  const bool remove = action == "uninstall", enable = action == "enable";
  if (!remove && item.enabled == enable)
    return std::unexpected(QJsonObject{{"status", "unchanged"},
                                       {"changed", false},
                                       {"enabled", item.enabled}});
  const auto source = manager.verify(item);
  if (!source)
    return std::unexpected(error(QCoreApplication::translate("Agent", "模组文件已变化，请刷新后重试。")));
  auto digest = contentId(target, item, token);
  if (digest.isEmpty() || token.stop_requested())
    return std::unexpected(error(QCoreApplication::translate("Agent", "无法核对该文件或已取消。")));
  if (!remove &&
      instanceModDirectory(target.instance, enable).exists(item.fileName))
    return std::unexpected(error(QCoreApplication::translate("Agent", "目标目录已有同名文件。")));
  if (enable) {
    for (const auto &other : records)
      if (other.enabled)
        for (const auto &provided : item.modIds)
          if (other.modIds.contains(provided, Qt::CaseInsensitive))
            return std::unexpected(
                error(QCoreApplication::translate("Agent", "已启用的模组中存在相同 ID，请先处理重复项。")));
  }
  const auto title = remove   ? QCoreApplication::translate("Agent", "卸载模组")
                     : enable ? QCoreApplication::translate("Agent", "启用模组")
                              : QCoreApplication::translate("Agent", "禁用模组");
  QStringList lines{
      QCoreApplication::translate("Agent", "文件　%1").arg(item.fileName),
      QCoreApplication::translate("Agent", "模组　%1　%2").arg(item.displayName, item.version),
      QCoreApplication::translate("Agent", "此文件提供　%1").arg(item.modIds.join(", ")),
      QCoreApplication::translate("Agent", "当前状态　%1").arg(item.enabled ? QCoreApplication::translate("Agent", "启用") : QCoreApplication::translate("Agent", "禁用"))};
  if (remove)
    lines << (source->isEmpty() ? QCoreApplication::translate("Agent", "会删除此实例的本地 JAR，此操作不能直接撤销。")
                                : QCoreApplication::translate("Agent", "只移除此实例的链接。最后一个引用消失时，启动"
                                  "器会回收共享库副本。"));
  else if (enable) {
    lines << QCoreApplication::translate("Agent", "将移到启用目录。下次启动会加载该模组的代码，请只启用可信文件。");
    if (target.loader.isEmpty() || item.loader != target.loader)
      lines << QCoreApplication::translate("Agent", "加载器未确认匹配，请检查兼容性。");
  } else
    lines << QCoreApplication::translate("Agent", "将移到禁用目录。依赖此模组的其他模组可能无法加载。");
  // 在已有的用户确认卡中展示本机检查结果。不会向模型或平台发送文件名和依赖关系。
  std::shared_ptr<const ModDependencyAudit::Report> audit;
  if (item.enabled || enable) {
    using Action = InstanceModManager::Action;
    const auto operation = remove ? Action::Uninstall : enable ? Action::Enable : Action::Disable;
    const auto list = manager.list();
    const auto selected = std::ranges::find(list, item, &InstalledModInfo::record);
    if (selected == list.end()) return std::unexpected(error(QCoreApplication::translate("Agent", "模组记录已变化，请重新检查。")));
    auto checked = ModDependencyAudit::inspect(manager, operation, {*selected},
                                               target.index.trustedReleases(), token, *reservation);
    if (!checked) return std::unexpected(error(QCoreApplication::translate("Agent", "无法完成本机依赖检查，请在首页「模组管理」中重新预览。")));
    audit = std::make_shared<ModDependencyAudit::Report>(std::move(*checked));
    if (!audit->changes.isEmpty()) {
      lines << QCoreApplication::translate("Agent", "有 %1 项依赖影响或未确认项，请先核对。").arg(audit->changes.size());
      QStringList affected;
      for (const auto &change : audit->changes) {
        if (singleLine(change.fileName) && !sensitive(change.fileName) && !affected.contains(change.fileName))
          affected << change.fileName;
        if (affected.size() == 6) break;
      }
      if (!affected.isEmpty())
        lines << QCoreApplication::translate("Agent", "涉及文件　%1").arg(affected.join(", "));
      lines << QCoreApplication::translate("Agent", "可取消并前往首页「模组管理」查看完整依赖链。");
    }
  }
  return ToolReview{
      title, lines.join('\n'), QCoreApplication::translate("Agent", "确认") + title,
      [target, item, records, digest, enable, remove, action, protect, audit,
       id](QObject *owner, std::stop_token token, ToolCompletion done) {
        (void)QtConcurrent::run([=]() -> QJsonObject {
          InstanceModManager worker(target.instance, target.library(),
                                    target.index, target.loader);
          auto held = InstanceModLock::acquire(target.instance);
          if (!held || !worker.reserve(*held) || !indexMatches(target, records) ||
              !worker.verify(item) || (audit && !audit->stillCurrent(worker.list())) ||
              contentId(target, item, token) != digest ||
              token.stop_requested())
            return failure(
                QCoreApplication::translate("Agent", "实例、索引或文件内容已变化，或实例正被占用。请重新预览。"));
          if (!enable && protect) {
            auto flag = std::make_shared<std::atomic_bool>(false);
            std::stop_callback callback(token, [flag] { flag->store(true); });
            if (!protect(target.instance, *held, flag) || token.stop_requested())
              return failure(QCoreApplication::translate("Agent", "自动快照未完成或操作已取消，未修改模组。"));
          }
          const ModFile expected{item.fileName,
                                 item.fileSize,
                                 {{"sha512", QString::fromLatin1(digest)}}};
          const auto changed = remove
                                   ? worker.uninstall(item)
                                   : worker.setEnabled(item, enable, &expected);
          if (!changed)
            return failure(
                QCoreApplication::translate("Agent", "文件操作或索引保存失败，请刷新模组列表核对实际状态。"));
          return {{"status", "applied"},
                  {"action", action},
                  {"modId", id},
                  {"changed", true}};
        }).then(owner, std::move(done));
      }};
}

struct CancelOperation {
  ModUpdate::Cancellation flag = std::make_shared<std::atomic_bool>(false);
  std::stop_callback<std::function<void()>> callback;
  explicit CancelOperation(std::stop_token token)
      : callback(token, [cancel = flag] { cancel->store(true); }) {}
};

Preview onlinePlan(const Target &target, const ModServices &services,
                   QPointer<DownloadManager> manager, const QJsonObject &args,
                   std::stop_token token) {
  const auto action = args["action"].toString();
  const auto project = args["projectId"].toString();
  const auto release = args["releaseId"].toString();
  const bool install = action == "install";
  if (!services.downloads || !validId(project) || !validId(release) ||
      args.size() != 3 || (!install && action != "update") ||
      target.loader.isEmpty() || target.spec.minecraftVersion.isEmpty())
    return std::unexpected(
        error(QCoreApplication::translate("Agent", "需要可用的下载服务、加载器、准确的 Modrinth 项目和发布 ID。")));
  if (!indexMatches(target, target.index.records(ModScope::All)))
    return std::unexpected(error(QCoreApplication::translate("Agent", "实例或模组索引已变化，请刷新后重试。")));
  ModrinthSource api;
  CancelOperation cancel(token);
  ModUpdate::Source source;
  source.id = "modrinth";
  source.cancelled = cancel.flag;
  int remaining = 256;
  source.lookup =
      [&](ModInfoQuery query) -> std::expected<ModInfo, ModSourceError> {
    if (token.stop_requested() || --remaining < 0 ||
        query.ref.sourceId != "modrinth" ||
        (!query.ref.projectId.isEmpty() && !validId(query.ref.projectId)) ||
        (!query.ref.releaseId.isEmpty() && !validId(query.ref.releaseId)))
      return std::unexpected(ModSourceError{ModSourceError::Code::InvalidQuery,
                                            QCoreApplication::translate("Agent", "无法完成版本检查。")});
    auto info = waitFor(api.getModInfo(std::move(query)), token);
    // 来源名称和版本会进入本地审阅，不能让其中的控制符伪造计划行。
    if (info &&
        (!singleLine(info->project.name) ||
         std::ranges::any_of(info->releases, [](const ModRelease &item) {
           return !singleLine(item.version) || !validId(item.releaseId) ||
                  std::ranges::any_of(item.files,
                                      [](const auto &file) {
                                        return !singleLine(file.fileName);
                                      }) ||
                  (item.dependencies &&
                   std::ranges::any_of(*item.dependencies, [](const auto &dep) {
                     return !singleLine(dep.fileName);
                   }));
         })))
      return std::unexpected(ModSourceError{ModSourceError::Code::InvalidQuery,
                                            QCoreApplication::translate("Agent", "来源信息无法安全显示。")});
    return info;
  };
  auto checked =
      ModUpdate::checkMods(target, source, ModRelease::Channel::Alpha,
                           ModUpdate::IndexMode::Snapshot);
  if (!checked.errors.isEmpty() || token.stop_requested())
    return std::unexpected(error(
        QCoreApplication::translate("Agent", "无法核对已安装版本、来源或实例状态。请在首页「模组管理」中刷新并检查更新。")));
  QMap<QString, QString> selection;
  std::optional<ModRef> addition;
  if (install) {
    addition = ModRef{"modrinth", project, release};
  } else {
    for (const auto &candidate : checked.projects)
      if (candidate.project.projectId == project)
        selection.insert(candidate.fileName, release);
    if (selection.size() != 1)
      return std::unexpected(error(QCoreApplication::translate("Agent", "未找到唯一的已启用、可单独更新的来源项目。"
                                   "整合包管理的文件须从整合包更新。")));
  }
  // 用户可以指定预发布版，未固定版本的必需前置只自动选择稳定版。
  checked.channel = ModRelease::Channel::Stable;
  const auto plan = ModUpdate::planMods(checked, selection, source, addition);
  if (!ModUpdate::executable(plan) || token.stop_requested())
    return std::unexpected(error(QCoreApplication::translate("Agent", "无法生成可执行计划，请核对指定发布是否兼容、"
                                 "确实更新、依赖是否冲突或已安装。")));
  const auto title = install ? QCoreApplication::translate("Agent", "安装模组及必需前置")
                             : QCoreApplication::translate("Agent", "更新模组及必需前置");
  const auto details =
      QCoreApplication::translate("Agent", "Modrinth 项目　%1　发布　%2\nMinecraft %3 · "
                     "%4\n\n%"
                     "5\n\n模组会在下次启动时运行代码。请核对来源和所有依赖。确"
                     "认后将替换上一次模组更新的撤销记录。")
          .arg(project, release, target.spec.minecraftVersion, target.loader,
               ModUpdate::preview(plan));
  return ToolReview{
      title, details, install ? QCoreApplication::translate("Agent", "确认安装") : QCoreApplication::translate("Agent", "确认更新"),
      [plan, manager, added = services.taskAdded, action, project,
       protect = install ? services.protection.install : services.protection.update,
       release](QObject *, std::stop_token token, ToolCompletion done) {
        if (!manager || manager->thread() != QThread::currentThread() ||
            token.stop_requested())
          return done(failure(QCoreApplication::translate("Agent", "下载服务已不可用或操作已取消。")));
        auto cancel = std::make_shared<CancelOperation>(token);
        ModUpdate::apply(
            *manager, plan, added,
            [cancel, done = std::move(done), action, project,
             release](ModUpdate::Result<void> result) {
              if (!result)
                return done(failure(QCoreApplication::translate("Agent", "下载、校验或事务提交失败，请检查实例占用、"
                                    "索引和文件变化。")));
              done({{"status", "applied"},
                    {"action", action},
                    {"source", "modrinth"},
                    {"projectId", project},
                    {"releaseId", release},
                    {"changed", true}});
            },
            cancel->flag, protect);
      }};
}
} // namespace

void attachModTools(InstanceTarget &instance, ModUpdate::Target target,
                    ModServices services) {
  target.directoryId = instance.identity;
  if (!target.index.isFor(target.instance))
    return;
  instance.mods = [index = target.index] {
    return index.records(ModScope::All);
  };
  static const QRegularExpression version(
      R"(\A[A-Za-z0-9][a-zA-Z0-9._+-]{0,63}\z)");
  if (!target.loader.isEmpty() &&
      version.match(target.spec.minecraftVersion).hasMatch() &&
      !sensitive(target.spec.minecraftVersion))
    instance.catalog = [target](const QJsonObject &args,
                                std::stop_token token) {
      return catalog(target, args, token);
    };
  instance.canDownloadMods = instance.catalog && services.downloads;
  instance.changeMod =
      [target, services,
       manager = QPointer<DownloadManager>(services.downloads),
       online = instance.canDownloadMods](const QJsonObject &args,
                                          std::stop_token token) -> Preview {
    const auto action = args["action"].toString();
    if (online && (action == "update" || action == "install"))
      return onlinePlan(target, services, manager, args, token);
    return localPlan(target, services.protection.disable, args, token);
  };
}
} // namespace zml::agent::detail
