#include "Agent/ConfigUndo.hpp"
#include "ConfigTransaction_p.hpp"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryFile>
#include <vector>

namespace zml::agent::detail::config {
namespace {
// 此路径为启动器专用的固定元数据位置，不在读写工具的用户路径白名单中。
const QString receipt = QStringLiteral("zml/assistant-config-undo.json");
constexpr qsizetype maxJournal = 96 * 1024;

QByteArray identity(const FileIdentity &id) {
  QByteArray result;
  for (const auto part : id)
    result += ':' + QByteArray::number(qulonglong(part));
  return result;
}

QString binding(const Context &ctx) {
  const auto &scope = ctx.scope;
  return digest(scope.game.toUtf8() + '\0' + identity(scope.rootId) +
                identity(scope.parentId) + identity(scope.gameId));
}

std::optional<FileIdentity> journalParent(const Context &ctx) {
  const auto info = QFileInfo(QDir(ctx.game.path), "zml");
  const auto id = directoryIdentity(info.filesystemFilePath());
  return id ? std::optional(*id) : std::nullopt;
}

bool location(const Context &ctx, const std::optional<FileIdentity> &parent) {
  if (!ctx.current() || !ctx.game.allows(receipt))
    return false;
  return parent ? journalParent(ctx) == parent
                : !QFileInfo(QDir(ctx.game.path), "zml").exists();
}

std::optional<Contents> readJournal(const Context &ctx,
                                    const std::optional<FileIdentity> &parent) {
  if (!location(ctx, parent))
    return {};
  const auto info = QFileInfo(QDir(ctx.game.path), receipt);
  if (!info.exists())
    return Contents{};
  const auto path = info.filesystemFilePath();
  const auto id = regularFileIdentity(path);
  if (!id || hardLinkCount(path) != 1 || info.size() < 1 ||
      info.size() > maxJournal)
    return {};
  QFile in(info.absoluteFilePath());
  if (!in.open(QIODevice::ReadOnly))
    return {};
  auto bytes = in.read(maxJournal + 1);
  if (in.error() != QFileDevice::NoError || bytes.size() != info.size() ||
      !location(ctx, parent) || regularFileIdentity(path) != id ||
      hardLinkCount(path) != 1)
    return {};
  return Contents{std::move(bytes), *id};
}

bool store(const Context &ctx, const FileIdentity &parent, Contents &current,
           const QByteArray &bytes) {
  const auto fresh = [&] { return readJournal(ctx, parent) == current; };
  if (bytes.size() > maxJournal || !fresh())
    return false;
  if (bytes == current.bytes)
    return true;
  const auto path = QDir(ctx.game.path).filePath(receipt);
  if (bytes.isEmpty()) {
    if (!current.identity || !QFile::remove(path))
      return false;
  } else if (current.identity) {
    QSaveFile out(path);
    out.setDirectWriteFallback(false);
    if (!out.open(QIODevice::WriteOnly) ||
        !out.setPermissions(QFile::ReadOwner | QFile::WriteOwner) ||
        out.write(bytes) != bytes.size() || !out.flush() || !fresh() ||
        !out.commit())
      return false;
  } else {
    QTemporaryFile out(path + ".XXXXXX");
    if (!out.open() || out.write(bytes) != bytes.size() || !out.flush())
      return false;
    out.close();
    if (!fresh() ||
        !moveFileNoReplace(QFileInfo(out.fileName()).filesystemFilePath(),
                           QFileInfo(path).filesystemFilePath()))
      return false;
    out.setAutoRemove(false);
  }
  const auto saved = readJournal(ctx, parent);
  if (!saved || saved->bytes != bytes)
    return false;
  current = *saved;
  return true;
}

std::optional<Contents> observe(const Context &ctx, const Change &file) {
  if (parents(ctx, file.path) != file.directories)
    return {};
  const auto found = ctx.access.read(ctx.game, file.path);
  if (!found || !found->identity || parents(ctx, file.path) != file.directories)
    return {};
  return found;
}

QJsonObject failed(const QString &code, const QString &reason, int file = 0) {
  QJsonObject result{{"kind", "configBatch"},
                     {"changed", false},
                     {"status", code == "canceled" ? "canceled" : "failed"},
                     {"code", code},
                     {"error", reason}};
  if (file > 0)
    result["failedFile"] = file;
  return result;
}

QJsonObject stale(int file = 0) {
  return failed("stale",
                QCoreApplication::translate(
                    "Agent", "文件、实例或撤销记录已变化，已停止本批修改。"),
                file);
}
QJsonObject canceled() {
  return failed("canceled",
                QCoreApplication::translate("Agent", "本批配置变更已取消。"));
}
QJsonObject journalError() {
  return failed("receipt_write_failed",
                QCoreApplication::translate(
                    "Agent", "无法安全保存配置撤销记录，已停止本批修改。"));
}

struct Staged {
  std::unique_ptr<QSaveFile> write, restore;
  std::optional<Contents> published;
  bool committed = false;
};
} // namespace

QString parents(const Context &ctx, const QString &path) {
  if (!ctx.current() || !ctx.game.allows(path))
    return {};
  auto dir = QDir(ctx.game.path);
  QByteArray ids;
  const auto parts = path.split('/');
  for (qsizetype i = 0; i + 1 < parts.size(); ++i) {
    dir = QDir(dir.filePath(parts[i]));
    const auto id = directoryIdentity(dir.filesystemAbsolutePath());
    if (!id)
      return {};
    ids += identity(*id);
  }
  return digest(ids);
}

QString reference(const QJsonObject &batch) {
  return digest(QJsonDocument(batch).toJson(QJsonDocument::Compact)).left(24);
}

QByteArray Journal::bytes(const Context &ctx) const {
  if (ready.isEmpty() && pending.isEmpty())
    return {};
  QJsonObject record{{"version", 1},
                     {"instance", binding(ctx)},
                     {"ready", ready},
                     {"pending", pending}};
  record["checksum"] =
      digest(QJsonDocument(record).toJson(QJsonDocument::Compact));
  return QJsonDocument(record).toJson(QJsonDocument::Compact);
}

std::optional<Journal> loadJournal(Plan &plan) {
  plan.journalParent = journalParent(plan.context);
  const auto saved = readJournal(plan.context, plan.journalParent);
  if (!saved)
    return {};
  plan.journal = *saved;
  if (!saved->identity)
    return Journal{};
  const auto root = QJsonDocument::fromJson(saved->bytes).object();
  Journal result{root["ready"].toObject(), root["pending"].toObject()};
  // 只接受当前格式的规范表示。摘要只检测意外变化，不能代替撤销时的逐项校验。
  if (result.bytes(plan.context) != saved->bytes)
    return {};
  return result;
}

bool matches(const Plan &plan) {
  if (readJournal(plan.context, plan.journalParent) != plan.journal)
    return false;
  for (const auto &file : plan.files)
    if (observe(plan.context, file) != file.before)
      return false;
  return true;
}

QJsonObject publish(const Plan &plan, std::stop_token token) {
  const auto &ctx = plan.context;
  if (token.stop_requested())
    return canceled();
  if (!ctx.game.reserveFiles || !matches(plan))
    return stale();
  // 实际发布必须持有与启动、同步和备份互斥的生产租约，不能降级为进程内锁。
  const auto guard = ctx.game.reserveFiles();
  if (!guard)
    return failed(
        "busy", QCoreApplication::translate(
                    "Agent", "实例正在启动、运行、备份或同步，无法保存配置。"));
  const auto parent =
      journalParent(ctx); // 首次启动时生产租约可能刚刚创建了 zml。
  if (!parent || (plan.journalParent && plan.journalParent != parent) ||
      readJournal(ctx, parent) != plan.journal)
    return stale();

  const int size = int(plan.files.size());
  std::vector<Staged> staged(size);
  int changes = 0, committed = 0;
  for (int i = 0; i < size; ++i) {
    if (token.stop_requested())
      return canceled();
    const auto &file = plan.files.at(i);
    if (observe(ctx, file) != file.before)
      return stale(i + 1);
    if (file.edits.isEmpty())
      continue;
    auto &stage = staged[i];
    // 在首个文件发布前把所有新旧字节分别写到同目录的临时文件。磁盘不足时
    // 不依赖再次分配一份完整文件才能回滚。未提交的 QSaveFile 由析构清理。
    stage.restore = ctx.access.stage(ctx.game, file.path, file.before.bytes);
    stage.write = ctx.access.stage(ctx.game, file.path, file.after);
    if (!stage.restore || !stage.write)
      return failed("staging_failed",
                    QCoreApplication::translate(
                        "Agent", "无法暂存配置和回滚副本，未提交本批变更。"),
                    i + 1);
    changes += file.edits.size();
  }

  Contents journal = plan.journal;
  const auto check = [&]() -> QJsonObject {
    if (token.stop_requested())
      return canceled();
    if (readJournal(ctx, parent) != journal)
      return stale();
    for (int i = 0; i < size; ++i) {
      const auto &file = plan.files.at(i);
      const auto &step = staged[i];
      const auto actual = observe(ctx, file);
      if (!actual ||
          (step.committed ? actual != step.published : actual != file.before))
        return stale(i + 1);
    }
    return {};
  };

  if (auto error = check(); !error.isEmpty())
    return error;
  if (!store(ctx, *parent, journal, plan.pending))
    return journalError();

  // 取消也需要完成补偿。若外部进程已替换某一文件，绝不以旧副本覆盖它。
  const auto rollback = [&](QJsonObject outcome) {
    QJsonArray unresolved;
    for (int i = size; i-- > 0;) {
      auto &step = staged[i];
      if (!step.committed)
        continue;
      const auto &file = plan.files.at(i);
      if (!step.published || observe(ctx, file) != step.published ||
          !step.restore->commit()) {
        unresolved.append(i + 1);
        continue;
      }
      const auto actual = observe(ctx, file);
      if (!actual || actual->bytes != file.before.bytes)
        unresolved.append(i + 1);
    }
    outcome["committedFiles"] = committed;
    outcome["restoredFiles"] = committed - unresolved.size();
    outcome["rolledBack"] = committed > 0 && unresolved.isEmpty();
    if (!unresolved.isEmpty() ||
        !store(ctx, *parent, journal, plan.journal.bytes)) {
      outcome["changed"] = !unresolved.isEmpty();
      outcome["needsRecovery"] = true;
      outcome["unresolvedFiles"] = unresolved;
      outcome["status"] = "failed";
      outcome["error"] = QCoreApplication::translate(
          "Agent",
          "未能完整恢复配置或撤销记录。请停止修改，核对本批文件和中断记录。");
    } else if (committed) {
      outcome["error"] =
          outcome["error"].toString() +
          QCoreApplication::translate("Agent", " 已恢复此前写入的全部文件。");
    }
    return outcome;
  };

  for (int i = 0; i < size; ++i) {
    auto &step = staged[i];
    if (!step.write)
      continue;
    if (auto error = check(); !error.isEmpty())
      return rollback(error);
    const auto &file = plan.files.at(i);
    // 全批复核期间可能读过其他文件，紧贴 commit 再检查本次目标。
    if (observe(ctx, file) != file.before)
      return rollback(stale(i + 1));
    if (token.stop_requested())
      return rollback(canceled());
    if (!step.write->commit())
      return rollback(failed(
          "commit_failed",
          QCoreApplication::translate("Agent", "第 %1 个配置文件保存失败。")
              .arg(i + 1),
          i + 1));
    step.committed = true;
    ++committed;
    const auto saved = observe(ctx, file);
    if (!saved || saved->bytes != file.after)
      return rollback(stale(i + 1));
    step.published = *saved;
  }
  if (auto error = check(); !error.isEmpty())
    return rollback(error);
  if (token.stop_requested())
    return rollback(canceled());
  if (!store(ctx, *parent, journal, plan.finished))
    return rollback(journalError());

  QJsonObject result{
      {"kind", "configBatch"}, {"action", plan.undo ? "undo" : "apply"},
      {"status", "applied"},   {"changed", committed > 0},
      {"files", committed},    {"changes", changes},
      {"canUndo", !plan.undo}};
  if (!plan.undo)
    result["undoRef"] = reference(
        QJsonDocument::fromJson(plan.finished).object()["ready"].toObject());
  return result;
}
} // namespace zml::agent::detail::config

namespace zml::agent {
bool hasConfigUndoRecord(const InstanceTarget &target) {
  using namespace detail::config;
  if (!target.reserveFiles || !detail::transfers::Scope::from(target) ||
      !detail::Folder(target).allows(receipt))
    return false;
  const QFileInfo info(QDir(target.directory), receipt);
  return info.isFile() && hardLinkCount(info.filesystemFilePath()) == 1 &&
         info.size() > 0 && info.size() <= maxJournal;
}
} // namespace zml::agent
