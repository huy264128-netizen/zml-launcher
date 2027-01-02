#include "LauncherSpacing_p.hpp"
#include "Gui/AssistantSettingsSection.hpp"
#include "AssistantProviderFields_p.hpp"
#include "AssistantReasoningPicker_p.hpp"
#include "Agent/AssistantSettings.hpp"
#include "Agent/ModelFetcher.hpp"
#include "AppContext/AppContext.hpp"
#include "LauncherIcon_p.hpp"
#include <QAbstractItemView>
#include <QCheckBox>
#include <QComboBox>
#include <QCompleter>
#include <QCryptographicHash>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTextDocument>
#include <QTimer>
#include <QVBoxLayout>
#include <utility>

using namespace zml::agent;
namespace {
using Phase = AssistantSettings::State;

QLabel *hint(const QString &text, QWidget *parent) {
  auto *label = new QLabel(text, parent);
  label->setTextFormat(Qt::PlainText);
  label->setWordWrap(true);
  label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  return label;
}

QPushButton *button(const QString &text, const QString &id, QWidget *parent) {
  auto *result = new QPushButton(text, parent);
  result->setObjectName(id);
  result->setAutoDefault(false);
  return result;
}

// 配置和模型 ID 可能很长，列表省略时仍可读取完整的原始文本。
void describeChoices(QComboBox *box) {
  for (int i = 0; i < box->count(); ++i) {
    const auto text = box->itemText(i);
    const auto tip =
        Qt::mightBeRichText(text) ? Qt::convertFromPlainText(text) : text;
    box->setItemData(i, tip, Qt::ToolTipRole);
    box->setItemData(i, text, Qt::AccessibleTextRole);
  }
}

bool sameService(const Model &first, const Model &second) {
  return first.protocol == second.protocol && first.baseUrl == second.baseUrl;
}

QByteArray fetchSignature(const Model &model) {
  QCryptographicHash hash(QCryptographicHash::Sha256);
  hash.addData(QByteArray::number(int(model.protocol)));
  hash.addData("|");
  hash.addData(model.normalizedBaseUrl().toString(QUrl::FullyEncoded).toUtf8());
  hash.addData("|");
  hash.addData(model.apiKey);
  hash.addData("|");
  hash.addData(model.accountId.toUtf8());
  return hash.result();
}
} // namespace

SettingsPage::Page
makeAssistantSettingsPage(AppContext &context,
                          AssistantSettingsSection::CanConfigure canConfigure,
                          AssistantSettingsSection::Bind bind) {
  return {"assistant", AssistantSettingsSection::tr("AI 助手"),
          LauncherIcon::make(LauncherIcon::Assistant), 50,
          [&context, canConfigure = std::move(canConfigure),
           bind = std::move(bind)](QWidget *parent) {
            auto *section =
                new AssistantSettingsSection(context, canConfigure, parent);
            if (bind)
              bind(*section);
            return section;
          },
          true};
}

