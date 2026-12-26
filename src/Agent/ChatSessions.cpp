#include "Agent/ChatSessions.hpp"
#include "InstanceTools_p.hpp"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLockFile>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <algorithm>

namespace zml::agent {
namespace {
constexpr auto fileName = "assistant-sessions.json";
constexpr auto maxFile = 4 * 1024 * 1024;
constexpr int maxText = 16384;
constexpr int maxTitle = 80;

QString failure() {
  return QCoreApplication::translate(
      "ChatSessions", "无法安全读写本地会话。请检查启动器配置目录和文件权限。");
}

QString stale() {
  return QCoreApplication::translate("ChatSessions",
                                     "会话或模型已切换，本次记录未保存。");
}

bool valid(ChatRetention policy) {
  return (!policy.days && !policy.drafts) || policy.days == 7 ||
         policy.days == 30 || policy.days == 90;
}

QByteArray digest(const QByteArray &data) {
  return QCryptographicHash::hash(data, QCryptographicHash::Sha256);
}

QString scopeKey(const QJsonArray &parts) {
  return QString::fromLatin1(
      digest(QJsonDocument(parts).toJson(QJsonDocument::Compact)).toHex());
}

QString modelKeyFor(ChatModelRef source) {
  const auto &model = source.value;
  if (model.name.isEmpty())
    return {};
  QJsonArray parts{int(model.protocol),
                   model.normalizedBaseUrl().toString(QUrl::FullyEncoded),
                   model.name};
  if (!source.profileId.isNull())
    parts.append(source.profileId.toString(QUuid::WithoutBraces));
  return scopeKey(parts);
}

QString instanceKeyFor(const InstanceTarget *target) {
  if (!target)
    return {};
  QJsonArray parts{target->directory};
  if (target->identity)
    for (auto part : *target->identity)
      parts.append(QString::number(part));
  return scopeKey(parts);
}

// 先检查完整文本，再决定是否生成标题。不要只检查截短后的密钥前缀。
// 实例工具的原始结果、诊断详情、审批卡和流式片段都不属于这个格式。
QString displayText(const QString &text, const Model *model = nullptr,
                    int limit = maxText) {
  if (text.isEmpty() || text.size() > limit || !text.isValidUtf16() ||
      detail::sensitive(text))
    return {};
  static const QRegularExpression privateText(QStringLiteral(
      R"rx((?imx)^\s*(?:\[?(?:\d{4}[-/.]\d{1,2}[-/.]\d{1,2}[ T])?\d{1,2}:\d\d:\d\d|
      (?:INFO|WARN|ERROR|DEBUG|FATAL|TRACE)\b|at\s+[\w.$]+\(|Caused\ by:|----\ Minecraft\ Crash)
      | \[(?:[^\]\r\n]{0,80}/)?(?:INFO|WARN|ERROR|DEBUG|FATAL|TRACE|CHAT)\b
      | \b(?:replay(?:[_-]?scope)?|thought[_-]?signature|encrypted[_-]?content|keychain|pwd)\b
      | \b(?:api[-_ ]?)?key["']?\s*[:=] | (?:joined|left)\s+the\s+game
      | 私钥 | 口令 | 秘钥 | 验证码 | (?:账号|帐户|账户)\s*[:=：]
      | -----BEGIN | [a-zA-Z0-9_-]{20,} | \b[A-Za-z0-9+/_=-]{16,}\b
      )rx"));
  if (text.contains(privateText))
    return {};
  if (model) {
    const auto contains = [&text](const QString &value) {
      return !value.isEmpty() && text.contains(value);
    };
    if (contains(QString::fromUtf8(model->apiKey)) ||
        contains(QString::fromUtf8(model->refreshToken)) ||
        contains(model->accountId) || contains(model->accountLabel))
      return {};
  }
  return text;
}

QString label(const QString &text, const Model *model = nullptr) {
  return displayText(text, model, maxTitle).simplified();
}

bool privateContext(const History &history, const Model &model) {
  // 在后续轮中模型仍可引用此前的日志、文件或追问回答。只信任不返回原文的摘要工具。
  static const QSet<QString> summaries{
      "instance_info",      "log_summary", "duplicate_mods", "check_java",
      "check_installation", "sync_status", "run_status"};
  for (const auto &message : history.messages()) {
    if (message.role == Role::User &&
        displayText(message.text, &model).isEmpty())
      return true;
    for (const auto &call : message.calls)
      if (!summaries.contains(call.name))
        return true;
  }
  return false;
}

bool safeDirectory(const QDir &directory,
                   const std::optional<FileIdentity> &id) {
  const QFileInfo info(directory.absolutePath());
  return id && info.isDir() && !info.isSymLink() && !info.isJunction() &&
         directoryIdentity(info.filesystemFilePath()) == *id;
}

bool ordinary(const QFileInfo &file) {
  return !file.isSymLink() && !file.isJunction() &&
         (!file.exists() ||
          (file.isFile() && hardLinkCount(file.filesystemFilePath()) == 1));
}
} // namespace

ChatScope ChatScope::from(ChatModelRef model, const InstanceTarget *target) {
  return {instanceKeyFor(target), modelKeyFor(model),
          target ? label(target->name, &model.value) : QString{},
          label(model.value.name, &model.value)};
}

bool ChatScope::matchesInstance(const InstanceTarget *target) const {
  return instanceKey == instanceKeyFor(target) &&
         (!target || target->current());
}

bool ChatScope::matches(ChatModelRef model,
                        const InstanceTarget *target) const {
  return modelKey == modelKeyFor(model) && matchesInstance(target);
}

ChatSession *ChatSessions::Snapshot::find(QUuid id) {
  auto it = std::ranges::find(sessions, id, &ChatSession::id);
  return it == sessions.end() ? nullptr : &*it;
}

const ChatSession *ChatSessions::find(QUuid id) const {
  const auto it = std::ranges::find(state.sessions, id, &ChatSession::id);
  return it == state.sessions.cend() ? nullptr : &*it;
}

QList<QUuid> ChatSessions::search(const QString &text) const {
  QList<QUuid> ids;
  const auto term = text.trimmed();
  const auto hit = [&](const QString &value) {
    return value.contains(term, Qt::CaseInsensitive);
  };
  for (const auto &s : state.sessions) {
    if (term.isEmpty() || hit(s.title) || hit(s.scope.instanceName) ||
        hit(s.scope.modelName) || hit(s.draft) ||
        std::ranges::any_of(s.turns, [&](const ChatTurn &turn) {
          return hit(turn.question) || hit(turn.answer);
        }))
      ids.append(s.id);
  }
  return ids;
}

bool ChatSessions::Snapshot::prune() {
  const auto before = sessions.size();
  // 从列表点击“新对话”会先取消选择。不能让空白页挤掉有内容的历史。
  sessions.removeIf([this](const auto &s) {
    return s.id != selected && s.draft.isEmpty() && s.title.isEmpty() &&
           s.turns.isEmpty();
  });
  std::stable_sort(
      sessions.begin(), sessions.end(),
      [](const auto &a, const auto &b) { return a.updatedMs > b.updatedMs; });
  if (retention.days) {
    const auto cutoff =
        QDateTime::currentMSecsSinceEpoch() - qint64(retention.days) * 86400000;
    sessions.removeIf(
        [cutoff](const auto &s) { return s.updatedMs <= cutoff; });
  }
  if (sessions.size() > maxSessions)
    sessions.resize(maxSessions);
  const bool missing = !selected.isNull() && !find(selected);
  if (missing)
    selected = QUuid{};
  return missing || sessions.size() != before;
}

QByteArray ChatSessions::Snapshot::encode() const {
  QJsonArray items;
  if (retention.days)
    for (const auto &s : sessions) {
      QJsonArray turns;
      for (const auto &turn : s.turns)
        turns.append(QJsonObject{{"question", turn.question},
                                 {"answer", turn.answer},
                                 {"interrupted", turn.interrupted}});
      QJsonObject row{{"id", s.id.toString(QUuid::WithoutBraces)},
                      {"title", s.title},
                      {"updatedMs", s.updatedMs},
                      {"instanceKey", s.scope.instanceKey},
                      {"modelKey", s.scope.modelKey},
                      {"instanceName", s.scope.instanceName},
                      {"modelName", s.scope.modelName},
                      {"turns", turns}};
      if (retention.drafts)
        row.insert("draft", s.draft);
      items.append(row);
    }
  return QJsonDocument(
             QJsonObject{
                 {"version", 2},
                 {"days", retention.days},
                 {"drafts", retention.drafts},
                 {"selected", retention.days && !selected.isNull()
                                  ? selected.toString(QUuid::WithoutBraces)
                                  : QString{}},
                 {"sessions", items}})
      .toJson(QJsonDocument::Compact);
}

std::expected<ChatSessions::Snapshot, QString>
ChatSessions::Snapshot::decode(const QByteArray &data, bool &migrated) {
  const auto root = QJsonDocument::fromJson(data).object();
  const auto invalid = std::unexpected(QCoreApplication::translate(
      "ChatSessions", "本地会话格式无效或版本不兼容，已保留原文件。"));
  const int version = root["version"].toInt(-1);
  if ((version != 1 && version != 2) || !root["sessions"].isArray() ||
      !root["selected"].isString() || !root["drafts"].isBool())
    return invalid;
  migrated = version == 1;
  Snapshot next;
  next.retention = {root["days"].toInt(-1), root["drafts"].toBool()};
  next.selected = QUuid(root["selected"].toString());
  const auto items = root["sessions"].toArray();
  if (!valid(next.retention) || items.size() > maxSessions ||
      (!next.retention.days && !items.isEmpty()) ||
      (next.selected.isNull() && !root["selected"].toString().isEmpty()))
    return invalid;
  static const QRegularExpression key(
      QStringLiteral(R"(\A(?:[0-9a-f]{64})?\z)"));
  QSet<QUuid> ids;
  for (const auto &value : items) {
    const auto row = value.toObject();
    ChatSession s;
    s.id = QUuid(row["id"].toString());
    s.updatedMs = row["updatedMs"].toInteger();
    if (s.id.isNull() || ids.contains(s.id) || s.updatedMs <= 0 ||
        !row["title"].isString() ||
        (row.contains("draft") && !row["draft"].isString()))
      return invalid;
    ids.insert(s.id);
    s.title = label(row["title"].toString());
    if (next.retention.drafts)
      s.draft = displayText(row["draft"].toString());

    if (version == 1) {
      // v1 文本格式没有可验证的目标。只允许本地查阅，不能猜测绑定。
      if (!row["messages"].isArray())
        return invalid;
      s.scope.modelKey = QString(64, '0');
      bool privateReply = false;
      for (const auto &item : row["messages"].toArray()) {
        const auto message = item.toObject();
        if (!message["role"].isString())
          return invalid;
        const auto role = message["role"].toString();
        if (role == "user") {
          if (!message["text"].isString())
            return invalid;
          s.turns.append(
              ChatTurn{displayText(message["text"].toString()), {}, true});
          privateReply |= s.turns.last().question.isEmpty();
        } else if (role == "assistant" && !message.contains("calls") &&
                   !message.contains("tool_calls") && !s.turns.isEmpty() &&
                   s.turns.last().interrupted) {
          if (!message["text"].isString())
            return invalid;
          auto &turn = s.turns.last();
          if (!privateReply)
            turn.answer = displayText(message["text"].toString());
          turn.interrupted = false;
        } else {
          privateReply = true;
        }
        if (s.turns.size() > maxTurns)
          return invalid;
      }
    } else {
      if (!row["modelKey"].isString() || !row["instanceKey"].isString() ||
          !row["modelName"].isString() || !row["instanceName"].isString() ||
          !row["turns"].isArray() || row["turns"].toArray().size() > maxTurns)
        return invalid;
      s.scope = {row["instanceKey"].toString(), row["modelKey"].toString(),
                 label(row["instanceName"].toString()),
                 label(row["modelName"].toString())};
      if (!key.match(s.scope.modelKey).hasMatch() ||
          !key.match(s.scope.instanceKey).hasMatch())
        return invalid;
      for (const auto &item : row["turns"].toArray()) {
        const auto turn = item.toObject();
        if (!turn["question"].isString() || !turn["answer"].isString() ||
            !turn["interrupted"].isBool())
          return invalid;
        const bool interrupted = turn["interrupted"].toBool();
        s.turns.append(ChatTurn{
            displayText(turn["question"].toString()),
            interrupted ? QString{} : displayText(turn["answer"].toString()),
            interrupted});
      }
    }
    next.sessions.append(std::move(s));
  }
  return next;
}

std::expected<QByteArray, QString> ChatSessions::read() const {
  const QFileInfo info(directory, fileName);
  if (!safeDirectory(directory, directoryId) || !ordinary(info))
    return std::unexpected(failure());
  if (!info.exists())
    return QByteArray{};
  QFile file(info.absoluteFilePath());
  if (info.size() <= 0 || info.size() > maxFile ||
      !file.open(QIODevice::ReadOnly))
    return std::unexpected(failure());
  auto data = file.read(maxFile + 1);
  if (file.error() != QFile::NoError || data.size() != info.size())
    return std::unexpected(failure());
  return data;
}

ChatSessions::Result ChatSessions::open(const QDir &profile) {
  if (!profile.isAbsolute())
    return std::unexpected(failure());
  ChatSessions next;
  next.directory = QDir(profile.absolutePath());
  const auto identity =
      directoryIdentity(QFileInfo(next.directory.path()).filesystemFilePath());
  if (!identity)
    return std::unexpected(failure());
  next.directoryId = *identity;
  const auto data = next.read();
  if (!data)
    return std::unexpected(data.error());
  if (!data->isEmpty()) {
    bool migrated = false;
    auto loaded = Snapshot::decode(*data, migrated);
    if (!loaded)
      return std::unexpected(loaded.error());
    next.revision = digest(*data);
    const bool pruned = loaded->prune();
    // 过滤掉额外字段和不应存在的草稿，一次性提交迁移和过期清理。
    if (migrated || pruned || loaded->encode() != *data) {
      if (auto result = next.commit(std::move(*loaded), true); !result)
        return result;
    } else {
      next.state = std::move(*loaded);
    }
  }
  *this = std::move(next);
  return {};
}

ChatSessions::Result ChatSessions::commit(Snapshot next, bool force) {
  next.prune();
  if (force || state.retention.days || next.retention.days) {
    const auto payload = next.encode();
    if (payload.size() > maxFile)
      return std::unexpected(QCoreApplication::translate(
          "ChatSessions", "会话文件达到 4 MiB 上限，请删除不需要的旧会话。"));
    const auto path = directory.filePath(fileName);
    const auto lockPath = path + ".lock";
    if (!safeDirectory(directory, directoryId) ||
        !ordinary(QFileInfo(lockPath)))
      return std::unexpected(failure());
    QLockFile lock(lockPath);
    if (!lock.tryLock(0))
      return std::unexpected(QCoreApplication::translate(
          "ChatSessions", "其他程序正在使用本地会话文件，请稍后重试。"));
    const auto previous = read();
    if (!previous)
      return std::unexpected(previous.error());
    if ((previous->isEmpty() ? QByteArray{} : digest(*previous)) != revision)
      return std::unexpected(QCoreApplication::translate(
          "ChatSessions",
          "其他窗口已修改本地会话，未覆盖其更改。请重新打开启动器。"));
    if (*previous != payload) {
      QSaveFile file(path);
      file.setDirectWriteFallback(false);
      if (!file.open(QIODevice::WriteOnly) ||
          !file.setPermissions(QFileDevice::ReadOwner |
                               QFileDevice::WriteOwner) ||
          file.write(payload) != payload.size() ||
          !safeDirectory(directory, directoryId) ||
          !ordinary(QFileInfo(path)) || !file.commit())
        return std::unexpected(failure());
      revision = digest(payload);
    }
  }
  if (state.selected != next.selected)
    interrupt();
  state = std::move(next);
  return {};
}

ChatSessions::Result ChatSessions::configure(ChatRetention policy) {
  if (!valid(policy) || (policy.days && !hasProfile()))
    return std::unexpected(failure());
  auto next = state;
  next.retention = policy;
  return commit(std::move(next));
}

ChatSessions::Result ChatSessions::create(ChatModelRef model,
                                          const InstanceTarget *target) {
  if (target && !target->current())
    return std::unexpected(stale());
  auto next = state;
  next.selected = QUuid::createUuid();
  next.sessions.prepend({next.selected,
                         ChatScope::from(model, target),
                         {},
                         {},
                         QDateTime::currentMSecsSinceEpoch(),
                         {}});
  return commit(std::move(next));
}

ChatSessions::Result ChatSessions::select(QUuid id) {
  if (!id.isNull() && !find(id))
    return std::unexpected(stale());
  auto next = state;
  next.selected = id;
  return commit(std::move(next));
}

ChatSessions::Result ChatSessions::remove(QUuid id) {
  auto next = state;
  if (!next.sessions.removeIf([id](const auto &s) { return s.id == id; }))
    return std::unexpected(stale());
  if (next.selected == id)
    next.selected = QUuid{};
  return commit(std::move(next));
}

ChatSessions::Result ChatSessions::rename(QUuid id, const QString &title,
                                          ChatModelRef model) {
  const auto safe = label(title, &model.value);
  if (safe.isEmpty())
    return std::unexpected(QCoreApplication::translate(
        "ChatSessions", "请使用不含敏感信息的简短标题，最多 80 个字符。"));
  auto next = state;
  auto *s = next.find(id);
  if (!s)
    return std::unexpected(stale());
  s->title = safe;
  s->updatedMs = QDateTime::currentMSecsSinceEpoch();
  return commit(std::move(next));
}

bool ChatSessions::canKeepDraft(const QString &text, const Model &model) {
  return !displayText(text, &model).isEmpty();
}

ChatSessions::Result ChatSessions::setDraft(QUuid id, const QString &text,
                                            ChatModelRef model) {
  auto next = state;
  auto *s = next.find(id);
  if (!s || id != state.selected || s->scope.modelKey != modelKeyFor(model))
    return std::unexpected(stale());
  const auto value = displayText(text, &model.value);
  if (value == s->draft)
    return {};
  s->draft = value;
  if (!next.retention.drafts) {
    // 草稿未获准保存，输入时不触碰磁盘，也不延长磁盘记录的保留期。
    state = std::move(next);
    return {};
  }
  s->updatedMs = QDateTime::currentMSecsSinceEpoch();
  return commit(std::move(next));
}

ChatSessions::Result ChatSessions::begin(QUuid id, const Message &question,
                                         ChatModelRef model) {
  auto next = state;
  auto *s = next.find(id);
  if (!s || id != state.selected || !pending.isNull() ||
      s->scope.modelKey != modelKeyFor(model) || question.id.isNull() ||
      question.role != Role::User || question.text.trimmed().isEmpty())
    return std::unexpected(stale());
  const auto text = displayText(question.text, &model.value);
  if (s->title.isEmpty()) {
    auto title = text.simplified().left(36);
    if (!title.isEmpty() && title.back().isHighSurrogate())
      title.chop(1);
    s->title = title;
  }
  s->draft.clear();
  s->turns.append(ChatTurn{text, {}, true});
  if (s->turns.size() > maxTurns)
    s->turns.removeFirst();
  s->updatedMs = QDateTime::currentMSecsSinceEpoch();
  if (auto result = commit(std::move(next)); !result)
    return result;
  pending = question.id;
  return {};
}

ChatSessions::Result ChatSessions::finish(QUuid id, const History &history,
                                          ChatModelRef model) {
  const auto &messages = history.messages();
  const auto lastUser =
      std::find_if(messages.crbegin(), messages.crend(),
                   [](const auto &m) { return m.role == Role::User; });
  auto next = state;
  auto *s = next.find(id);
  if (!s || id != state.selected || s->scope.modelKey != modelKeyFor(model) ||
      pending.isNull() || lastUser == messages.crend() ||
      lastUser->id != pending || messages.last().role != Role::Assistant ||
      !messages.last().calls.isEmpty() || s->turns.isEmpty() ||
      !s->turns.last().interrupted)
    return std::unexpected(stale());
  auto &turn = s->turns.last();
  if (turn.question != displayText(lastUser->text, &model.value))
    return std::unexpected(stale());
  if (!privateContext(history, model.value))
    turn.answer = displayText(messages.last().text, &model.value);
  turn.interrupted = false;
  s->updatedMs = QDateTime::currentMSecsSinceEpoch();
  if (auto result = commit(std::move(next)); !result)
    return result;
  interrupt();
  return {};
}
} // namespace zml::agent
