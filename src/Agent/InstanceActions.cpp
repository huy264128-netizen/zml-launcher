#include "GameInstance/InstanceLifecycle.hpp"
#include "GameRunner/RunSessionManager.hpp"
#include "InstanceTools_p.hpp"
#include "HistoryAssistant_p.hpp"
#include <QCoreApplication>
#include <QRegularExpression>
#include <QtConcurrentRun>

namespace zml::agent::detail {
namespace {
namespace lc = zml::lifecycle;
using Review = std::expected<ToolReview, QJsonObject>;

struct Plan {
  Folder folder;
  QString action;
  std::optional<lc::RestorePreview> change;
  maintenance::BackupPtr backup;
  std::optional<maintenance::Metadata> metadata;
  std::shared_ptr<std::atomic_bool> used = std::make_shared<std::atomic_bool>();
};

QString describe(const lc::RestorePreview &change) {
  QStringList lines;
  lines << QCoreApplication::translate("Agent", "来源文件合计 %1 字节").arg(change.bytes());
  // 文件名可能来自不可信的整合包。显示原始相对路径，转义会改写计划行的字符。
  static const QRegularExpression controls(
      QStringLiteral(R"([\p{Cc}\p{Cf}\p{Zl}\p{Zp}])"));
  auto add = [&](const QString &title, const QStringList &names) {
    if (names.isEmpty())
      return;
    lines << QCoreApplication::translate("Agent", "\n%1（%2 项）").arg(title).arg(names.size());
    for (auto name : names) {
      name.replace(controls, QString(QChar::ReplacementCharacter));
      lines << "    " + name;
    }
  };
  add(QCoreApplication::translate("Agent", "将替换"), change.changed());
  add(QCoreApplication::translate("Agent", "将移除"), change.removed());
  add(QCoreApplication::translate("Agent", "将新增"), change.added());
  return lines.join('\n');
}

QJsonObject apply(const Plan &plan, std::stop_token token) {
  auto fail = [](const QString &reason) {
    return QJsonObject{{"status", "failed"}, {"error", reason}};
  };
  const QDir game(plan.folder.path);
  auto lock = InstanceModLock::acquire(game);
  if (!lock || token.stop_requested() || !plan.folder.valid())
    return fail(QCoreApplication::translate("Agent", "操作已取消、实例目录已变化或正被占用。"));
  if (plan.used->exchange(true))
    return fail(QCoreApplication::translate("Agent", "此计划已使用，请重新预览。"));
  QJsonObject result{{"status", "applied"},
                     {"changed", true},
                     {"kind", "instance"},
                     {"action", plan.action}};
  if (!plan.change)
    return maintenance::save(game, plan.backup, *lock, token);
  const auto &change = *plan.change;
  if (plan.metadata && !plan.metadata->valid())
    return fail(QCoreApplication::translate("Agent", "历史标识无效、类型不同或快照已失效。"));
  const auto backup = lc::restore(change, *lock);
  if (!backup) {
    auto error = fail(QCoreApplication::translate("Agent", "无法按预览完成操作。请检查实例是否正在使用、文件是否有变化和磁盘空间是否充足，"
                "再到「首页 → 复制、备份与存档」核对结果。"));
    error["requiresVerification"] = true;
    return error;
  }
  if (plan.action == "restore") {
    const auto impact = maintenance::impact(change);
    result["scope"] = impact["scope"];
    result["byGroup"] = impact["byGroup"];
    result["created"] = change.createsTarget();
    if (!backup->isEmpty())
      result["previousRef"] = change.world().isEmpty()
                                  ? historyRef(!change.configurationOnly(), *backup)
                                  : maintenance::worldRef(*backup);
  } else if (change.createsTarget()) {
    result["newName"] = change.instance();
  }
  result["added"] = change.added().size();
  result["replaced"] = change.changed().size();
  result["removed"] = change.removed().size();
  return result;
}

Review prepare(const Folder &folder, const QJsonObject &args,
               std::stop_token token, QPointer<QObject> service,
               const InstanceServices::Refresh &refresh,
               const maintenance::Bound &state) {
  const QDir game(folder.path);
  const auto action = args["action"].toString();
  auto lock = InstanceModLock::acquire(game);
  if (!lock || token.stop_requested() || !folder.valid())
    return std::unexpected(error(QCoreApplication::translate("Agent", "请先停止游戏或等待实例操作完成。")));
  Plan plan{folder, action, {}, {}, {}};
  QString title, details;
  if (action == "copy") {
    const auto name = args["newName"].toString();
    static const QRegularExpression valid(QStringLiteral(
        R"(\A[\p{L}\p{N}_\[\]-][\p{L}\p{N} ._+()\[\]-]{0,79}\z)"));
    if (args.size() != 2 || !valid.match(name).hasMatch() || sensitive(name))
      return std::unexpected(
          error(QStringLiteral("复制需要一个有效的新实例名称 newName，不能使用路径。")));
    auto preview = lc::previewCopy(game, name, *lock);
    if (!preview)
      return std::unexpected(
          error(QCoreApplication::translate("Agent", "无法复制实例。请检查实例文件，并确认新名称与现有实例、版本或分组均不重名。")));
    title = QCoreApplication::translate("Agent", "复制为独立实例");
    details = QCoreApplication::translate("Agent",
                  "新实例　%1\n%2\n将复制可迁移的游戏数据和存档，保留当前实例的选中状态。账号、"
                  "启动参数、自定义客户端和云同步设置不会复制。")
                  .arg(name, preview->format());
    plan.change = std::move(*preview);
  } else if (action == "restore") {
    auto selected = maintenance::restore(game, args, token, *lock);
    if (!selected) return std::unexpected(selected.error());
    const auto &preview = selected->plan;
    if (preview.added().isEmpty() && preview.removed().isEmpty() && preview.changed().isEmpty())
      return std::unexpected(QJsonObject{{"status", "unchanged"}, {"changed", false}});
    title = !preview.world().isEmpty() ? QCoreApplication::translate("Agent", "恢复单个世界")
            : preview.configurationOnly() ? QCoreApplication::translate("Agent", "回滚配置修订版")
                                          : QCoreApplication::translate("Agent", "恢复实例快照");
    details = maintenance::restoreDetails(*selected, args["from"].toString());
    plan.metadata = std::move(selected->metadata);
    plan.change = std::move(selected->plan);
  } else if (args.size() == 1 &&
             (action == "snapshot" || action == "configuration")) {
    const bool full = action == "snapshot";
    auto backup = maintenance::prepareBackup(game, full, token, *lock);
    if (!backup) return std::unexpected(backup.error());
    plan.backup = std::move(*backup);
    title = full ? QCoreApplication::translate("Agent", "创建实例快照") : QCoreApplication::translate("Agent", "创建配置修订版");
    details = full ? QCoreApplication::translate("Agent", "保存当前实例的运行配置、模组、存档、截图等本机数据，会占"
                     "用磁盘空间。")
                   : QCoreApplication::translate("Agent", "保存版本要求、Java 与 JVM "
                     "设置、模组和相关配置，不包含世界与截图。");
    details += maintenance::backupDetails(plan.backup);
    details += QCoreApplication::translate("Agent", "\n在本机保存，未加密。不会上传文件或改动当前游戏内容。");
  } else {
    return std::unexpected(
        error(QStringLiteral("保存历史只接受 action，复制用 newName，恢复用 from。")));
  }
  if (plan.change)
    details += "\n\n" + describe(*plan.change);
  return ToolReview{
      title, details, QCoreApplication::translate("Agent", "确认%1").arg(title),
      [plan = std::move(plan), service, state,
       refresh](QObject *owner, std::stop_token token, ToolCompletion done) {
        // 已开始的恢复事务会完成提交或回退。对话取消后仍应刷新启动器索引。
        const auto root = QFileInfo(QFileInfo(plan.folder.path).absolutePath())
                              .absolutePath();
        const auto restored = plan.action == "restore"
                                  ? QDir(plan.folder.path).dirName()
                                  : QString{};
        (void)QtConcurrent::run([plan, token, state] {
          return maintenance::execute(state, plan.action, token, [&] { return apply(plan, token); });
        })
            .then(service ? service.data() : owner,
                  [owner = QPointer<QObject>(owner), refresh, root, restored,
                   done = std::move(done),
                   changed = plan.change.has_value()](QJsonObject result) {
                    if (changed && refresh && result["status"] == "applied")
                      refresh(root, restored);
                    if (owner)
                      done(std::move(result));
                  });
      }};
}
} // namespace

void attachInstanceActions(InstanceTarget &target,
                           const InstanceServices &services) {
  auto binding = maintenance::bind(target, services.maintenance, services.instancesChanged);
  if (!binding.state) return;
  target.historyExtensions = std::move(binding.tools);
  target.maintenanceProgress = [state = binding.state] {
    return maintenance::progressText(state);
  };
  target.changeInstance =
      [folder = Folder(target), service = QPointer<QObject>(services.sessions),
       refresh = services.instancesChanged, state = std::move(binding.state)](const auto &args, auto token) {
        return prepare(folder, args, token, service, refresh, state);
      };
}
} // namespace zml::agent::detail