AssistantSettingsSection::AssistantSettingsSection(AppContext &context,
                                                   CanConfigure canConfigure,
                                                   QWidget *parent)
    : SettingsSection(SaveMode::Managed, parent),
      settings(context.assistantSettings()),
      canConfigure(std::move(canConfigure)) {
  setObjectName("assistantSettingsSection");
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(LauncherSpacing::gap);
  auto *scroll = new QScrollArea(this);
  scroll->setObjectName("assistantSettingsScroll");
  scroll->setAccessibleName(tr("模型与连接设置"));
  scroll->setFrameShape(QFrame::NoFrame);
  scroll->setWidgetResizable(true);
  scroll->viewport()->setAutoFillBackground(false);
  auto *body = new QWidget(scroll);
  scroll->setWidget(body);
  body->setAutoFillBackground(false);
  layout->addWidget(scroll, 1);
  auto *column = new QVBoxLayout(body);
  column->setContentsMargins(0, 0, 4, 0);
  column->setSpacing(12);
  column->addWidget(
      hint(tr("消息和工具查询结果会发送给所选模型服务。ChatGPT 登录后自动保存凭据。手动输入的 API 密钥仅在保存配置时写入系统钥匙串。"),
           this));
  notice = hint({}, this);
  notice->setObjectName("assistantLoadError");
  column->addWidget(notice);
  auto *recovery = new QHBoxLayout;
  retry = button(tr("重新读取设置"), "retryAssistantSettings", this);
  fallback = button(tr("填写临时设置"), "assistantSessionFallback", this);
  recovery->addWidget(retry);
  recovery->addWidget(fallback);
  recovery->addStretch();
  column->addLayout(recovery);

  auto *fields = new QWidget(this);
  form = new QFormLayout(fields);
  form->setContentsMargins(0, 0, 0, 0);
  form->setSpacing(10);
  form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
  form->setRowWrapPolicy(QFormLayout::WrapLongRows);
  profiles = new QComboBox(fields);
  profiles->setObjectName("assistantProfiles");
  profiles->setAccessibleName(tr("切换模型配置"));
  profiles->setSizeAdjustPolicy(
      QComboBox::AdjustToMinimumContentsLengthWithIcon);
  profiles->setMinimumContentsLength(16);
  profiles->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
  profiles->view()->setTextElideMode(Qt::ElideMiddle);
  profiles->setPlaceholderText(tr("仅本次使用"));
  form->addRow(tr("已保存的配置"), profiles);
  protocol = new QComboBox(fields);
  protocol->setObjectName("assistantProtocol");
  protocol->setAccessibleName(tr("连接方式"));
  protocol->addItem("OpenAI Responses", int(Protocol::Responses));
  protocol->addItem("Gemini", int(Protocol::Gemini));
  protocol->addItem(tr("ChatGPT 登录"), int(Protocol::ChatGpt));
  protocol->addItem("OpenAI Chat Completions", int(Protocol::ChatCompletions));
  form->addRow(tr("连接方式"), protocol);
  presets = new QComboBox(fields);
  presets->setObjectName("assistantChatPreset");
  presets->setAccessibleName(tr("服务预设"));
  presets->setPlaceholderText(tr("自定义地址"));
  for (const auto &preset : Model::chatPresets())
    presets->addItem(preset.title, preset.baseUrl);
  form->addRow(tr("服务预设"), presets);
  modelBox = new QComboBox(fields);
  modelBox->setObjectName("assistantModelCombo");
  modelBox->setEditable(true);
  modelBox->setInsertPolicy(QComboBox::NoInsert);
  modelBox->setSizeAdjustPolicy(
      QComboBox::AdjustToMinimumContentsLengthWithIcon);
  modelBox->setMinimumContentsLength(24);
  modelBox->view()->setTextElideMode(Qt::ElideMiddle);
  if (auto *completer = modelBox->completer()) {
    completer->setCompletionMode(QCompleter::PopupCompletion);
    completer->setFilterMode(Qt::MatchContains);
    completer->setCaseSensitivity(Qt::CaseInsensitive);
    completer->popup()->setTextElideMode(Qt::ElideMiddle);
  }
  name = modelBox->lineEdit();
  name->setObjectName("assistantModelId");
  name->setAccessibleName(tr("模型 ID"));
  modelBox->setAccessibleName(name->accessibleName());
  name->setPlaceholderText(tr("选择或输入模型 ID"));
  form->addRow(tr("模型 ID"), modelBox);
  modelFetchHint = hint({}, fields);
  modelFetchHint->setObjectName("assistantModelFetchHint");
  modelFetchHint->setVisible(false);
  form->addRow(QString{}, modelFetchHint);
  reasoning = new AssistantReasoningPicker(fields);
  form->addRow(reasoning->accessibleName(), reasoning);
  auto *address = new QHBoxLayout;
  url = new QLineEdit(fields);
  url->setObjectName("assistantBaseUrl");
  url->setAccessibleName(tr("API 根地址"));
  defaults = button(tr("恢复默认地址"), "resetAssistantUrl", fields);
  address->addWidget(url, 1);
  address->addWidget(defaults);
  form->addRow(tr("API 根地址"), address);
  url->setPlaceholderText(tr("例如 http://127.0.0.1:8080/v1"));
  apiKeyRow = new QWidget(fields);
  auto *credentials = new QHBoxLayout(apiKeyRow);
  credentials->setContentsMargins(0, 0, 0, 0);
  key = new QLineEdit(apiKeyRow);
  key->setObjectName("assistantApiKey");
  key->setAccessibleName(tr("API 密钥"));
  key->setEchoMode(QLineEdit::Password);
  key->setInputMethodHints(Qt::ImhHiddenText | Qt::ImhSensitiveData |
                           Qt::ImhNoPredictiveText | Qt::ImhNoAutoUppercase);
  noKey = new QCheckBox(tr("不使用密钥"), apiKeyRow);
  noKey->setObjectName("assistantNoKey");
  credentials->addWidget(key, 1);
  credentials->addWidget(noKey);
  form->addRow(tr("API 密钥"), apiKeyRow);
  chatgptRow = new QWidget(fields);
  auto *chatgptLayout = new QHBoxLayout(chatgptRow);
  chatgptLayout->setContentsMargins(0, 0, 0, 0);
  chatgptLogin = button(tr("登录 ChatGPT…"), "chatgptLoginButton", chatgptRow);
  chatgptAccount = hint({}, chatgptRow);
  chatgptAccount->setObjectName("chatgptAccountStatus");
  chatgptLayout->addWidget(chatgptLogin);
  chatgptLayout->addWidget(chatgptAccount, 1);
  form->addRow(tr("ChatGPT 账号"), chatgptRow);
  auto *options = new QHBoxLayout;
  timeout = new QSpinBox(fields);
  timeout->setObjectName("assistantTimeout");
  timeout->setAccessibleName(tr("请求超时"));
  timeout->setRange(1, AssistantConfig::maxTimeoutSeconds);
  timeout->setSuffix(tr(" 秒"));
  stream = new QCheckBox(tr("边接收边显示回复"), fields);
  stream->setObjectName("assistantStream");
  options->addWidget(timeout);
  options->addSpacing(8);
  options->addWidget(stream);
  options->addStretch();
  form->addRow(tr("请求超时"), options);
  timeout->setToolTip(tr("开启边接收边显示后，连续这么长时间未收到新内容才会超时。"));
  column->addWidget(fields);
  // 独立按可用宽度计算高度，避免外层表单换行时裁掉展开后的说明。
  advanced = new AssistantProviderFields(body, [this] { edited(); });
  column->addWidget(advanced);

  auto *testRow = new QHBoxLayout;
  check = button(tr("测试连接…"), "testAssistantConnection", this);
  status = hint({}, this);
  status->setObjectName("assistantSettingsStatus");
  testRow->addWidget(check);
  testRow->addWidget(status, 1);
  column->addLayout(testRow);

  // 保存、另存与草稿操作始终可见。删除和清空仍放在正文，远离保存操作。
  auto *footer = new QWidget(this);
  footer->setObjectName("assistantSettingsActions");
  auto *actions = new QFormLayout(footer);
  actions->setContentsMargins(0, 4, 4, 0);
  actions->setRowWrapPolicy(QFormLayout::WrapLongRows);
  actions->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
  auto *persist = new QWidget(this);
  auto *savedActions = new QHBoxLayout(persist);
  // 组间距随保存组计入换行宽度，避免临界宽度下截断「仅本次使用」。
  const int gap = savedActions->spacing();
  savedActions->setContentsMargins(0, 0, gap, 0);
  actions->setHorizontalSpacing(0);
  auto *draftActions = new QHBoxLayout;
  draftActions->setSpacing(gap);
  save = button(tr("保存"), "saveAssistantSettings", this);
  save->setProperty("primary", true);
  useOnce = button(tr("仅本次使用…"), "useAssistantOnce", this);
  useOnce->setToolTip(tr("立即应用。关闭启动器后失效，下次启动使用原先保存的设置。"));
  cancel = button(tr("取消更改"), "discardAssistantSettings", this);
  savedActions->addWidget(save);
  saveAs = button(tr("另存为新配置…"), "addAssistantProfile", this);
  savedActions->addWidget(saveAs);
  draftActions->addWidget(useOnce);
  draftActions->addWidget(cancel);
  draftActions->addStretch();
  actions->addRow(persist, draftActions);
  layout->addWidget(footer);
  clearRow = new QWidget(this);
  auto *remove = new QHBoxLayout(clearRow);
  remove->setContentsMargins(0, 8, 0, 0);
  clear = button(tr("清除助手设置…"), "clearAssistantSettings", clearRow);
  clearScope = hint({}, clearRow);
  removeProfile =
      button(tr("删除当前配置…"), "removeAssistantProfile", clearRow);
  remove->addWidget(removeProfile);
  remove->addWidget(clear);
  remove->addWidget(clearScope, 1);
  column->addWidget(clearRow);
  column->addStretch();

  chatgptAuth = new ChatGptAuth(this);
  modelFetcher = new ModelFetcher(this);
  modelFetcher->setRefreshPool(settings.refreshPool());
  connect(&settings, &AssistantSettings::credentialWriteChanged, this,
          &AssistantSettingsSection::updateControls);
  fetchDebounce = new QTimer(this);
  fetchDebounce->setSingleShot(true);
  connect(fetchDebounce, &QTimer::timeout, this,
          &AssistantSettingsSection::startModelFetch);
  connect(modelFetcher, &ModelFetcher::fetched, this,
          [this](const QStringList &models) {
            setModelSuggestions(models);
            if (Protocol(protocol->currentData().toInt()) ==
                    Protocol::ChatGpt &&
                suggestAfterLogin && name->text().trimmed().isEmpty() &&
                !models.isEmpty()) {
              const QSignalBlocker blockName(name);
              name->setText(models.first());
              edited();
            }
            modelFetchHint->setText(
                models.isEmpty() ? tr("已获取模型列表，但未列出兼容模型。仍可手"
                                      "动输入模型 ID。")
                                 : tr("已获取 %1 个模型 ID，可选择或手动输入。")
                                       .arg(models.size()));
            modelFetchHint->setVisible(true);
            form->setRowVisible(modelFetchHint, true);
          });
  connect(&settings.refreshPool(), &ChatGptRefreshPool::signInRequired, this,
          &AssistantSettingsSection::updateControls);
  connect(modelFetcher, &ModelFetcher::tokenRefreshed, this,
          [this](const Model &updated) {
            if (Protocol(protocol->currentData().toInt()) != Protocol::ChatGpt)
              return;
            lastFetchSignature = fetchSignature(updated);
            updateControls();
          });
  connect(modelFetcher, &ModelFetcher::failed, this,
          [this](const QString &reason) {
            modelFetchHint->setText(
                tr("模型列表不可用，仍可手动输入模型 ID。%1").arg(reason));
            modelFetchHint->setVisible(true);
            form->setRowVisible(modelFetchHint, true);
          });
  connect(chatgptAuth, &ChatGptAuth::authenticated, this,
          [this](const ChatGptTokens &tokens) {
            const auto model = candidate().model;
            if (allowed() && baseline == snapshot() &&
                model.protocol == Protocol::ChatGpt &&
                settings.refreshPool().rejection(tokens.refreshToken).isEmpty()) {
              savingLogin = true;
              if (settings.saveChatGptLogin(model.baseUrl, tokens))
                return;
              savingLogin = false;
            }
            failure = Error::Save;
            feedback = tr("ChatGPT 登录未保存，请检查服务地址和设置状态后重新登录。");
            updateControls();
          });
  connect(&settings, &AssistantSettings::loginSaved, this,
          [this](bool committed, const QString &warning) {
            if (!std::exchange(savingLogin, false))
              return;
            if (committed) {
              // 登录只更换凭据，其他编辑仍以原配置为基线。
              baseline = snapshot();
              suggestAfterLogin = true;
              edited();
              scheduleModelFetch(true);
            }
            failure = !committed ? Error::Save
                     : warning.isEmpty() ? Error::None : Error::Operation;
            feedback = warning;
            updateControls();
          });
  connect(chatgptAuth, &ChatGptAuth::failed, this,
          [this](const QString &reason) {
            failure = Error::Operation;
            feedback = reason;
            updateControls();
          });
  connect(chatgptAuth, &ChatGptAuth::canceled, this, [this] {
    feedback = tr("已取消 ChatGPT 登录。");
    failure = Error::None;
    updateControls();
  });
  connect(chatgptLogin, &QPushButton::clicked, this,
          &AssistantSettingsSection::toggleChatGptLogin);

  const auto resetAddress = [this] {
    url->setText(
        Model::defaultBaseUrl(Protocol(protocol->currentData().toInt()))
            .toString(QUrl::FullyEncoded));
  };
  connect(defaults, &QPushButton::clicked, this, resetAddress);
  connect(profiles, &QComboBox::currentIndexChanged, this, [this](int index) {
    const auto id = profiles->itemData(index).toUuid();
    // 未经确认，表单仍绑定原配置，不能读取或预先使用目标配置的密钥。
    const QSignalBlocker block(profiles);
    profiles->setCurrentIndex(profiles->findData(settings.activeProfileId()));
    if (profiles->isEnabled() && !id.isNull() &&
        id != settings.activeProfileId()) {
      switchTo = id;
      confirm(Action::Switch);
    }
  });
  connect(presets, &QComboBox::currentIndexChanged, this, [this](int index) {
    if (index < 0 || !presets->isEnabled())
      return;
    const auto preset = Model::chatPresets().at(index);
    url->setText(preset.baseUrl.toString(QUrl::FullyEncoded));
    name->setText(preset.suggestedModel);
  });
  connect(protocol, &QComboBox::currentIndexChanged, this,
          [this, resetAddress] {
            if (chatgptAuth->busy())
              chatgptAuth->cancel();
            suggestAfterLogin = false;
            const QSignalBlocker blockUrl(url), blockModel(modelBox),
                blockName(name), blockKey(key), blockChoice(noKey);
            resetAddress();
            modelBox->clear();
            name->setText({});
            key->setText({});
            noKey->setChecked(false);
            reasoning->populate(candidate().model, {});
            edited();
            scheduleModelFetch();
          });
  // 输入模型 ID 或地址时保留仍可用的档位。
  const auto refreshEffort = [this] {
    reasoning->populate(candidate().model, reasoning->currentData().toString());
    edited();
  };
  connect(name, &QLineEdit::textChanged, this, refreshEffort);
  connect(url, &QLineEdit::textChanged, this, [this, refreshEffort] {
    // setText 同时重置撤销历史，不能带着草稿密钥切换地址。
    suggestAfterLogin = false;
    const QSignalBlocker blockKey(key), blockChoice(noKey);
    key->setText({});
    noKey->setChecked(false);
    refreshEffort();
    scheduleModelFetch();
  });
  connect(noKey, &QCheckBox::toggled, this, [this](bool checked) {
    const QSignalBlocker block(key);
    if (checked)
      key->setText({});
    edited();
    scheduleModelFetch();
  });
  connect(reasoning, &QComboBox::currentIndexChanged, this,
          &AssistantSettingsSection::edited);
  connect(key, &QLineEdit::textChanged, this, [this] {
    edited();
    scheduleModelFetch();
  });
  connect(timeout, &QSpinBox::valueChanged, this,
          &AssistantSettingsSection::edited);
  connect(stream, &QCheckBox::toggled, this, &AssistantSettingsSection::edited);
  connect(save, &QPushButton::clicked, this, [this] { run(Action::Save); });
  connect(saveAs, &QPushButton::clicked, this,
          [this] { confirm(Action::SaveAs); });
  connect(removeProfile, &QPushButton::clicked, this,
          [this] { confirm(Action::Remove); });
  connect(useOnce, &QPushButton::clicked, this,
          [this] { confirm(Action::Once); });
  connect(clear, &QPushButton::clicked, this,
          [this] { confirm(Action::Clear); });
  connect(cancel, &QPushButton::clicked, this,
          &AssistantSettingsSection::discard);
  connect(check, &QPushButton::clicked, this, [this] {
    if (probe)
      probe->cancel();
    else
      confirm(Action::Test);
  });
  connect(retry, &QPushButton::clicked, this, [this] {
    if (!allowed() || settings.state() == Phase::Unloaded ||
        (!state().writable && state().error != Error::Load))
      refreshAccess();
    else if (settings.temporary())
      confirm(Action::Restore);
    else
      run(Action::Restore);
  });
  connect(fallback, &QPushButton::clicked, this, [this] {
    if (allowed() && !dirty && settings.state() == Phase::LoadError) {
      sessionFallback = true;
      updateControls();
    }
  });
  connect(this, &SettingsSection::refreshRequested, this,
          &AssistantSettingsSection::refreshAccess);
  connect(&settings, &AssistantSettings::modelChanged, this,
          [this] { ++revision; });
  connect(&settings, &AssistantSettings::stateChanged, this,
          &AssistantSettingsSection::serviceChanged);
  connect(&settings, &AssistantSettings::saveFinished, this,
          &AssistantSettingsSection::saved);
  populate();
  updateControls();
}

