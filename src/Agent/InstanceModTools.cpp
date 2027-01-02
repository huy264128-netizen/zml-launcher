#include "InstanceModTools_p.hpp"
#include "ModLibrary/ModDependencyAudit.hpp"
#include <QCryptographicHash>
#include <QFile>
#include <QRegularExpression>
#include <QtConcurrentRun>
#include <algorithm>

namespace zml::agent::detail {
namespace {
using mods::Target;
using mods::Preview;
using mods::singleLine;
using mods::indexMatches;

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
    return std::unexpected(error(QCoreApplication::translate("Agent", "模组目录或索引已变化，请在「资源管理 → 模组管理」中刷新。")));
  QList<InstalledModRecord> matches;
  for (const auto &record : records)
    if (record.modIds.contains(id, Qt::CaseInsensitive))
      matches.append(record);
  if (matches.size() != 1)
    return std::unexpected(error(QCoreApplication::translate("Agent", "未找到唯一的模组，请核对 ID 和重复项。")));
  const auto item = matches.first();
  if (!singleLine(item.fileName) || !singleLine(item.displayName) ||
      !singleLine(item.version) || !singleLine(item.modIds.join(", ")))
    return std::unexpected(error(QCoreApplication::translate("Agent", "模组信息无法安全显示，请在「资源管理 → 模组管理」中核对。")));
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
      QCoreApplication::translate("Agent", "此文件包含的模组 ID　%1").arg(item.modIds.join(", ")),
      QCoreApplication::translate("Agent", "当前状态　%1").arg(item.enabled ? QCoreApplication::translate("Agent", "启用") : QCoreApplication::translate("Agent", "禁用"))};
  if (remove)
    lines << (source->isEmpty() ? QCoreApplication::translate("Agent", "会删除此实例的本地 JAR，此操作不能直接撤销。")
                                : QCoreApplication::translate("Agent", "仅移除此实例中的模组链接。如果没有其他实例或文件引用这份模组，"
                                  "共享资源库中的副本也会删除。"));
  else if (enable) {
    lines << QCoreApplication::translate("Agent", "将移到启用目录。下次启动会加载该模组的代码，请只启用可信文件。");
    if (target.loader.isEmpty() || item.loader != target.loader)
      lines << QCoreApplication::translate("Agent", "尚未确认模组是否支持当前加载器，请先检查兼容性。");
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
    if (!checked) return std::unexpected(error(QCoreApplication::translate("Agent", "无法完成本机依赖检查，请在「资源管理 → 模组管理」中重新预览。")));
    audit = std::make_shared<ModDependencyAudit::Report>(std::move(*checked));
    if (!audit->changes.isEmpty()) {
      lines << QCoreApplication::translate("Agent", "有 %1 项依赖关系可能受影响或无法确认，请先核对。").arg(audit->changes.size());
      QStringList affected;
      for (const auto &change : audit->changes) {
        if (singleLine(change.fileName) && !sensitive(change.fileName) && !affected.contains(change.fileName))
          affected << change.fileName;
        if (affected.size() == 6) break;
      }
      if (!affected.isEmpty())
        lines << QCoreApplication::translate("Agent", "涉及文件　%1").arg(affected.join(", "));
      lines << QCoreApplication::translate("Agent", "可取消并前往「资源管理 → 模组管理」查看完整依赖链。");
    }
  }
  return ToolReview{
      title, lines.join('\n'), QCoreApplication::translate("Agent", "确认%1").arg(title),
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
                QCoreApplication::translate("Agent", "实例可能正在使用，或模组文件和记录已发生变化。请重新预览。"));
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
                QCoreApplication::translate("Agent", "模组文件或安装记录未能全部保存。请刷新模组列表，核对实际状态。"));
          return {{"status", "applied"},
                  {"action", action},
                  {"modId", id},
                  {"changed", true}};
        }).then(owner, std::move(done));
      }};
}
} // namespace

void attachModTools(InstanceTarget &instance, ModUpdate::Target target,
                    ModServices services, mods::CheckJars check) {
  target.directoryId = instance.identity;
  if (!target.index.isFor(target.instance))
    return;
  instance.mods = [index = target.index] {
    return index.records(ModScope::All);
  };
  instance.changeMod = [target, protect = services.protection.disable](
                           const QJsonObject &args, std::stop_token token) {
    return localPlan(target, protect, args, token);
  };
  instance.modSources = mods::availableSources();
  instance.modExtensions = mods::attach(instance, target, services,
                                        ModUpdate::reviewSourceMods, check);
}
} // namespace zml::agent::detail
