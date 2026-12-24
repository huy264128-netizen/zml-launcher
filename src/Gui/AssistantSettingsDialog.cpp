#include "Gui/AssistantSettingsDialog.hpp"
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QVBoxLayout>

using namespace zml::agent;
namespace {
using State = AssistantSettings::State;

QLabel *hint(const QString &text, QWidget *parent) {
  auto *label = new QLabel(text, parent);
  label->setTextFormat(Qt::PlainText);
  label->setWordWrap(true);
  label->setTextInteractionFlags(Qt::TextSelectableByMouse);
  return label;
}
} // namespace

AssistantSettingsDialog::AssistantSettingsDialog(AssistantSettings &settings,
                                                 QWidget *parent)
    : QDialog(parent), settings(settings) {
  setObjectName("assistantSettingsDialog");
  setWindowTitle(tr("AI 助手设置"));
  resize(580, 460);
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(22, 18, 22, 18);
  layout->setSpacing(12);
  auto *title = hint(tr("连接模型服务"), this);
  auto font = title->font();
  font.setBold(true);
  font.setPointSize(font.pointSize() + 4);
  title->setFont(font);
  layout->addWidget(title);
  layout->addWidget(hint(tr("对话和所选实例的只读查询结果会发送给此服务。更换服务、模型或密钥会停止当前回复并开始新对话。"), this));
  auto *warning = new QHBoxLayout;
  loadError = hint({}, this);
  loadError->setObjectName("assistantLoadError");
  retry = new QPushButton(tr("重新读取"), this);
  retry->setObjectName("retryAssistantSettings");
  warning->addWidget(loadError, 1);
  warning->addWidget(retry);
  layout->addLayout(warning);

  fields = new QWidget(this);
  auto *form = new QFormLayout(fields);
  form->setContentsMargins(0, 0, 0, 0);
  form->setVerticalSpacing(10);
  form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
  protocol = new QComboBox(fields);
  protocol->setObjectName("assistantProtocol");
  protocol->addItem("OpenAI Responses", int(Protocol::Responses));
  protocol->addItem("Gemini", int(Protocol::Gemini));
  form->addRow(tr("协议"), protocol);
  auto *address = new QHBoxLayout;
  url = new QLineEdit(fields);
  url->setObjectName("assistantBaseUrl");
  url->setAccessibleName(tr("API 根地址"));
  defaults = new QPushButton(tr("默认地址"), fields);
  defaults->setObjectName("resetAssistantUrl");
  address->addWidget(url, 1);
  address->addWidget(defaults);
  form->addRow(tr("API 根地址"), address);
  form->addRow(QString{}, hint(tr("填写含版本的 HTTPS 地址。本机服务可用 http://127.0.0.1:端口/v1。"), fields));
  name = new QLineEdit(fields);
  name->setObjectName("assistantModelId");
  name->setPlaceholderText(tr("服务商提供的模型 ID"));
  form->addRow(tr("模型 ID"), name);
  auto *credentials = new QHBoxLayout;
  key = new QLineEdit(fields);
  key->setObjectName("assistantApiKey");
  key->setAccessibleName(tr("API 密钥"));
  key->setEchoMode(QLineEdit::Password);
  noKey = new QCheckBox(tr("不使用密钥"), fields);
  noKey->setObjectName("assistantNoKey");
  credentials->addWidget(key, 1);
  credentials->addWidget(noKey);
  form->addRow(tr("API 密钥"), credentials);
  auto *options = new QHBoxLayout;
  timeout = new QSpinBox(fields);
  timeout->setObjectName("assistantTimeout");
  timeout->setAccessibleName(tr("请求超时"));
  timeout->setRange(1, AssistantConfig::maxTimeoutSeconds);
  timeout->setSuffix(tr(" 秒"));
  timeout->setToolTip(tr("流式回复按读取空闲时间计时。每批工具也使用此时限。"));
  stream = new QCheckBox(tr("流式显示回复"), fields);
  stream->setObjectName("assistantStream");
  options->addWidget(timeout);
  options->addSpacing(14);
  options->addWidget(stream);
  options->addStretch();
  form->addRow(tr("请求超时"), options);
  layout->addWidget(fields);

  auto *testRow = new QHBoxLayout;
  check = new QPushButton(tr("测试连接"), this);
  check->setObjectName("testAssistantConnection");
  check->setAutoDefault(false);
  status = hint({}, this);
  status->setObjectName("assistantSettingsStatus");
  testRow->addWidget(check);
  testRow->addWidget(status, 1);
  layout->addLayout(testRow);
  layout->addWidget(hint(tr("测试仅发送“请只回复 OK”，可能产生费用。保存时密钥仅存入系统钥匙串，其余设置保存在本机。仅本次使用不会改动已保存的配置。"), this));
  layout->addStretch();
  auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, this);
  clear = buttons->addButton(tr("清除配置…"), QDialogButtonBox::DestructiveRole);
  clear->setObjectName("clearAssistantSettings");
  useOnce = buttons->addButton(tr("仅本次使用"), QDialogButtonBox::ActionRole);
  useOnce->setObjectName("useAssistantOnce");
  save = buttons->button(QDialogButtonBox::Save);
  save->setObjectName("saveAssistantSettings");
  save->setText(tr("保存"));
  save->setDefault(true);
  cancel = buttons->button(QDialogButtonBox::Cancel);
  cancel->setText(tr("取消"));
  layout->addWidget(buttons);

  connect(defaults, &QPushButton::clicked, this, [this] {
    url->setText(Model::defaultBaseUrl(Protocol(protocol->currentData().toInt())).toString());
  });
  connect(protocol, &QComboBox::currentIndexChanged, this, [this] {
    url->setText(Model::defaultBaseUrl(Protocol(protocol->currentData().toInt())).toString());
    key->setText({});
    noKey->setChecked(false);
    name->clear();
    edited();
  });
  connect(url, &QLineEdit::textChanged, this, [this] {
    // setText 同时重置撤销历史，避免把先前输入的密钥带到另一个地址。
    key->setText({});
    noKey->setChecked(false);
    edited();
  });
  connect(name, &QLineEdit::textChanged, this, &AssistantSettingsDialog::edited);
  connect(key, &QLineEdit::textChanged, this, &AssistantSettingsDialog::edited);
  connect(noKey, &QCheckBox::toggled, this, [this](bool checked) {
    key->setEnabled(!checked);
    if (checked)
      key->setText({});
    edited();
  });
  connect(timeout, &QSpinBox::valueChanged, this, &AssistantSettingsDialog::edited);
  connect(stream, &QCheckBox::toggled, this, &AssistantSettingsDialog::edited);
  connect(check, &QPushButton::clicked, this, &AssistantSettingsDialog::testConnection);
  connect(retry, &QPushButton::clicked, &settings, &AssistantSettings::reload);
  connect(save, &QPushButton::clicked, this, [this] { apply(false); });
  connect(useOnce, &QPushButton::clicked, this, [this] { apply(true); });
  connect(clear, &QPushButton::clicked, this, &AssistantSettingsDialog::clearConfig);
  connect(cancel, &QPushButton::clicked, this, &AssistantSettingsDialog::reject);
  connect(&settings, &AssistantSettings::stateChanged, this, [this] {
    if (!submitting && !this->settings.busy())
      populate();
    else
      refresh();
  });
  connect(&settings, &AssistantSettings::saveFinished, this, [this](const QString &error) {
    if (!submitting)
      return;
    submitting = false;
    if (error.isEmpty()) {
      key->setText({});
      accept();
    } else {
      feedback = error;
      refresh();
    }
  });
  settings.ensureLoaded();
  populate();
}