bool AssistantSettingsSection::allowed() const {
  return canConfigure && canConfigure();
}

AssistantSettingsSection::Baseline AssistantSettingsSection::snapshot() const {
  const auto &current = settings.current();
  return {revision,
          current.timeoutSeconds,
          current.stream,
          settings.temporary(),
          settings.hasSavedConfig(),
          settings.missingKey(),
          current.limits,
          current.reasoningEffort,
          settings.activeProfileId()};
}

void AssistantSettingsSection::setChatGptAuthEndpoints(
    ChatGptAuthEndpoints endpoints) {
  settings.refreshPool().setEndpoints(endpoints);
  chatgptAuth->setEndpoints(std::move(endpoints));
}

void AssistantSettingsSection::populate() {
  if (chatgptAuth->busy())
    chatgptAuth->cancel();
  suggestAfterLogin = false;
  cancelModelFetch(true);
  const auto &current = settings.current();
  const QSignalBlocker blockProtocol(protocol), blockUrl(url),
      blockModel(modelBox), blockName(name), blockKey(key), blockNoKey(noKey),
      blockTimeout(timeout), blockStream(stream);
  const QSignalBlocker blockProfiles(profiles);
  profiles->clear();
  for (const auto &entry : settings.profiles())
    profiles->addItem(QStringLiteral("%1 · %2 · %3 · %4")
                          .arg(entry.modelId, entry.protocol, entry.baseUrl,
                               entry.id.toString(QUuid::WithoutBraces).left(8)),
                      entry.id);
  describeChoices(profiles);
  profiles->setCurrentIndex(profiles->findData(settings.activeProfileId()));
  // 有选中项时复用列表的中间省略。无选中项时保留组合框的占位提示。
  profiles->setLabelDrawingMode(profiles->currentIndex() >= 0
                                    ? QComboBox::LabelDrawingMode::UseDelegate
                                    : QComboBox::LabelDrawingMode::UseStyle);
  profiles->setToolTip(profiles->currentData(Qt::ToolTipRole).toString());
  profiles->setAccessibleDescription(profiles->currentText());
  advanced->populate(current.limits, current.model.toolMode);
  reasoning->populate(current.model, current.reasoningEffort);
  protocol->setCurrentIndex(protocol->findData(int(current.model.protocol)));
  url->setText(current.model.baseUrl.toString(QUrl::FullyEncoded));
  modelBox->clear();
  name->setText(current.model.name);
  key->setText({});
  noKey->setChecked(false);
  stream->setChecked(current.stream);
  timeout->setValue(current.timeoutSeconds);
  baseline = snapshot();
  dirty = false;
  feedback.clear();
  failure = Error::None;
  scheduleModelFetch();
}

