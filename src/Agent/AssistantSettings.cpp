#include "Agent/AssistantSettings.hpp"
#include "AppContext/ConfigManager.hpp"
#include <QCoreApplication>
#include <QCryptographicHash>

namespace zml::agent {

bool AssistantConfig::requiresKey() const {
  return model.protocol == Protocol::ChatGpt ||
         model.baseUrl.host() == Model::defaultBaseUrl(model.protocol).host();
}

RunOptions AssistantConfig::options() const {
  return {.timeoutMs = timeoutSeconds * 1000, .stream = stream};
}

std::expected<void, QString> AssistantConfig::validate() const {
  if (auto result = model.validate(); !result)
    return result;
  if (model.apiKey.isEmpty() && requiresKey())
    return std::unexpected(model.protocol == Protocol::ChatGpt
                               ? QCoreApplication::translate("Agent", "请先登录 ChatGPT 账号。")
                               : QCoreApplication::translate("Agent", "此服务需要 API 密钥。"));
  if (timeoutSeconds < 1 || timeoutSeconds > maxTimeoutSeconds)
    return std::unexpected(QCoreApplication::translate("Agent", "请求超时必须在 1 到 600 秒之间。"));
  return {};
}

struct AssistantSettings::Record {
  QUuid uuid;
  QString protocol, baseUrl, modelId, keyRef, apiKey;
  bool stream = true;
  int timeoutSeconds = 60;

  static void configureConfig(ArrayConfigManager<Record> &config) {
    config.setKeychainNamespace("ZMinecraftLauncher", "assistant");
    config.rollbackNewSecretsOnFailure();
    config.bindKeychainIdentity("uuid", &Record::uuid);
    config.bind("protocol", &Record::protocol);
    config.bind("baseUrl", &Record::baseUrl);
    config.bind("modelId", &Record::modelId);
    config.bind("stream", &Record::stream);
    config.bind("timeoutSeconds", &Record::timeoutSeconds);
    config.bind("keyRef", &Record::keyRef);
    config.bindKeychain("apiKey", &Record::apiKey, [](const Record &item) {
      if (item.keyRef == "none" || QUuid(item.keyRef).isNull())
        return QString{};
      // 即使手动更改了 JSON 中的地址，也不能在新服务上沿用原密钥。
      const auto scope =
          QJsonDocument(QJsonArray{item.protocol, item.baseUrl, item.keyRef})
              .toJson(QJsonDocument::Compact);
      return QString::fromLatin1(
          QCryptographicHash::hash(scope, QCryptographicHash::Sha256).toHex());
    });
  }

