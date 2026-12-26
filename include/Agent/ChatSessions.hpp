#pragma once

#include "Agent/Model.hpp"
#include "File/HardLink.hpp"
#include <QDir>
#include <QUuid>
#include <expected>
#include <optional>

namespace zml::agent {
struct InstanceTarget;

// 非拥有引用。只比较当前配置，不保存凭据或其摘要。旧单配置设置没有 profileId。
struct ChatModelRef {
  const Model &value;
  QUuid profileId;

  ChatModelRef(const Model &model, QUuid id = {})
      : value(model), profileId(id) {}
  static ChatModelRef from(const auto &settings) {
    if constexpr (requires { settings.activeProfileId(); })
      return {settings.current().model, settings.activeProfileId()};
    return {settings.current().model};
  }
};

// 仅供本地展示和选择。这里没有可交给 Agent::start 的上下文，也没有审批状态。
struct ChatScope {
  QString instanceKey, modelKey;
  QString instanceName, modelName;

  static ChatScope from(ChatModelRef model, const InstanceTarget *target);
  [[nodiscard]] bool matchesInstance(const InstanceTarget *target) const;
  [[nodiscard]] bool matches(ChatModelRef model,
                             const InstanceTarget *target) const;
};

struct ChatTurn {
  QString question, answer; // 空文本表示因隐私或长度限制省略。
  bool interrupted = true;  // 显示中断提示，绝不从磁盘续跑。
};

struct ChatSession {
  QUuid id;
  ChatScope scope;
  QString title, draft;
  qint64 updatedMs = 0;
  QList<ChatTurn> turns;
};

struct ChatRetention {
  int days = 0; // 0 仅内存，其余可选 7、30、90 天。
  bool drafts = false;
  bool operator==(const ChatRetention &) const = default;
};

class ChatSessions final {
public:
  using Result = std::expected<void, QString>;
  static constexpr int maxSessions = 100;
  static constexpr int maxTurns = 100;

  // 未指定配置目录时只能使用内存。读取失败后保留原文件，不自动覆盖。
  [[nodiscard]] Result open(const QDir &profile);
  [[nodiscard]] bool hasProfile() const { return directoryId.has_value(); }
  [[nodiscard]] ChatRetention retention() const { return state.retention; }
  [[nodiscard]] QUuid selectedId() const { return state.selected; }
  [[nodiscard]] QList<QUuid> search(const QString &text = {}) const;
  // 返回的指针只在下一次修改前有效。
  [[nodiscard]] const ChatSession *find(QUuid id) const;
  [[nodiscard]] const ChatSession *selected() const {
    return find(selectedId());
  }

  [[nodiscard]] Result configure(ChatRetention policy);
  [[nodiscard]] Result create(ChatModelRef model, const InstanceTarget *target);
  [[nodiscard]] Result select(QUuid id); // 空 ID 回到空白页。
  [[nodiscard]] Result remove(QUuid id);
  [[nodiscard]] Result rename(QUuid id, const QString &title,
                              ChatModelRef model);
  [[nodiscard]] static bool canKeepDraft(const QString &text,
                                         const Model &model);
  [[nodiscard]] Result setDraft(QUuid id, const QString &text,
                                ChatModelRef model);

  // 只记一次用户提问和最终回答。关联 ID 仅在本次进程中有效。
  [[nodiscard]] Result begin(QUuid id, const Message &question,
                             ChatModelRef model);
  [[nodiscard]] Result finish(QUuid id, const History &history,
                              ChatModelRef model);
  void interrupt() { pending = QUuid{}; }

private:
  struct Snapshot {
    ChatRetention retention;
    QUuid selected;
    QList<ChatSession> sessions;
    ChatSession *find(QUuid id);
    bool prune();
    QByteArray encode() const;
    static std::expected<Snapshot, QString> decode(const QByteArray &data,
                                                   bool &migrated);
  };
  [[nodiscard]] Result commit(Snapshot next, bool force = false);
  [[nodiscard]] std::expected<QByteArray, QString> read() const;

  Snapshot state;
  QUuid pending;
  QDir directory;
  std::optional<FileIdentity> directoryId;
  QByteArray revision;
};
} // namespace zml::agent