AssistantConfig AssistantSettingsSection::candidate() const {
  const auto proto = Protocol(protocol->currentData().toInt());
  Model model{proto, QUrl(url->text().trimmed(), QUrl::StrictMode),
              name->text().trimmed(), key->text().toUtf8()};
  model.baseUrl = model.normalizedBaseUrl();
  const auto &old = settings.current().model;
  if (proto == Protocol::ChatGpt) {
    if (baseline == snapshot()) {
      const auto login = sameService(model, old)
          ? std::optional<Model>(old) : settings.savedLogin(model.baseUrl);
      if (login) {
        model.apiKey = login->apiKey;
        model.refreshToken = login->refreshToken;
        model.accountId = login->accountId;
        model.tokenExpiresAt = login->tokenExpiresAt;
        model.accountLabel = login->accountLabel;
      }
    }
  } else if (model.apiKey.isEmpty() && !noKey->isChecked() &&
             sameService(model, old) && baseline == snapshot()) {
    model.apiKey = old.apiKey;
  }
  model.toolMode = advanced->toolMode();
  return {std::move(model), stream->isChecked(), timeout->value(),
          advanced->limits(), reasoning->currentData().toString()};
}

void AssistantSettingsSection::edited() {
  if (confirmation)
    confirmation->reject();
  const auto &model = settings.current().model;
  dirty = baseline != snapshot() ||
          protocol->currentData().toInt() != int(model.protocol) ||
          url->text() != model.baseUrl.toString(QUrl::FullyEncoded) ||
          name->text() != model.name || !key->text().isEmpty() ||
          noKey->isChecked() ||
          stream->isChecked() != baseline.stream ||
          timeout->value() != baseline.timeout ||
          advanced->limits() != baseline.limits ||
          reasoning->currentData().toString() != baseline.reasoningEffort ||
          advanced->toolMode() != model.toolMode;
  feedback.clear();
  failure = Error::None;
  updateControls();
}

