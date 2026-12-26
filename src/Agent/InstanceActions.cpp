#include "GameInstance/InstanceLifecycle.hpp"
#include "GameRunner/RunSessionManager.hpp"
#include "InstanceTools_p.hpp"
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
};

// 只从当前实例的历史索引反查，不把模型参数拼成路径，也不允许回退到 ZIP 导入。
std::optional<lc::Snapshot> findSnapshot(const QDir &game, const QString &ref) {
  const bool full = ref.startsWith('s');
  if (ref.size() != 21 || (!full && !ref.startsWith('v')))
    return {};
  const auto history =
      full ? lc::snapshots(game) : lc::configurationVersions(game);
  if (history)
    for (const auto &item : *history)
      if (item.world.isEmpty() && item.error.isEmpty() &&
          historyRef(full, item.path) == ref && QFileInfo(item.path).isDir())
        return item;
  return {};
}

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
  QJsonObject result{{"status", "applied"},
                     {"changed", true},
                     {"kind", "instance"},
                     {"action", plan.action}};
  if (!plan.change) {
    const bool full = plan.action == "snapshot";
    const auto path =
        full
            ? lc::createSnapshot(game, QCoreApplication::translate("Agent", "助手 · 实例快照"), *lock)
            : lc::createConfigurationVersion(game,
                                             QCoreApplication::translate("Agent", "助手 · 配置修订版"),
                                             lc::SnapshotSource::Manual, *lock);
    if (!path)
      return fail(
          QCoreApplication::translate("Agent", "保存失败。请检查剩余空间和实例配置，关闭正在运行的游戏，再到「首页 → 复制、备份与存档」查看保存记录。"));
    result["ref"] = historyRef(full, *path);
    return result;
  }
  const auto &change = *plan.change;
  const auto backup = lc::restore(change, *lock);
  if (!backup)
    return fail(QCoreApplication::translate("Agent", "无法按预览完成操作。请检查实例是否正在使用、文件是否有变化和磁盘空间是否充足，"
                "再到「首页 → 复制、备份与存档」核对结果。"));
  if (change.createsTarget())
    result["newName"] = change.instance();
  else if (!backup->isEmpty())
    result["previousRef"] = historyRef(!change.configurationOnly(), *backup);
  result["added"] = change.added().size();
  result["replaced"] = change.changed().size();
  result["removed"] = change.removed().size();
  return result;
}

Review prepare(const Folder &folder, const QJsonObject &args,
               std::stop_token token, QPointer<QObject> service,
               const InstanceServices::Refresh &refresh) {
  const QDir game(folder.path);
  const auto action = args["action"].toString();
  auto lock = InstanceModLock::acquire(game);
  if (!lock || token.stop_requested() || !folder.valid())
    return std::unexpected(error(QCoreApplication::translate("Agent", "请先停止游戏或等待实例操作完成。")));
  Plan plan{folder, action, {}};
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
    const auto ref = args["from"].toString();
    if (args.size() != 2 || !args.contains("from"))
      return std::unexpected(
          error(QStringLiteral("恢复只接受 instance_history 返回的 from 标识。")));
    const auto item = findSnapshot(game, ref);
    if (!item || token.stop_requested())
      return std::unexpected(
          error(QCoreApplication::translate("Agent", "没有找到可用的实例快照或配置修订版，请重新查询本实例的备份记录。")));
    auto preview = lc::previewRestore(game, item->path, *lock);
    if (!preview || preview->createsTarget() ||
        preview->configurationOnly() != ref.startsWith('v'))
      return std::unexpected(
          error(QCoreApplication::translate("Agent", "无法核对恢复范围，请检查快照完整性和当前实例。")));
    if (preview->added().isEmpty() && preview->removed().isEmpty() &&
        preview->changed().isEmpty())
      return std::unexpected(
          QJsonObject{{"status", "unchanged"}, {"changed", false}});
    title = preview->configurationOnly() ? QCoreApplication::translate("Agent", "回滚配置修订版") : QCoreApplication::translate("Agent", "恢复实例快照");
    details =
        QCoreApplication::translate("Agent", "恢复来源　%1　%2\n%3\n将还原模组、Java 和 JVM 设置，"
                       "请只恢复可信的备份。恢复前会自动保存当前状态，可在「首页 → 复制、"
                       "备份与存档」找回。")
            .arg(item->created.toLocalTime().toString("yyyy-MM-dd HH:mm:ss"),
                 ref,
                 preview->configurationOnly()
                     ? QCoreApplication::translate("Agent", "保留当前世界与截图。")
                     : QCoreApplication::translate("Agent", "会替换或移除当前世界、截图及其他纳入快照的文件。"));
    plan.change = std::move(*preview);
  } else if (args.size() == 1 &&
             (action == "snapshot" || action == "configuration")) {
    const bool full = action == "snapshot";
    title = full ? QCoreApplication::translate("Agent", "创建实例快照") : QCoreApplication::translate("Agent", "创建配置修订版");
    details = full ? QCoreApplication::translate("Agent", "保存当前实例的运行配置、模组、存档、截图等本机数据，会占"
                     "用磁盘空间。")
                   : QCoreApplication::translate("Agent", "保存版本要求、Java 与 JVM "
                     "设置、模组和相关配置，不包含世界与截图。");
    details += QCoreApplication::translate("Agent", "\n在本机保存，未加密。不会上传文件或改动当前游戏内容。");
  } else {
    return std::unexpected(
        error(QStringLiteral("保存历史只接受 action，复制用 newName，恢复用 from。")));
  }
  if (plan.change)
    details += "\n\n" + describe(*plan.change);
  return ToolReview{
      title, details, QCoreApplication::translate("Agent", "确认%1").arg(title),
      [plan = std::move(plan), service,
       refresh](QObject *owner, std::stop_token token, ToolCompletion done) {
        // 已开始的恢复事务会完成提交或回退。对话取消后仍应刷新启动器索引。
        const auto root = QFileInfo(QFileInfo(plan.folder.path).absolutePath())
                              .absolutePath();
        const auto restored = plan.action == "restore"
                                  ? QDir(plan.folder.path).dirName()
                                  : QString{};
        (void)QtConcurrent::run([plan, token] { return apply(plan, token); })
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
  target.changeInstance =
      [folder = Folder(target), service = QPointer<QObject>(services.sessions),
       refresh = services.instancesChanged](const auto &args, auto token) {
        return prepare(folder, args, token, service, refresh);
      };
}
} // namespace zml::agent::detail
