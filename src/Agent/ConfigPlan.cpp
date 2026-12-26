#include "ConfigDocument_p.hpp"
#include "ConfigTransaction_p.hpp"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QUuid>
#include <algorithm>

namespace zml::agent::detail::config {
namespace {
QString invalidFile() {
  return QCoreApplication::translate(
      "Agent", "配置不可用、含敏感数据或不是支持的 JSON / TOML 子集。");
}

QJsonObject failure(const QString &code, const QString &message, int item = 0) {
  QJsonObject out{{"status", "failed"},
                  {"changed", false},
                  {"code", code},
                  {"error", message}};
  if (item > 0)
    out["item"] = item;
  return out;
}

QString formatOf(const QString &path) {
  if (!path.startsWith("config/") && !path.startsWith("defaultconfigs/"))
    return {};
  const auto format = QFileInfo(path).suffix().toLower();
  return format == "json" || format == "toml" ? format : QString{};
}

std::optional<Change> opening(const Context &ctx, const QString &path) {
  const auto format = formatOf(path);
  if (format.isEmpty())
    return {};
  // 白名单检查必须先于任何用户指定路径的目录探测。
  const auto file = ctx.access.read(ctx.game, path);
  if (!file || !file->identity)
    return {};
  const auto dirs = parents(ctx, path);
  if (dirs.isEmpty())
    return {};
  return Change{path, format, dirs, *file, file->bytes, {}};
}

std::optional<Document> document(const Context &ctx, const Change &file,
                                 const QByteArray &bytes) {
  return parse(bytes, file.format, [&](const QString &table) {
    return ctx.access.safeText(table.toUtf8() + "=0", file.path);
  });
}

bool distinct(const QList<Change> &files, const Change &file) {
  const auto name =
      file.path.normalized(QString::NormalizationForm_C).toCaseFolded();
  return std::ranges::none_of(files, [&](const auto &other) {
    return other.before.identity == file.before.identity ||
           other.path.normalized(QString::NormalizationForm_C).toCaseFolded() ==
               name;
  });
}

// 即使撤销记录来自本机也把它当作不可信输入。替换后重新解析，确保每段
// 字节恰好是同一个键的完整标量，不能借记录注入字段、注释或另一个配置项。
bool render(const Context &ctx, Change &file, const Document &source) {
  QMap<qsizetype, Edit> byPosition;
  for (const auto &edit : file.edits) {
    const auto field = source.constFind(edit.key);
    if (field == source.cend() || field->type != edit.type ||
        field->literal != edit.before || edit.after.isEmpty() ||
        byPosition.contains(field->start))
      return false;
    byPosition.insert(field->start, edit);
  }
  for (auto i = byPosition.cend(); i != byPosition.cbegin();) {
    --i;
    file.after.replace(i.key(), i->before.size(), i->after);
  }
  if (file.edits.isEmpty() || !ctx.access.safeText(file.after, file.path))
    return false;
  const auto parsed = document(ctx, file, file.after);
  if (!parsed || parsed->size() != source.size())
    return false;
  for (const auto &edit : file.edits) {
    const auto field = parsed->constFind(edit.key);
    if (field == parsed->cend() || field->type != edit.type ||
        field->literal != edit.after ||
        field->value == source.value(edit.key).value)
      return false;
  }
  return true;
}

QJsonObject record(const QList<Change> &files) {
  QJsonArray entries;
  for (const auto &file : files) {
    QJsonArray edits;
    for (const auto &change : file.edits)
      edits.append(QJsonArray{change.key, change.type,
                              QString::fromUtf8(change.before),
                              QString::fromUtf8(change.after)});
    entries.append(QJsonObject{{"path", file.path},
                               {"format", file.format},
                               {"parents", file.directories},
                               {"before", digest(file.before.bytes)},
                               {"after", digest(file.after)},
                               {"edits", edits}});
  }
  return {{"id", QUuid::createUuid().toString(QUuid::Id128)},
          {"files", entries}};
}

// 启动中断后的同一批可能同时含原版本和已发布版本。逐文件用整份摘要判别，
// 第三种状态一律停止，不以旧数据覆盖外部改动。普通撤销只接受已发布版本。
bool reverse(Plan &plan, const QJsonObject &batch, std::stop_token token) {
  const auto entries = batch["files"].toArray();
  if (batch.size() != 2 || batch["id"].toString().size() != 32 ||
      entries.isEmpty() || entries.size() > maxFiles)
    return false;
  int count = 0;
  for (const auto &entry : entries) {
    if (token.stop_requested())
      return false;
    const auto row = entry.toObject();
    auto file = opening(plan.context, row["path"].toString());
    if (!file || row.size() != 6 || !distinct(plan.files, *file) ||
        row["format"] != file->format || row["parents"] != file->directories)
      return false;
    const auto hash = digest(file->before.bytes);
    const bool original = plan.recovery && row["before"] == hash;
    if (!original && row["after"] != hash)
      return false;
    auto parsed = document(plan.context, *file, file->before.bytes);
    if (!parsed)
      return false;
    for (const auto &item : row["edits"].toArray()) {
      const auto cells = item.toArray();
      if (cells.size() != 4 || ++count > maxChanges)
        return false;
      const auto from = cells[original ? 2 : 3].toString().toUtf8();
      const auto to = cells[original ? 3 : 2].toString().toUtf8();
      file->edits.append({cells[0].toString(), cells[1].toString(), from, to});
    }
    if (!render(plan.context, *file, *parsed) ||
        row[original ? "after" : "before"] != digest(file->after))
      return false;
    if (original) {
      file->edits.clear();
      file->after = file->before.bytes;
    }
    plan.files.append(std::move(*file));
  }
  return true;
}

QJsonObject forward(Plan &plan, const QJsonArray &changes,
                    std::stop_token token) {
  if (changes.isEmpty() || changes.size() > maxChanges)
    return failure(
        "invalid_request",
        QCoreApplication::translate("Agent", "请提供 1 至 16 项配置变更。"));
  QList<Document> parsed;
  int item = 0;
  for (const auto &change : changes) {
    ++item;
    const auto row =
        QJsonDocument::fromJson(change.toString().toUtf8()).array();
    if (token.stop_requested() || row.size() != 7)
      return failure("invalid_change",
                     QCoreApplication::translate(
                         "Agent", "配置变更必须是含七个字段的 JSON 数组文本。"),
                     item);
    const auto path = row[0].toString();
    auto found = std::ranges::find(plan.files, path, &Change::path);
    if (found == plan.files.end()) {
      auto file = opening(plan.context, path);
      if (!file || plan.files.size() >= maxFiles ||
          !distinct(plan.files, *file))
        return failure("unavailable_file", invalidFile(), item);
      auto fields = document(plan.context, *file, file->before.bytes);
      if (!fields)
        return failure("unsupported_document", invalidFile(), item);
      parsed.append(std::move(*fields));
      plan.files.append(std::move(*file));
      found = plan.files.end() - 1;
    }
    const auto &source = parsed.at(found - plan.files.begin());
    const auto key = row[3].toString();
    const auto field = source.constFind(key);
    if (row[1] != found->format || row[2] != digest(found->before.bytes) ||
        field == source.cend() || row[4] != field->type ||
        row[5] != field->value)
      return failure(
          "stale_field",
          QCoreApplication::translate(
              "Agent", "格式、摘要、键、类型或原值不符，请重新读取配置。"),
          item);
    const auto after = encode(*field, row[6]);
    if (after.isEmpty() ||
        std::ranges::find(found->edits, key, &Edit::key) != found->edits.end())
      return failure(
          "invalid_value",
          QCoreApplication::translate(
              "Agent", "键重复、新值未变化、类型不符或值超出允许范围。"),
          item);
    found->edits.append({key, field->type, field->literal, after});
  }
  for (qsizetype i = 0; i < plan.files.size(); ++i)
    if (!render(plan.context, plan.files[i], parsed.at(i)))
      return failure("invalid_result",
                     QCoreApplication::translate(
                         "Agent", "修改后的配置未通过完整内容和类型校验。"));
  return {};
}

QJsonObject unavailable() {
  return failure("unavailable", QCoreApplication::translate(
                                    "Agent", "实例忙碌、已变化或操作已取消。"));
}
QJsonObject badRecord() {
  return failure("invalid_receipt",
                 QCoreApplication::translate(
                     "Agent", "撤销记录或文件已变化，请核对本实例的配置。"));
}
} // namespace

QJsonObject values(const Context &ctx, const QJsonObject &args,
                   std::stop_token token) {
  if (token.stop_requested() || !ctx.current())
    return unavailable();
  if (args.isEmpty()) {
    const auto lock = InstanceModLock::acquire(QDir(ctx.game.path));
    if (!lock)
      return unavailable();
    Plan plan{ctx};
    const auto saved = loadJournal(plan);
    if (!saved)
      return badRecord();
    auto batch = saved->active();
    if (batch.isEmpty())
      return {{"canUndo", false}, {"needsRecovery", false}};
    plan.recovery = !saved->pending.isEmpty();
    if (!reverse(plan, batch, token) || !ctx.current() ||
        token.stop_requested() || !matches(plan)) {
      auto result = badRecord();
      result["needsRecovery"] = plan.recovery;
      return result;
    }
    int count = 0;
    for (const auto &file : std::as_const(plan.files))
      count += file.edits.size();
    return {{"canUndo", true},
            {"needsRecovery", plan.recovery},
            {"files", plan.files.size()},
            {"changes", count},
            {"undoRef", reference(batch)}};
  }
  if (!args.contains("path") ||
      (args.contains("key") && args.contains("offset")))
    return failure(
        "invalid_query",
        QCoreApplication::translate(
            "Agent", "请指定配置文件。精确键与分页位置不能同时使用。"));
  auto file = opening(ctx, args["path"].toString());
  if (!file)
    return failure("unavailable_file", invalidFile());
  const auto parsed = document(ctx, *file, file->before.bytes);
  if (!parsed || token.stop_requested() || !ctx.current())
    return failure("unsupported_document", invalidFile());
  const auto offset = args["offset"].toInt();
  const bool single = args.contains("key");
  auto it =
      single ? parsed->constFind(args["key"].toString()) : parsed->cbegin();
  if (offset < 0 || offset > parsed->size() || (single && it == parsed->cend()))
    return failure("unknown_field",
                   QCoreApplication::translate(
                       "Agent", "此键不可编辑或分页位置超出范围。"));
  std::advance(it, offset);
  QJsonArray rows;
  for (; it != parsed->cend() && rows.size() < (single ? 1 : 12); ++it)
    rows.append(QJsonObject{
        {"key", it.key()}, {"type", it->type}, {"value", it->value}});
  QJsonObject result{{"path", file->path},
                     {"format", file->format},
                     {"sha256", digest(file->before.bytes)},
                     {"total", parsed->size()},
                     {"entries", rows}};
  if (!single && it != parsed->cend())
    result["nextOffset"] = offset + rows.size();
  return result;
}

std::expected<Plan, QJsonObject>
prepare(const Context &ctx, const QJsonObject &args, std::stop_token token) {
  const bool undo = args["action"] == "undo";
  if ((!undo && args["action"] != "apply") || args.size() != 2 ||
      !args.contains(undo ? "undoRef" : "changes"))
    return std::unexpected(failure(
        "invalid_request",
        QCoreApplication::translate(
            "Agent", "修改只接受变更清单，撤销只接受最近一批的引用。")));
  if (token.stop_requested() || !ctx.current())
    return std::unexpected(unavailable());
  const auto lock = InstanceModLock::acquire(QDir(ctx.game.path));
  if (!lock)
    return std::unexpected(unavailable());
  Plan plan{ctx};
  plan.undo = undo;
  auto saved = loadJournal(plan);
  if (!saved)
    return std::unexpected(badRecord());
  plan.recovery = !saved->pending.isEmpty();
  if (undo) {
    const auto batch = saved->active();
    if (batch.isEmpty() || args["undoRef"] != reference(batch) ||
        !reverse(plan, batch, token))
      return std::unexpected(badRecord());
    if (!plan.recovery) {
      saved->pending = saved->ready;
      saved->ready = {};
    }
    plan.pending = saved->bytes(ctx);
    saved->pending = {};
  } else {
    if (plan.recovery)
      return std::unexpected(
          failure("recovery_required",
                  QCoreApplication::translate(
                      "Agent", "上次配置变更中断，请先核对并恢复该批次。")));
    if (auto result = forward(plan, args["changes"].toArray(), token);
        !result.isEmpty())
      return std::unexpected(result);
    saved->pending = record(plan.files);
    plan.pending = saved->bytes(ctx);
    saved->ready = saved->pending;
    saved->pending = {};
  }
  plan.finished = saved->bytes(ctx);
  if (token.stop_requested() || !matches(plan))
    return std::unexpected(unavailable());
  return plan;
}
} // namespace zml::agent::detail::config