void AssistantSettingsSection::refreshAccess() {
  if (!allowed()) {
    if (confirmation)
      confirmation->reject();
    if (probe)
      probe->cancel();
    if (chatgptAuth->busy())
      chatgptAuth->cancel();
    cancelModelFetch(false);
  } else if (settings.state() == Phase::Unloaded) {
    settings.ensureLoaded();
  } else if (!dirty && !settings.busy() && !probe &&
             submitting == Action::None && !confirmation &&
             baseline != snapshot()) {
    populate();
  }
  updateControls();
}

void AssistantSettingsSection::serviceChanged() {
  if (submitting == Action::None) {
    if (confirmation)
      confirmation->reject();
    if (probe)
      probe->cancel();
    if (chatgptAuth->busy())
      chatgptAuth->cancel();
    if (settings.state() == Phase::Loading)
      sessionFallback = false;
    if (!dirty && !settings.busy())
      populate();
  }
  updateControls();
}

void AssistantSettingsSection::discard() {
  if (!dirty || state().busy || confirmation)
    return;
  populate();
  updateControls();
}

void AssistantSettingsSection::updateControls() {
  const auto phase = settings.state();
  const bool authorized = allowed();
  const bool loaded = phase == Phase::Ready;
  const bool readFailed = phase == Phase::LoadError;
  const bool temporary = settings.temporary();
  const bool sessionOnly = readFailed && (sessionFallback || temporary);
  const bool loggingIn = chatgptAuth && chatgptAuth->busy();
  // 只读加载可随窗口安全结束，写入、登录和可停止的测试才需要退出保护。
  const bool busy = submitting != Action::None || phase == Phase::Saving ||
                    probe || loggingIn;
  const bool conflict =
      dirty && baseline != snapshot() && submitting == Action::None;
  const bool writable = authorized && (loaded || sessionOnly) && !conflict;
  const bool editable = writable && !busy && !confirmation;
  const auto draft = candidate();
  const bool isChatGpt = draft.model.protocol == Protocol::ChatGpt;
  const bool same =
      sameService(draft.model, settings.current().model) && !conflict;
  const bool reuse = same && !settings.current().model.apiKey.isEmpty();
  const bool missing = same && settings.missingKey();
  const auto rejection = isChatGpt
      ? settings.refreshPool().rejection(draft.model.refreshToken) : QString{};
  auto valid = draft.validate();
  if (!rejection.isEmpty())
    valid = std::unexpected(rejection);
  if (valid && missing && draft.model.apiKey.isEmpty() && !noKey->isChecked())
    valid = std::unexpected(tr("请填写 API 密钥。若此服务无需密钥，请勾选「不使用密钥」。"));

  const bool chat = draft.model.protocol == Protocol::ChatCompletions;
  const bool multiple = profiles->count() > 1;
  form->setRowVisible(profiles, multiple || (temporary && profiles->count()));
  profiles->setEnabled(editable && loaded && !dirty);
  form->setRowVisible(presets, chat);
  presets->setEnabled(chat && editable);
  {
    const QSignalBlocker block(presets);
    presets->setCurrentIndex(presets->findData(draft.model.baseUrl));
  }
  advanced->setEnabled(editable);
  form->setRowVisible(apiKeyRow, !isChatGpt);
  form->setRowVisible(chatgptRow, isChatGpt);
  form->setRowVisible(modelFetchHint, !modelFetchHint->text().isEmpty());

  protocol->setEnabled(editable);
  modelBox->setEnabled(editable);
  reasoning->setEnabled(editable && reasoning->count() > 1);
  url->setEnabled(editable);
  defaults->setEnabled(editable &&
                       draft.model.baseUrl !=
                           Model::defaultBaseUrl(draft.model.protocol));
  noKey->setVisible(!isChatGpt && (reuse || missing) && !draft.requiresKey());
  noKey->setEnabled(editable);
  key->setEnabled(editable && !noKey->isChecked());
  key->setPlaceholderText(noKey->isChecked()    ? tr("不发送密钥")
                          : reuse               ? tr("留空沿用当前密钥")
                          : draft.requiresKey() ? tr("请输入 API 密钥")
                                                : tr("无需认证时可留空"));
  timeout->setEnabled(editable);
  stream->setEnabled(editable);
  stream->setToolTip(
      draft.model.capabilities().requiresStream
          ? tr("ChatGPT 登录始终接收流式响应。取消勾选后一次显示完整回复。")
          : tr("取消勾选后使用非流式请求。"));

  const bool chatGptSignedIn = isChatGpt && !draft.model.apiKey.isEmpty();
  chatgptLogin->setText(loggingIn         ? tr("取消登录")
                        : chatGptSignedIn ? tr("重新登录 ChatGPT…")
                                          : tr("登录 ChatGPT…"));
  chatgptLogin->setEnabled(
      loggingIn || (editable && loaded && draft.model.validateService()));
  chatgptAccount->setText(
      loggingIn ? tr("请在浏览器中完成 ChatGPT 登录…")
      : savingLogin ? tr("正在保存登录凭据…")
      : failure == Error::Save && !feedback.isEmpty() ? feedback
      : !rejection.isEmpty() ? tr("登录已失效，请重新登录")
      : chatGptSignedIn ? draft.model.accountLabel
                        : tr("登录后自动将凭据保存到系统钥匙串"));

  save->setEnabled(editable && loaded && valid && (dirty || temporary));
  saveAs->setVisible(settings.hasSavedConfig());
  saveAs->setEnabled(settings.hasSavedConfig() && save->isEnabled());
  removeProfile->setVisible(multiple && !temporary);
  removeProfile->setEnabled(multiple && !temporary && editable && loaded &&
                            !dirty);
  clear->setText(multiple ? tr("清除全部配置…") : tr("清除助手设置…"));
  useOnce->setEnabled(editable && dirty && valid);
  cancel->setEnabled(dirty && !busy && !confirmation);
  clearRow->setVisible(settings.hasStoredData() || temporary);
  clearScope->setText(dirty ? tr("请先保存或取消更改。")
                      : settings.hasStoredData()
                          ? tr("清除后，本机保存的助手设置和对应密钥也会移除。")
                          : tr("只清除本次启动器运行期间使用的临时设置。"));
  clear->setEnabled(editable && !dirty);
  check->setText(probe ? tr("停止测试") : tr("测试连接…"));
  check->setEnabled(probe || (editable && valid));
  retry->setVisible(canConfigure &&
                    (!authorized || readFailed || settings.missingKey() ||
                     (temporary && settings.hasSavedConfig())));
  retry->setText(!authorized ? tr("检查权限")
                 : temporary ? tr("恢复已保存配置…")
                             : tr("重新读取设置"));
  retry->setEnabled(!busy && !settings.busy() && !confirmation &&
                    (!authorized || !dirty));
  fallback->setVisible(authorized && readFailed && !sessionOnly && !dirty);
  fallback->setEnabled(!busy && !confirmation);

  QString warning;
  Error error = failure;
  if (!authorized) {
    warning = canConfigure
                  ? tr("当前没有配置或测试助手的权限。权限恢复后可重新检查。")
                  : tr("无法确认访问权限，暂时不能查看、更改或测试模型设置。");
  } else if (conflict) {
    warning =
        tr("助手设置已在其他位置更改。你的输入已保留。点击「取消更改」查看最新设置。");
    error = Error::Save;
  } else if (readFailed) {
    warning = settings.loadError() +
              (sessionOnly ? tr(" 现在只能选择「仅本次使用」，设置将在关闭启动器后失效。")
                           : tr(" 可点击「重新读取设置」，或选择「填写临时设置」。"));
    if (!sessionOnly)
      error = Error::Load;
  } else if (!rejection.isEmpty()) {
    warning = rejection;
  } else if (settings.missingKey()) {
    warning = settings.loadError();
  }
  notice->setText(warning);
  notice->setVisible(!warning.isEmpty());

  QString message;
  if (phase == Phase::Loading)
    message = tr("正在读取助手配置和系统钥匙串…");
  else if (loggingIn)
    message = tr("正在等待浏览器完成 ChatGPT 登录…");
  else if (savingLogin)
    message = tr("正在保存登录凭据…");
  else if (submitting == Action::Clear)
    message = tr("正在清除助手配置…");
  else if (submitting != Action::None || phase == Phase::Saving)
    message = tr("正在保存助手配置…");
  else if (probe)
    message = tr("正在等待模型回复…");
  else if (!feedback.isEmpty())
    message = feedback;
  else if (writable && !valid) {
    message = valid.error();
    if (dirty || settings.missingKey())
      error = Error::Validation;
  } else if (writable && dirty)
    message = tr("测试连接可能产生费用。测试不会保存更改。");
  else if (writable && temporary)
    message = tr("正在使用临时设置，关闭启动器后失效。");
  status->setText(message);
  setState(
      {.writable = writable, .dirty = dirty, .busy = busy, .error = error});
}

