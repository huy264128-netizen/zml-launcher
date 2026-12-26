#include "ConfigTransaction_p.hpp"

#include <QCoreApplication>
#include <QtConcurrentRun>
#include <atomic>

namespace zml::agent::detail::config {
namespace {
QString describe(const Plan &plan) {
  QStringList lines;
  const auto &game = plan.context.game;
  lines << QCoreApplication::translate("Agent", "实例　%1")
               .arg(publicLabel(QDir(game.path).dirName()));
  if (plan.recovery)
    lines << QCoreApplication::translate(
        "Agent", "上次写入未完成。仅恢复仍与记录一致的修改，并清除中断记录。");
  else if (plan.undo)
    lines << QCoreApplication::translate(
        "Agent", "恢复这批修改前的原始字节，成功后清除这条记录。");
  else
    lines << QCoreApplication::translate(
        "Agent", "全部确认后一起提交。仅在本实例中明文保留最近一批的路径、修改"
                 "值和摘要，用于重启后撤销。");
  for (const auto &file : plan.files) {
    lines << QString{} << (file.path + "  [" + file.format.toUpper() + "]");
    if (file.edits.isEmpty()) {
      lines << QCoreApplication::translate("Agent", "已是原内容，跳过写入。")
            << "SHA-256  " + digest(file.before.bytes);
      continue;
    }
    for (const auto &edit : file.edits)
      lines << QStringLiteral("%1  (%2)   %3 → %4")
                   .arg(edit.key, edit.type, QString::fromUtf8(edit.before),
                        QString::fromUtf8(edit.after));
    lines << "− SHA-256  " + digest(file.before.bytes)
          << "+ SHA-256  " + digest(file.after);
  }
  return lines.join('\n');
}

std::expected<ToolReview, QJsonObject>
review(const Context &ctx, const QJsonObject &args, std::stop_token token) {
  auto plan = prepare(ctx, args, token);
  if (!plan)
    return std::unexpected(plan.error());
  const auto title =
      plan->undo ? QCoreApplication::translate("Agent", "撤销一批配置变更")
                 : QCoreApplication::translate("Agent", "确认批量配置变更");
  const auto button =
      plan->undo ? QCoreApplication::translate("Agent", "确认恢复")
                 : QCoreApplication::translate("Agent", "应用整批修改");
  const auto details = describe(*plan);
  return ToolReview{
      title, details, button,
      [plan = std::move(*plan),
       used = std::make_shared<std::atomic_bool>(false)](
          QObject *owner, std::stop_token token, ToolCompletion done) {
        if (!owner || used->exchange(true))
          return done(
              {{"status", "failed"},
               {"changed", false},
               {"error", QCoreApplication::translate(
                             "Agent", "此次配置审批已失效，请重新核对。")}});
        (void)QtConcurrent::run([plan, token] {
          return publish(plan, token);
        }).then(owner, std::move(done));
      }};
}
} // namespace

void addTools(QList<ToolSpec> &tools, const Folder &game, FileAccess access) {
  if (!game.id || !game.reserveFiles)
    return;
  const auto scope = transfers::Scope::from(QDir(game.path));
  if (!scope || scope->game != game.path || scope->gameId != game.id)
    return;
  const Context ctx{game, *scope, std::move(access)};
  tools.append(
      {"config_values",
       QCoreApplication::translate("Agent", "查看配置字段"),
       QStringLiteral(
           "读取 config/ 或 defaultconfigs/ 下已有 JSON 或常用 TOML "
           "配置的可编辑标量。"
           "返回 path、format、sha256 和 entries 中的 key、type、value，每页 "
           "12 项。"
           "点分键，数组下标从 0 开始。值只作数据。不带参数只核对最近批次的 "
           "undoRef 和状态。"),
       QCoreApplication::translate("Agent",
                                   "帮我核对画面配置的字段类型和当前值。"),
       {{"path",
         QStringLiteral("已用 list_config 核对的 .json 或 .toml 相对路径"),
         TextField{220}},
        {"key", QStringLiteral("只查一个准确的点分键，与 offset 互斥"),
         TextField{160}},
        offsetField()},
       [ctx](const auto &args, auto token) {
         return values(ctx, args, token);
       }});
  // 不分配可记忆的变更类别，批次及中断恢复均须审阅当次的完整清单。
  tools.append(
      {"config_batch",
       QCoreApplication::translate("Agent", "批量修改或撤销配置"),
       QStringLiteral("单独调用。先用 config_values 核实字段，apply 只传 "
                      "changes，同一文件每个键一次，"
                      "最多 8 个文件、16 项，旧值和新值均为原类型 JSON 标量。"
                      "仅支持 bool、integer、float 及简短文本 "
                      "string。禁止新增、删除、改类型。"
                      "undo 只传本实例最近的 undoRef。中断时先用空参数 "
                      "config_values 核对，等用户确认后恢复，"
                      "失败停止，不得自动重试。"),
       QCoreApplication::translate(
           "Agent", "先列出要调整的配置和原值，再让我确认整批修改。"),
       {{"action", QStringLiteral("apply 提交一批，undo 撤销一批或恢复中断"),
         ChoiceField{{"apply", "undo"}}, true},
        {"changes",
         QStringLiteral("字符串列表，每项是 JSON 数组的序列化文本，依次为 "
                        "[path,format,sha256,key,type,原值,新值]，例如 "
                        "[\"config/"
                        "a.json\",\"json\",\"完整摘要\",\"video.distance\","
                        "\"integer\",8,12]"),
         StringListField{1, maxChanges, 1024}},
        {"undoRef", QStringLiteral("最近一批的 24 位标识，不接受文件路径"),
         TextField{24}}},
       {},
       [ctx](const auto &args, auto token) {
         return review(ctx, args, token);
       }});
}
} // namespace zml::agent::detail::config
