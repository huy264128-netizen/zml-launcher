#pragma once

#include "Agent/ProviderOptions.hpp"
#include "Agent/ChatGptAuth.hpp"
#include <memory>

class QDir;
template <typename T> class ArrayConfigManager;

namespace zml::agent {

struct AssistantConfig {
  static constexpr int maxTimeoutSeconds = 600;
  Model model;
  bool stream = true;
  int timeoutSeconds = 60;
  ProviderOptions limits;
  QString reasoningEffort;

  [[nodiscard]] bool requiresKey() const;
  [[nodiscard]] RunOptions options() const;
  [[nodiscard]] std::expected<void, QString> validate() const;
};

// 全局设置和聊天页共用。首次使用助手时才读取钥匙串。
class AssistantSettings final : public QObject {
  Q_OBJECT
public:
  enum class State { Unloaded, Loading, Ready, LoadError, Saving };
  explicit AssistantSettings(const QDir &directory, QObject *parent = nullptr);
  ~AssistantSettings() override;

  [[nodiscard]] State state() const { return phase; }
  [[nodiscard]] bool busy() const {
    return phase == State::Loading || phase == State::Saving;
  }
  [[nodiscard]] const AssistantConfig &current() const { return active; }
  [[nodiscard]] bool temporary() const { return sessionOnly; }
  [[nodiscard]] bool hasSavedConfig() const;
  struct Profile {
    QUuid id;
    QString protocol, modelId, baseUrl; // 只公开非敏感元数据。
  };
  [[nodiscard]] QList<Profile> profiles() const;
  [[nodiscard]] QUuid activeProfileId() const { return profileId; }
  [[nodiscard]] bool missingKey() const;
  [[nodiscard]] bool configured() const;
  [[nodiscard]] QString loadError() const { return error; }
  ChatGptRefreshPool &refreshPool() {
    if (!renewals)
      renewals = new ChatGptRefreshPool(
          [this](const auto &previous, const auto &tokens, auto done) {
            renew(previous, tokens, std::move(done));
          }, this);
    return *renewals;
  }
  // 登录先按服务地址保存，首次选择模型时再把凭据关联到配置。
  bool saveChatGptLogin(const QUrl &service, const ChatGptTokens &tokens);
  [[nodiscard]] std::optional<Model> savedLogin(const QUrl &service) const;
  [[nodiscard]] bool hasStoredData() const;
  void ensureLoaded();
  void reload();
  // 接受操作后通过 saveFinished 报告结果，无需访问钥匙串时可能同步完成。
  bool apply(AssistantConfig candidate, bool onlyThisSession = false);
  bool addProfile(AssistantConfig candidate);
  bool selectProfile(const QUuid &id);
  bool removeCurrentProfile();
  bool clear();

signals:
  void stateChanged();
  void credentialWriteChanged();
  void loginSaved(bool committed, const QString &warning);
  void modelChanged();
  void saveFinished(const QString &error);

private:
  Q_SIGNAL void writeAvailable();
  struct Record;
  void renew(const QByteArray &previous, const ChatGptTokens &tokens,
             ChatGptRefreshPool::Completion done);
  ChatGptRefreshPool *renewals = nullptr;
  bool save(AssistantConfig candidate, bool onlyThisSession, bool asNew);
  void setState(State next);
  void activate(AssistantConfig config, bool temporary);
  void commit(AssistantConfig next);

  State phase = State::Unloaded;
  QString error;
  AssistantConfig active;
  bool sessionOnly = false;
  QUuid profileId;
  QList<Record> stored, staging;
  std::unique_ptr<ArrayConfigManager<Record>> manager;
};

} // namespace zml::agent