void AssistantSettingsSection::confirm(Action action) {
  if (confirmation || state().busy || !allowed()) {
    refreshAccess();
    return;
  }
  QString title, message, acceptText;
  switch (action) {
  case Action::SaveAs:
    title = tr("另存为新配置");
    message = tr("保留原配置并切换到新配置。密钥将单独保存在系统钥匙串中。");
    acceptText = tr("另存并切换");
    break;
  case Action::Switch:
    title = tr("切换模型配置");
    message = tr("切换到 %1。不会向新服务发送旧对话。")
                  .arg(profiles->itemText(profiles->findData(switchTo)));
    acceptText = tr("切换");
    break;
  case Action::Remove:
    title = tr("删除当前配置");
    message = tr("删除 %1 和对应的钥匙串密钥，并切换到 %2。")
                  .arg(profiles->itemText(0), profiles->itemText(1));
    acceptText = tr("删除并切换");
    break;
  case Action::Once:
    title = tr("仅本次使用");
    message = candidate().model.protocol == Protocol::ChatGpt
                  ? tr("模型设置仅本次生效。已保存的 ChatGPT 登录凭据会保留。")
                  : tr("立即使用这份配置和密钥，退出启动器后不再保留本次输入。已保存的设置和密钥保持不变。");
    acceptText = tr("仅本次使用");
    break;
  case Action::Clear:
    title = tr("清除助手设置");
    message = settings.hasStoredData()
                  ? tr("将清空当前对话，移除临时设置和已保存的模型设置，并尝试从系统钥匙串中删除相应密钥。")
                  : tr("将清空当前对话并移除临时设置，已保存的设置保持不变。");
    if (profiles->count() > 1)
      message +=
          tr("\n将清除全部 %1 份已保存的模型配置。").arg(profiles->count());
    acceptText = tr("清除设置");
    break;
  case Action::Restore:
    title = tr("恢复已保存配置");
    message = tr("重新读取本机设置。读取成功后，当前临时配置和密钥不再使用。");
    acceptText = tr("恢复");
    break;
  case Action::Test: {
    title = tr("测试助手连接");
    auto origin = candidate().model.baseUrl;
    origin.setPath({});
    message = tr("将使用当前模型和登录信息向 %1 发送一条测试消息，请模型回复 OK。不会发送对话历史、"
                 "实例信息或工具列表。服务商可能计费。")
                  .arg(origin.toString(QUrl::FullyEncoded));
    acceptText = tr("发送测试请求");
    break;
  }
  case Action::Save:
  case Action::None:
    return;
  }
  if (action == Action::Switch || action == Action::SaveAs ||
      action == Action::Remove)
    message += tr("\n将停止回复并清空当前对话。");
  if (action == Action::Once || action == Action::Restore)
    message += tr("\n更换服务、模型或密钥会停止正在生成的回复，并清空当前对话。");

  auto *box = new QMessageBox(QMessageBox::Question, title, {},
                              QMessageBox::Cancel, this);
  box->setAttribute(Qt::WA_DeleteOnClose);
  box->setTextFormat(Qt::PlainText);
  box->setText(message);
  box->button(QMessageBox::Cancel)->setText(tr("取消"));
  box->setDefaultButton(QMessageBox::Cancel);
  const bool destructive = action == Action::Clear || action == Action::Remove;
  auto *accept =
      box->addButton(acceptText, destructive ? QMessageBox::DestructiveRole
                                             : QMessageBox::AcceptRole);
  confirmation = box;
  connect(box, &QDialog::finished, this, [this, box, accept, action] {
    confirmation.clear();
    if (box->clickedButton() == accept)
      run(action);
    else
      updateControls();
  });
  updateControls();
  box->open();
}