void AssistantSettingsDialog::populate() {
  const auto &config = settings.current();
  const QSignalBlocker block(protocol);
  protocol->setCurrentIndex(protocol->findData(int(config.model.protocol)));
  url->setText(config.model.baseUrl.toString(QUrl::FullyEncoded));
  name->setText(config.model.name);
  key->setText({});
  noKey->setChecked(false);
  stream->setChecked(config.stream);
  timeout->setValue(config.timeoutSeconds);
  edited();
}

AssistantConfig AssistantSettingsDialog::candidate() const {
  Model model{Protocol(protocol->currentData().toInt()),
              QUrl(url->text().trimmed(), QUrl::StrictMode),
              name->text().trimmed(), key->text().toUtf8()};
  const auto &old = settings.current().model;
  if (model.apiKey.isEmpty() && !noKey->isChecked() &&
      model.protocol == old.protocol && model.baseUrl == old.baseUrl)
    model.apiKey = old.apiKey;
  return {std::move(model), stream->isChecked(), timeout->value()};
}

void AssistantSettingsDialog::edited() {
  feedback.clear();
  refresh();
}

void AssistantSettingsDialog::refresh() {
  const auto draft = candidate();
  const auto &old = settings.current().model;
  const bool reuse = !old.apiKey.isEmpty() && draft.model.protocol == old.protocol &&
                     draft.model.baseUrl == old.baseUrl;
  noKey->setVisible(reuse);
  key->setPlaceholderText(reuse ? tr("已设置，留空沿用，输入新密钥可替换")
                               : tr("无需认证的服务可留空"));
  defaults->setEnabled(draft.model.baseUrl != Model::defaultBaseUrl(draft.model.protocol));
  const auto valid = draft.validate();
  const bool idle = !test && !settings.busy() && !submitting;
  const bool ready = settings.state() == State::Ready;
  fields->setEnabled(idle);
  loadError->setVisible(!settings.loadError().isEmpty());
  loadError->setText(settings.loadError());
  retry->setVisible(!settings.loadError().isEmpty());
  retry->setEnabled(idle);
  save->setEnabled(idle && ready && valid);
  useOnce->setEnabled(idle && valid);
  clear->setVisible(settings.hasSavedConfig() || settings.temporary());
  clear->setEnabled(idle && ready);
  cancel->setEnabled(!submitting);
  check->setText(test ? tr("停止测试") : tr("测试连接"));
  check->setEnabled(test || (idle && valid));
  if (settings.state() == State::Loading)
    status->setText(tr("正在读取助手配置…"));
  else if (submitting)
    status->setText(tr("正在保存助手配置…"));
  else if (test)
    status->setText(tr("正在等待模型回复…"));
  else if (!feedback.isEmpty())
    status->setText(feedback);
  else if (!valid)
    status->setText(valid.error());
  else
    status->setText(settings.temporary() ? tr("当前仅本次使用。") : tr("可先测试连接，或直接保存。"));
}

