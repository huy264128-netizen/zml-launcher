#pragma once

#include "Agent/ChatGptAuth.hpp"
#include "Agent/ProviderOptions.hpp"
#include "Gui/SettingsPage.hpp"
#include <optional>

class AppContext;
class AssistantProviderFields;
class AssistantReasoningPicker;
class QCheckBox;
class QComboBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QMessageBox;
class QSpinBox;
class QTimer;
namespace zml::agent {
class Agent;
class AssistantSettings;
class ModelFetcher;
struct AssistantConfig;
} // namespace zml::agent

class AssistantSettingsSection final : public SettingsSection {
  Q_OBJECT
public:
  // 宿主权限只管模型配置与测试，不授予任何聊天工具权限。
  using CanConfigure = std::function<bool()>;
  using Bind = std::function<void(AssistantSettingsSection &)>;
  explicit AssistantSettingsSection(AppContext &context,
                                    CanConfigure canConfigure,
                                    QWidget *parent = nullptr);
  void refreshAccess();
  void setChatGptAuthEndpoints(zml::agent::ChatGptAuthEndpoints endpoints);

private:
  enum class Action {
    None,
    Save,
    SaveAs,
    Switch,
    Remove,
    Once,
    Clear,
    Test,
    Restore
  };
  // modelChanged 也包含只更换密钥的情况，无需把密钥复制到基线中。
  struct Baseline {
    quint64 revision = 0;
    int timeout = 60;
    bool stream = true, temporary = false, saved = false, missingKey = false;
    zml::agent::ProviderOptions limits;
    QString reasoningEffort;
    QUuid profile;
    bool operator==(const Baseline &) const = default;
  };

  [[nodiscard]] bool allowed() const;
  [[nodiscard]] Baseline snapshot() const;
  [[nodiscard]] zml::agent::AssistantConfig candidate() const;
  void populate();
  void edited();
  void serviceChanged();
  void updateControls();
  void discard();
  void confirm(Action action);
  void run(Action action);
  void saved(const QString &error);
  void testConnection(zml::agent::AssistantConfig draft);
  void testFinished(const QString &message, Error error = Error::None);
  void toggleChatGptLogin();
  void scheduleModelFetch(bool immediate = false);
  void startModelFetch();
  void cancelModelFetch(bool clearList = false);
  void setModelSuggestions(const QStringList &models);

  zml::agent::AssistantSettings &settings;
  CanConfigure canConfigure;
  Baseline baseline;
  quint64 revision = 0;
  bool dirty = false, sessionFallback = false;
  Action submitting = Action::None;
  bool submitted = false;
  Error failure = Error::None;
  QString feedback;
  QPointer<QMessageBox> confirmation;
  zml::agent::Agent *probe = nullptr;
  zml::agent::ChatGptAuth *chatgptAuth = nullptr;
  zml::agent::ModelFetcher *modelFetcher = nullptr;
  QTimer *fetchDebounce = nullptr;
  QByteArray lastFetchSignature;
  struct {
    std::optional<zml::agent::ChatGptTokens> tokens;
    bool explicitLogin = false;
  } draftChatGpt;

  QFormLayout *form = nullptr;
  QComboBox *protocol = nullptr, *modelBox = nullptr;
  QComboBox *profiles = nullptr, *presets = nullptr;
  QPushButton *saveAs = nullptr, *removeProfile = nullptr;
  AssistantProviderFields *advanced = nullptr;
  AssistantReasoningPicker *reasoning = nullptr;
  QUuid switchTo;
  QLineEdit *url = nullptr, *name = nullptr, *key = nullptr;
  QWidget *apiKeyRow = nullptr, *chatgptRow = nullptr;
  QPushButton *chatgptLogin = nullptr;
  QLabel *chatgptAccount = nullptr, *modelFetchHint = nullptr;
  QCheckBox *noKey = nullptr, *stream = nullptr;
  QSpinBox *timeout = nullptr;
  QLabel *status = nullptr, *notice = nullptr, *clearScope = nullptr;
  QWidget *clearRow = nullptr;
  QPushButton *defaults = nullptr, *check = nullptr, *retry = nullptr,
              *fallback = nullptr, *save = nullptr, *useOnce = nullptr,
              *cancel = nullptr, *clear = nullptr;
};

// context 与 ChatPage 使用同一实例，生命周期覆盖设置页及其惰性工厂。
[[nodiscard]] SettingsPage::Page
makeAssistantSettingsPage(AppContext &context,
                          AssistantSettingsSection::CanConfigure canConfigure,
                          AssistantSettingsSection::Bind bind = {});