  std::optional<AssistantConfig> decode() const {
    if ((protocol != "responses" && protocol != "gemini" &&
         protocol != "chatgpt") ||
        (keyRef != "none" && QUuid(keyRef).isNull()))
      return {};
    const auto proto = protocol == "gemini"    ? Protocol::Gemini
                       : protocol == "chatgpt" ? Protocol::ChatGpt
                                               : Protocol::Responses;
    Model model{proto, QUrl(baseUrl, QUrl::StrictMode), modelId, {}};
    if (proto == Protocol::ChatGpt) {
      if (!apiKey.isEmpty()) {
        const auto doc = QJsonDocument::fromJson(apiKey.toUtf8());
        if (doc.isObject()) {
          const auto obj = doc.object();
          model.apiKey = obj["access_token"].toString().toUtf8();
          model.refreshToken = obj["refresh_token"].toString().toUtf8();
          model.accountId = obj["account_id"].toString();
          model.tokenExpiresAt = obj["expires_at"].toInteger(0);
          model.accountLabel = obj["email"].toString();
        } else {
          model.apiKey = apiKey.toUtf8();
        }
      }
    } else {
      model.apiKey = apiKey.toUtf8();
    }
    if (!model.validate() || timeoutSeconds < 1 ||
        timeoutSeconds > AssistantConfig::maxTimeoutSeconds)
      return {};
    model.baseUrl = model.normalizedBaseUrl();
    return AssistantConfig{std::move(model), stream, timeoutSeconds};
  }
};

AssistantSettings::AssistantSettings(const QDir &directory, QObject *parent)
    : QObject(parent), manager(std::make_unique<ArrayConfigManager<Record>>(
                           directory.filePath("assistant.json"), staging)) {}

AssistantSettings::~AssistantSettings() = default;

bool AssistantSettings::hasSavedConfig() const { return !stored.isEmpty(); }

bool AssistantSettings::missingKey() const {
  return !sessionOnly && hasSavedConfig() && active.model.apiKey.isEmpty() &&
         (stored.first().keyRef != "none" || active.requiresKey());
}

bool AssistantSettings::configured() const {
  return !active.model.name.isEmpty() && (sessionOnly || error.isEmpty());
}

void AssistantSettings::setState(State next) {
  phase = next;
  emit stateChanged();
}

void AssistantSettings::activate(AssistantConfig config, bool temporary) {
  const bool changed = active.model != config.model;
  active = std::move(config);
  sessionOnly = temporary;
  if (changed)
    emit modelChanged();
}

void AssistantSettings::ensureLoaded() {
  if (phase == State::Unloaded)
    reload();
}

void AssistantSettings::reload() {
  if (busy())
    return;
  setState(State::Loading);
  staging.clear();
  manager->readAsync([this](bool ok, const QString &) {
    error.clear();
    std::optional<AssistantConfig> loaded;
    if (!ok) {
      error = tr(
          "无法读取助手配置。请检查 assistant.json 和系统钥匙串，然后重试。");
    } else if (staging.size() > 1 ||
               (!staging.isEmpty() && !(loaded = staging.first().decode()))) {
      error = tr("assistant.json 中的模型配置无效，请修正文件后重试。");
    }
    if (!error.isEmpty()) {
      staging.clear();
      stored.clear();
      // 重新读取失败时，保留仍可用的临时配置及其对话。
      if (!sessionOnly)
        activate({}, false);
      setState(State::LoadError);
    } else {
      stored = std::move(staging);
      activate(loaded.value_or(AssistantConfig{}), false);
      if (missingKey())
        error = tr("未找到此服务的密钥，请重新填写并保存。");
      setState(State::Ready);
    }
  });
}

bool AssistantSettings::apply(AssistantConfig candidate, bool onlyThisSession) {
  if (phase != State::Ready && !(onlyThisSession && phase == State::LoadError))
    return false;
  auto &model = candidate.model;
  if (auto valid = candidate.validate(); !valid) {
    emit saveFinished(valid.error());
    return true;
  }
  model.baseUrl = model.normalizedBaseUrl();
  if (onlyThisSession) {
    activate(std::move(candidate), true);
    emit stateChanged();
    emit saveFinished({});
    return true;
  }
  Record item = stored.value(0);
  if (item.uuid.isNull())
    item.uuid = QUuid::createUuid();
  QString key;
  if (model.protocol == Protocol::ChatGpt) {
    if (!model.apiKey.isEmpty()) {
      QJsonObject secret{
          {"access_token", QString::fromUtf8(model.apiKey)},
          {"refresh_token", QString::fromUtf8(model.refreshToken)},
          {"account_id", model.accountId},
          {"expires_at", model.tokenExpiresAt},
          {"email", model.accountLabel}};
      key = QString::fromUtf8(
          QJsonDocument(secret).toJson(QJsonDocument::Compact));
    }
  } else {
    key = QString::fromUtf8(model.apiKey);
  }
  const auto protocol = model.protocol == Protocol::Gemini    ? "gemini"
                        : model.protocol == Protocol::ChatGpt ? "chatgpt"
                                                              : "responses";
  const auto baseUrl = model.baseUrl.toString(QUrl::FullyEncoded);
  // 换密钥时使用新条目，避免 JSON 提交失败时覆盖原有密钥。
  if (key.isEmpty())
    item.keyRef = "none";
  else if (key != item.apiKey || baseUrl != item.baseUrl ||
           protocol != item.protocol)
    item.keyRef = QUuid::createUuid().toString(QUuid::WithoutBraces);
  item.apiKey = key;
  item.protocol = protocol;
  item.baseUrl = baseUrl;
  item.modelId = model.name;
  item.stream = candidate.stream;
  item.timeoutSeconds = candidate.timeoutSeconds;
  staging = {std::move(item)};
  commit(std::move(candidate));
  return true;
}

bool AssistantSettings::clear() {
  if (sessionOnly && !hasSavedConfig() && !busy()) {
    activate({}, false);
    emit stateChanged();
    emit saveFinished({});
    return true;
  }
  if (phase != State::Ready)
    return false;
  staging.clear();
  commit({});
  return true;
}

void AssistantSettings::commit(AssistantConfig next) {
  setState(State::Saving);
  manager->writeAsync(
      [this, next = std::move(next)](bool ok, const QString &) mutable {
        if (!ok && !manager->lastWriteCommitted()) {
          staging.clear();
          setState(State::Ready);
          emit saveFinished(
              tr("保存失败，请检查文件权限和系统钥匙串。也可选择仅本次使用。"));
          return;
        }
        stored = std::move(staging);
        error.clear();
        activate(std::move(next), false);
        setState(State::Ready);
        emit saveFinished(
            ok ? QString{}
               : tr("配置已更新，但未能删除旧密钥。请检查系统钥匙串。"));
      },
      stored);
}
} // namespace zml::agent