void AssistantSettingsSection::run(Action action) {
  // 确认期间可能另有入口改了模型、凭据、会话范围或写权限。
  updateControls();
  if (!allowed() || settings.busy() || state().busy || confirmation ||
      (dirty && baseline != snapshot()))
    return;
  if (action == Action::Restore) {
    if (!dirty)
      settings.reload();
    return;
  }
  if (!canWrite() || (action == Action::Save && !save->isEnabled()) ||
      (action == Action::SaveAs && !saveAs->isEnabled()) ||
      (action == Action::Remove && !removeProfile->isEnabled()) ||
      (action == Action::Switch &&
       (!profiles->isEnabled() || profiles->findData(switchTo) < 0)) ||
      (action == Action::Once && !useOnce->isEnabled()) ||
      (action == Action::Test && !check->isEnabled()) ||
      (action == Action::Clear &&
       (!clear->isEnabled() ||
        (!settings.hasStoredData() && !settings.temporary()))))
    return;
  feedback.clear();
  failure = Error::None;
  cancelModelFetch(false);
  if (action == Action::Test) {
    testConnection(candidate());
    return;
  }
  submitting = action;
  updateControls();
  // setState 会同步通知宿主。再次检查基线后才认领接下来的 saveFinished，
  // 不能误认宿主在通知期间完成的另一次提交。apply/clear 也可能同步结束。
  submitted = allowed() && !settings.busy() && baseline == snapshot();
  const auto submit = [&] {
    switch (action) {
    case Action::Switch:
      return settings.selectProfile(switchTo);
    case Action::Remove:
      return settings.removeCurrentProfile();
    case Action::SaveAs:
      return settings.addProfile(candidate());
    case Action::Clear:
      return settings.clear();
    case Action::Save:
    case Action::Once:
      return settings.apply(candidate(), action == Action::Once);
    default:
      return false;
    }
  };
  const bool accepted = submitted && submit();
  if (!accepted) {
    submitting = Action::None;
    submitted = false;
    if (!dirty && !settings.busy())
      populate();
    failure = Error::Save;
    feedback = tr("助手服务未接受更改，请检查权限和当前设置后重试。");
    updateControls();
  }
}