void AssistantSettingsDialog::apply(bool temporary) {
  submitting = true;
  if (!settings.apply(candidate(), temporary)) {
    submitting = false;
    refresh();
  }
}

void AssistantSettingsDialog::clearConfig() {
  if (QMessageBox::question(this, tr("清除助手配置"),
                            tr("清除当前模型和已保存的设置，并从系统钥匙串删除对应密钥？当前对话也会清空。"),
                            QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
    return;
  submitting = true;
  if (!settings.clear()) {
    submitting = false;
    refresh();
  }
}

void AssistantSettingsDialog::testConnection() {
  if (test) {
    test->cancel();
    return;
  }
  const auto draft = candidate();
  if (!draft.validate())
    return;
  History probe;
  if (!probe.append({Role::User, tr("请只回复 OK")}))
    return;
  test = new Agent(draft.model, this);
  connect(test, &Agent::finished, this, [this] {
    testFinished(tr("连接成功，模型已回复。"));
  });
  connect(test, &Agent::failed, this, [this](const QString &error) {
    testFinished(tr("测试失败，%1").arg(error));
  });
  connect(test, &Agent::canceled, this, [this] { testFinished(tr("已停止测试。")); });
  auto options = draft.options();
  options.maxToolRounds = 0;
  refresh();
  if (!test->start(std::move(probe), options))
    testFinished(tr("无法启动测试。"));
}

void AssistantSettingsDialog::testFinished(const QString &message) {
  test->deleteLater();
  test = nullptr;
  feedback = message;
  refresh();
}

void AssistantSettingsDialog::reject() {
  if (submitting)
    return;
  if (test)
    test->cancel();
  QDialog::reject();
}
