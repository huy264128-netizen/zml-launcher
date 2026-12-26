#include "Gui/AssistantSettingsSection.hpp"
#include "Agent/AssistantSettings.hpp"
#include "Agent/ModelFetcher.hpp"
#include "AppContext/AppContext.hpp"
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QCompleter>
#include <QCryptographicHash>
#include <QFormLayout>
#include <QIconEngine>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTimer>
#include <QVBoxLayout>
#include <utility>

using namespace zml::agent;
namespace {
using Phase = AssistantSettings::State;

// 与启动器顶栏图标一样，绘制时取当前主题及选中态的前景色。
class ChatIcon final : public QIconEngine {
public:
  QIconEngine *clone() const override { return new ChatIcon; }

  void paint(QPainter *p, const QRect &rect, QIcon::Mode mode,
             QIcon::State) override {
    const auto palette = QApplication::palette();
    const bool dark = palette.base().color().lightness() <
                      palette.text().color().lightness();
    const auto accent = palette.highlight().color();
    const auto target = dark ? QColor(Qt::white) : palette.text().color();
    const float ratio = dark ? 0.36f : 0.20f;
    const QColor selectedColor = QColor::fromRgbF(
        accent.redF() + (target.redF() - accent.redF()) * ratio,
        accent.greenF() + (target.greenF() - accent.greenF()) * ratio,
        accent.blueF() + (target.blueF() - accent.blueF()) * ratio);
    const auto color = mode == QIcon::Selected
                           ? selectedColor
                           : palette.windowText().color();
    p->save();
    p->setRenderHint(QPainter::Antialiasing);
    p->setBrush(Qt::NoBrush);
    p->translate(rect.topLeft());
    p->scale(rect.width() / 20., rect.height() / 20.);
    p->setPen(QPen(color, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    QPainterPath outline;
    outline.moveTo(5, 2.5);
    outline.lineTo(15, 2.5);
    outline.quadTo(18, 2.5, 18, 5.5);
    outline.lineTo(18, 12);
    outline.quadTo(18, 15, 15, 15);
    outline.lineTo(9, 15);
    outline.lineTo(4.5, 18);
    outline.lineTo(4.5, 15);
    outline.quadTo(2, 15, 2, 12);
    outline.lineTo(2, 5.5);
    outline.quadTo(2, 2.5, 5, 2.5);
    p->drawPath(outline);
    for (int x : {6, 10, 14})
      p->drawPoint(x, 9);
    p->restore();
  }
};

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
          QIcon(new ChatIcon), 50,
          [&context, canConfigure = std::move(canConfigure),
           bind = std::move(bind)](QWidget *parent) {
            auto *section =
                new AssistantSettingsSection(context, canConfigure, parent);
            if (bind)
              bind(*section);
            return section;
          }};
}

AssistantSettingsSection::AssistantSettingsSection(AppContext &context,
                                                   CanConfigure canConfigure,
                                                   QWidget *parent)
    : SettingsSection(SaveMode::Managed, parent),
      settings(context.assistantSettings()),
      canConfigure(std::move(canConfigure)) {
  setObjectName("assistantSettingsSection");
  auto *column = new QVBoxLayout(this);
  column->setContentsMargins(0, 0, 4, 0);
  column->setSpacing(12);
  column->addWidget(
      hint(tr("对话和查询结果会发送给所选服务。更换服务、模型或密钥会停止回复并"
              "开始新对话。工具权限在聊天页单独管理。"),
           this));
  notice = hint({}, this);
  notice->setObjectName("assistantLoadError");
  column->addWidget(notice);
  auto *recovery = new QHBoxLayout;
  retry = button(tr("重新读取"), "retryAssistantSettings", this);
  fallback = button(tr("填写临时配置"), "assistantSessionFallback", this);
  recovery->addWidget(retry);
  recovery->addWidget(fallback);
  recovery->addStretch();
  column->addLayout(recovery);

  fields = new QWidget(this);
  form = new QFormLayout(fields);
  form->setContentsMargins(0, 0, 0, 0);
  form->setSpacing(10);
  form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
  form->setRowWrapPolicy(QFormLayout::WrapLongRows);
  protocol = new QComboBox(fields);
  protocol->setObjectName("assistantProtocol");
  protocol->setAccessibleName(tr("服务商协议"));
  protocol->addItem("OpenAI Responses", int(Protocol::Responses));
  protocol->addItem("Gemini", int(Protocol::Gemini));
  protocol->addItem(tr("ChatGPT 登录"), int(Protocol::ChatGpt));
  form->addRow(tr("服务商协议"), protocol);
  modelBox = new QComboBox(fields);
  modelBox->setObjectName("assistantModelCombo");
  modelBox->setEditable(true);
  modelBox->setInsertPolicy(QComboBox::NoInsert);
  modelBox->setSizeAdjustPolicy(
      QComboBox::AdjustToMinimumContentsLengthWithIcon);
  modelBox->setMinimumContentsLength(24);
  if (auto *completer = modelBox->completer()) {
    completer->setCompletionMode(QCompleter::PopupCompletion);
    completer->setFilterMode(Qt::MatchContains);
    completer->setCaseSensitivity(Qt::CaseInsensitive);
  }
  name = modelBox->lineEdit();
  name->setObjectName("assistantModelId");
  name->setAccessibleName(tr("模型 ID"));
  name->setPlaceholderText(tr("输入或从自动获取的列表选择模型 ID"));
  form->addRow(tr("模型 ID"), modelBox);
  modelFetchHint = hint({}, fields);
  modelFetchHint->setObjectName("assistantModelFetchHint");
  modelFetchHint->setVisible(false);
  form->addRow(QString{}, modelFetchHint);
  auto *address = new QHBoxLayout;
  url = new QLineEdit(fields);
  url->setObjectName("assistantBaseUrl");
  url->setAccessibleName(tr("API 根地址"));
  defaults = button(tr("默认地址"), "resetAssistantUrl", fields);
  address->addWidget(url, 1);
  address->addWidget(defaults);
  form->addRow(tr("API 根地址"), address);
  form->addRow(
      QString{},
      hint(tr("填写带版本的根地址，例如 http://127.0.0.1:8080/v1"), fields));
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
  stream = new QCheckBox(tr("流式显示回复"), fields);
  stream->setObjectName("assistantStream");
  options->addWidget(timeout);
  options->addSpacing(8);
  options->addWidget(stream);
  options->addStretch();
  form->addRow(tr("请求超时"), options);
  form->addRow(
      QString{},
      hint(tr("流式按读取空闲时间计时。关闭后使用阻塞模式，等待完整回复。"),
           fields));
  updateHintColors();
  column->addWidget(fields);

  auto *testRow = new QHBoxLayout;
  check = button(tr("测试连接…"), "testAssistantConnection", this);
  status = hint({}, this);
  status->setObjectName("assistantSettingsStatus");
  testRow->addWidget(check);
  testRow->addWidget(status, 1);
  column->addLayout(testRow);

  column->addWidget(hint(tr("保存时密钥只写入系统钥匙串。仅本次使用会立即切换模"
                            "型，退出后恢复原设置。"),
                         this));
  auto *actions = new QHBoxLayout;
  save = button(tr("保存…"), "saveAssistantSettings", this);
  save->setProperty("primary", true);
  useOnce = button(tr("仅本次使用…"), "useAssistantOnce", this);
  cancel = button(tr("取消更改"), "discardAssistantSettings", this);
  actions->addWidget(save);
  actions->addWidget(useOnce);
  actions->addWidget(cancel);
  actions->addStretch();
  column->addLayout(actions);
  clearRow = new QWidget(this);
  auto *remove = new QHBoxLayout(clearRow);
  remove->setContentsMargins(0, 8, 0, 0);
  clear = button(tr("清除配置…"), "clearAssistantSettings", clearRow);
  clearScope = hint({}, clearRow);
  remove->addWidget(clear);
  remove->addWidget(clearScope, 1);
  column->addWidget(clearRow);
  column->addStretch();

  chatgptAuth = new ChatGptAuth(this);
  modelFetcher = new ModelFetcher(this);
  fetchDebounce = new QTimer(this);
  fetchDebounce->setSingleShot(true);
  connect(fetchDebounce, &QTimer::timeout, this,
          &AssistantSettingsSection::startModelFetch);
  connect(modelFetcher, &ModelFetcher::fetched, this,
          [this](const QStringList &models) {
            setModelSuggestions(models);
            if (Protocol(protocol->currentData().toInt()) ==
                    Protocol::ChatGpt &&
                draftChatGpt.has_value() && name->text().trimmed().isEmpty() &&
                !models.isEmpty()) {
              name->setText(models.first());
            }
            modelFetchHint->setText(
                models.isEmpty()
                    ? tr("未返回可用模型，请手动输入模型 ID")
                    : tr("已自动获取 %1 个可用模型").arg(models.size()));
            modelFetchHint->setVisible(true);
            form->setRowVisible(modelFetchHint, true);
          });
  connect(modelFetcher, &ModelFetcher::tokenRefreshed, this,
          [this](const Model &updated) {
            if (Protocol(protocol->currentData().toInt()) != Protocol::ChatGpt)
              return;
            draftChatGpt = ChatGptTokens{updated.apiKey, updated.refreshToken,
                                         updated.accountId,
                                         updated.tokenExpiresAt,
                                         updated.accountLabel};
            lastFetchSignature = fetchSignature(updated);
            edited();
          });
  connect(modelFetcher, &ModelFetcher::failed, this,
          [this](const QString &reason) {
            modelFetchHint->setText(
                tr("自动获取模型失败（%1），可手动输入模型 ID").arg(reason));
            modelFetchHint->setVisible(true);
            form->setRowVisible(modelFetchHint, true);
          });
  connect(chatgptAuth, &ChatGptAuth::authenticated, this,
          [this](const ChatGptTokens &tokens) {
            draftChatGpt = tokens;
            feedback = tr("ChatGPT 登录成功，正在自动获取可用模型…");
            failure = Error::None;
            edited();
            scheduleModelFetch(true);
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
  connect(protocol, &QComboBox::currentIndexChanged, this,
          [this, resetAddress] {
            if (chatgptAuth->busy())
              chatgptAuth->cancel();
            draftChatGpt.reset();
            const QSignalBlocker blockUrl(url), blockModel(modelBox),
                blockName(name), blockKey(key), blockChoice(noKey);
            resetAddress();
            modelBox->clear();
            name->setText({});
            key->setText({});
            noKey->setChecked(false);
            edited();
            scheduleModelFetch();
          });
  connect(url, &QLineEdit::textChanged, this, [this] {
    // setText 同时重置撤销历史，不能带着草稿密钥切换地址。
    draftChatGpt.reset();
    const QSignalBlocker blockKey(key), blockChoice(noKey);
    key->setText({});
    noKey->setChecked(false);
    edited();
    scheduleModelFetch();
  });
  connect(noKey, &QCheckBox::toggled, this, [this](bool checked) {
    const QSignalBlocker block(key);
    if (checked)
      key->setText({});
    edited();
    scheduleModelFetch();
  });
  connect(name, &QLineEdit::textChanged, this,
          &AssistantSettingsSection::edited);
  connect(key, &QLineEdit::textChanged, this, [this] {
    edited();
    scheduleModelFetch();
  });
  connect(timeout, &QSpinBox::valueChanged, this,
          &AssistantSettingsSection::edited);
  connect(stream, &QCheckBox::toggled, this, &AssistantSettingsSection::edited);
  connect(save, &QPushButton::clicked, this, [this] { confirm(Action::Save); });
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

void AssistantSettingsSection::changeEvent(QEvent *event) {
  SettingsSection::changeEvent(event);
  if (fields && (event->type() == QEvent::PaletteChange ||
                 event->type() == QEvent::StyleChange))
    updateHintColors();
}

void AssistantSettingsSection::updateHintColors() {
  // 某些主题只改了 Text 和 Base，保留的浅色主题占位符在深色背景上不可读。
  const auto ink = palette().color(QPalette::Text);
  const auto sheet =
      QStringLiteral(
          "QLineEdit { placeholder-text-color: rgba(%1, %2, %3, 174); }")
          .arg(ink.red())
          .arg(ink.green())
          .arg(ink.blue());
  if (sheet != fields->styleSheet())
    fields->setStyleSheet(sheet);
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
          settings.missingKey()};
}

void AssistantSettingsSection::setChatGptAuthEndpoints(
    ChatGptAuthEndpoints endpoints) {
  chatgptAuth->setEndpoints(std::move(endpoints));
}

void AssistantSettingsSection::populate() {
  if (chatgptAuth->busy())
    chatgptAuth->cancel();
  draftChatGpt.reset();
  cancelModelFetch(true);
  const auto &current = settings.current();
  const QSignalBlocker blockProtocol(protocol), blockUrl(url),
      blockModel(modelBox), blockName(name), blockKey(key), blockNoKey(noKey),
      blockTimeout(timeout), blockStream(stream);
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
    if (draftChatGpt.has_value()) {
      model.apiKey = draftChatGpt->accessToken;
      model.refreshToken = draftChatGpt->refreshToken;
      model.accountId = draftChatGpt->accountId;
      model.tokenExpiresAt = draftChatGpt->expiresAt;
      model.accountLabel = draftChatGpt->email;
    } else if (sameService(model, old) && baseline == snapshot()) {
      model.apiKey = old.apiKey;
      model.refreshToken = old.refreshToken;
      model.accountId = old.accountId;
      model.tokenExpiresAt = old.tokenExpiresAt;
      model.accountLabel = old.accountLabel;
    }
  } else if (model.apiKey.isEmpty() && !noKey->isChecked() &&
             sameService(model, old) && baseline == snapshot()) {
    model.apiKey = old.apiKey;
  }
  return {std::move(model), stream->isChecked(), timeout->value()};
}

void AssistantSettingsSection::edited() {
  if (confirmation)
    confirmation->reject();
  const auto &model = settings.current().model;
  dirty = baseline != snapshot() ||
          protocol->currentData().toInt() != int(model.protocol) ||
          url->text() != model.baseUrl.toString(QUrl::FullyEncoded) ||
          name->text() != model.name || !key->text().isEmpty() ||
          noKey->isChecked() || draftChatGpt.has_value() ||
          stream->isChecked() != baseline.stream ||
          timeout->value() != baseline.timeout;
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
  auto valid = draft.validate();
  if (valid && missing && draft.model.apiKey.isEmpty() && !noKey->isChecked())
    valid = std::unexpected(tr("请补填密钥或确认该服务不使用密钥。"));

  form->setRowVisible(apiKeyRow, !isChatGpt);
  form->setRowVisible(chatgptRow, isChatGpt);
  form->setRowVisible(modelFetchHint, !modelFetchHint->text().isEmpty());

  protocol->setEnabled(editable);
  modelBox->setEnabled(editable);
  url->setEnabled(editable);
  defaults->setEnabled(editable &&
                       draft.model.baseUrl !=
                           Model::defaultBaseUrl(draft.model.protocol));
  noKey->setVisible(!isChatGpt && (reuse || missing) && !draft.requiresKey());
  noKey->setEnabled(editable);
  key->setEnabled(editable && !noKey->isChecked());
  key->setPlaceholderText(noKey->isChecked()    ? tr("不发送密钥")
                          : reuse               ? tr("已设置，留空沿用")
                          : draft.requiresKey() ? tr("请输入 API 密钥")
                                                : tr("无需认证时可留空"));
  timeout->setEnabled(editable);
  stream->setEnabled(editable);

  const bool chatGptSignedIn = isChatGpt && !draft.model.apiKey.isEmpty();
  chatgptLogin->setText(loggingIn         ? tr("取消登录")
                        : chatGptSignedIn ? tr("重新登录 ChatGPT…")
                                          : tr("登录 ChatGPT…"));
  chatgptLogin->setEnabled(loggingIn || editable);
  chatgptAccount->setText(
      loggingIn ? tr("请在浏览器中完成 ChatGPT 登录…")
      : chatGptSignedIn
          ? (draft.model.accountLabel.isEmpty()
                 ? tr("已登录 ChatGPT")
                 : tr("已登录：%1").arg(draft.model.accountLabel))
          : tr("使用 ChatGPT 账号登录并自动获取可用模型"));

  save->setEnabled(editable && loaded && valid && (dirty || temporary));
  useOnce->setEnabled(editable && dirty && valid);
  cancel->setEnabled(dirty && !busy && !confirmation);
  clearRow->setVisible(settings.hasSavedConfig() || temporary);
  clearScope->setText(dirty ? tr("请先保存或取消更改。")
                      : settings.hasSavedConfig()
                          ? tr("同时移除已保存的配置和密钥。")
                          : tr("只移除本次临时配置。"));
  clear->setEnabled(editable && !dirty);
  check->setText(probe ? tr("停止测试") : tr("测试连接…"));
  check->setEnabled(probe || (editable && valid));
  retry->setVisible(canConfigure &&
                    (!authorized || readFailed || settings.missingKey() ||
                     (temporary && settings.hasSavedConfig())));
  retry->setText(!authorized ? tr("检查权限")
                 : temporary ? tr("恢复已保存配置…")
                             : tr("重新读取"));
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
        tr("助手设置已在其他位置更改。草稿已保留，请取消更改后查看最新设置。");
    error = Error::Save;
  } else if (readFailed) {
    warning = settings.loadError() +
              (sessionOnly ? tr(" 当前只能临时使用，不能写入文件。")
                           : tr(" 可重试或填写临时配置。"));
    if (!sessionOnly)
      error = Error::Load;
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
  } else if (writable)
    message = dirty       ? tr("测试可能计费，不会保存更改。")
              : temporary ? tr("当前仅本次使用。")
                          : tr("正在使用已保存配置。");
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
  case Action::Save:
    title = tr("保存助手配置");
    message = tr("替换本机已保存的模型设置并立即生效。密钥只存入系统钥匙串，原"
                 "配置不再使用的密钥会被删除。");
    acceptText = tr("保存");
    break;
  case Action::Once:
    title = tr("仅本次使用");
    message = tr("立即使用这份配置和密钥，退出启动器后失效。已保存的设置和密钥"
                 "保持不变。");
    acceptText = tr("仅本次使用");
    break;
  case Action::Clear:
    title = tr("清除助手配置");
    message = settings.hasSavedConfig()
                  ? tr("清空当前对话，移除本次及已保存的模型设置，并请求删除对"
                       "应的系统钥匙串密钥。")
                  : tr("清空当前对话并移除本次临时使用的配置，不改动磁盘。");
    acceptText = tr("清除");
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
    message = tr("将使用当前模型和认证设置向 %1 发送测试消息，要求模型回复 OK。"
                 "不会发送对话历史、实例信息或工具。服务商可能计费。")
                  .arg(origin.toString(QUrl::FullyEncoded));
    acceptText = tr("发送测试请求");
    break;
  }
  case Action::None:
    return;
  }
  if (action == Action::Save || action == Action::Once ||
      action == Action::Restore)
    message += tr("\n更换服务、模型或密钥将停止回复并清空当前对话。");

  auto *box = new QMessageBox(QMessageBox::Question, title, {},
                              QMessageBox::Cancel, this);
  box->setAttribute(Qt::WA_DeleteOnClose);
  box->setTextFormat(Qt::PlainText);
  box->setText(message);
  box->button(QMessageBox::Cancel)->setText(tr("取消"));
  box->setDefaultButton(QMessageBox::Cancel);
  auto *accept = box->addButton(acceptText, action == Action::Clear
                                                ? QMessageBox::DestructiveRole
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
      (action == Action::Once && !useOnce->isEnabled()) ||
      (action == Action::Test && !check->isEnabled()) ||
      (action == Action::Clear &&
       (!clear->isEnabled() ||
        (!settings.hasSavedConfig() && !settings.temporary()))))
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
  const bool accepted =
      submitted && (action == Action::Clear
                        ? settings.clear()
                        : settings.apply(candidate(), action == Action::Once));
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
    } else {
      feedback = action == Action::Clear  ? tr("助手配置已清除。")
                 : action == Action::Once ? tr("已应用，仅本次使用。")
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
  connect(probe, &Agent::finished, this,
          [this] { testFinished(tr("连接成功，模型已回复。")); });
  connect(probe, &Agent::failed, this, [this](const QString &error) {
    testFinished(tr("测试失败，%1").arg(error), Error::Operation);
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
  if (!canFetch) {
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
  if (!models.isEmpty())
    modelBox->addItems(models);
  name->setText(currentText);
  name->setCursorPosition(qMin(cursor, currentText.size()));
}