void AssistantSettingsSection::saved(const QString &error) {
  if (!std::exchange(submitted, false))
    return;
  const auto action = std::exchange(submitting, Action::None);
  if (!error.isEmpty() && baseline == snapshot()) {
    failure = Error::Save;
    feedback = error;
  } else {
    // 服务先发布配置，再删除旧密钥。清理失败也不能把已提交内容当成草稿。
    populate();
    if (!error.isEmpty()) {
      failure = Error::Operation;
      feedback = error;
    } else if (action != Action::Save) {
      feedback = action == Action::Clear ? tr("助手配置已清除。")
                 : action == Action::Once
                     ? tr("已应用临时设置，关闭启动器后失效。")
                 : action == Action::Switch ? tr("已切换模型配置。")
                 : action == Action::Remove ? tr("已删除原配置并切换模型。")
                                            : tr("已保存并应用助手配置。");
    }
  }
  updateControls();
}

void AssistantSettingsSection::testConnection(AssistantConfig draft) {
  History input;
  Message request;
  request.role = Role::User;
  request.text = QStringLiteral("请只回复 OK");
  if (!input.append(std::move(request))) {
    testFinished(tr("无法准备测试请求。"), Error::Operation);
    return;
  }
  auto options = draft.options();
  options.maxToolRounds = 0;
  options.stillSelected = [this] {
    return allowed() && !settings.busy() && baseline == snapshot();
  };
  probe = new Agent(std::move(draft.model), this);
  probe->setRefreshPool(settings.refreshPool());
  connect(probe, &Agent::finished, this,
          [this] { testFinished(tr("连接成功，模型已回复。")); });
  connect(probe, &Agent::failed, this, [this](const QString &error) {
    testFinished(tr("连接测试失败。%1").arg(error), Error::Operation);
  });
  connect(probe, &Agent::canceled, this,
          [this] { testFinished(tr("已停止测试。")); });
  updateControls();
  if (!probe->start(std::move(input), std::move(options)))
    testFinished(tr("无法启动测试。"), Error::Operation);
}

void AssistantSettingsSection::testFinished(const QString &message,
                                            Error error) {
  if (probe)
    std::exchange(probe, nullptr)->deleteLater();
  failure = error;
  feedback = message;
  updateControls();
}

void AssistantSettingsSection::toggleChatGptLogin() {
  if (chatgptAuth->busy()) {
    chatgptAuth->cancel();
    return;
  }
  if (!allowed() || state().busy || confirmation)
    return;
  cancelModelFetch(false);
  feedback.clear();
  failure = Error::None;
  chatgptAuth->signIn();
  updateControls();
}

void AssistantSettingsSection::scheduleModelFetch(bool immediate) {
  if (!allowed() || settings.busy() || submitting != Action::None || probe ||
      (chatgptAuth && chatgptAuth->busy())) {
    cancelModelFetch(false);
    return;
  }
  const auto draft = candidate();
  const bool canFetch =
      draft.model.validateService() && draft.model.modelsEndpoint().isValid() &&
      (draft.model.protocol == Protocol::ChatGpt
           ? (!draft.model.apiKey.isEmpty() ||
              !draft.model.refreshToken.isEmpty())
           : (!draft.requiresKey() || !draft.model.apiKey.isEmpty()));
  if (!canFetch || (draft.model.protocol == Protocol::ChatGpt &&
                    !settings.refreshPool().rejection(draft.model.refreshToken).isEmpty())) {
    cancelModelFetch(true);
    return;
  }
  const auto sig = fetchSignature(draft.model);
  if (sig == lastFetchSignature)
    return;
  lastFetchSignature = sig;
  fetchDebounce->stop();
  modelFetcher->cancel();
  setModelSuggestions({});
  modelFetchHint->clear();
  modelFetchHint->setVisible(false);
  form->setRowVisible(modelFetchHint, false);
  fetchDebounce->start(immediate ? 0 : 450);
}

void AssistantSettingsSection::startModelFetch() {
  if (!allowed() || settings.busy() || submitting != Action::None || probe ||
      (chatgptAuth && chatgptAuth->busy()))
    return;
  const auto draft = candidate();
  if (fetchSignature(draft.model) != lastFetchSignature)
    return;
  if (!modelFetcher->fetch(draft.model))
    return;
  modelFetchHint->setText(tr("正在自动获取可用模型…"));
  modelFetchHint->setVisible(true);
  form->setRowVisible(modelFetchHint, true);
}

void AssistantSettingsSection::cancelModelFetch(bool clearList) {
  if (fetchDebounce)
    fetchDebounce->stop();
  if (modelFetcher)
    modelFetcher->cancel();
  lastFetchSignature.clear();
  if (clearList) {
    setModelSuggestions({});
    if (modelFetchHint) {
      modelFetchHint->clear();
      modelFetchHint->setVisible(false);
      if (form)
        form->setRowVisible(modelFetchHint, false);
    }
  }
}

void AssistantSettingsSection::setModelSuggestions(const QStringList &models) {
  if (!modelBox || !name)
    return;
  const QString currentText = name->text();
  const int cursor = name->cursorPosition();
  const QSignalBlocker blockCombo(modelBox), blockEdit(name);
  modelBox->clear();
  if (!models.isEmpty()) {
    modelBox->addItems(models);
    describeChoices(modelBox);
  }
  name->setText(currentText);
  name->setCursorPosition(qMin(cursor, currentText.size()));
}
