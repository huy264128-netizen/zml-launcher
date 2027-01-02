#include "Agent/AssistantSettings.hpp"
#include "AppContext/ConfigManager.hpp"
#include <QCoreApplication>
#include <QCryptographicHash>

namespace zml::agent {

bool AssistantConfig::requiresKey() const {
  return model.capabilities().requiresKey;
}

RunOptions AssistantConfig::options() const {
  auto run = limits.options(stream, timeoutSeconds);
  run.reasoningEffort = reasoningEffort;
  return run;
}

std::expected<void, QString> AssistantConfig::validate() const {
  if (auto result = model.validate(); !result)
    return result;
  if (auto result = model.validateReasoningEffort(reasoningEffort); !result)
    return result;
  if (model.apiKey.isEmpty() && requiresKey())
    return std::unexpected(model.protocol == Protocol::ChatGpt
                               ? QCoreApplication::translate("Agent", "请先登录 ChatGPT 账号。")
                               : QCoreApplication::translate("Agent", "此服务需要 API 密钥。"));
  if (timeoutSeconds < 1 || timeoutSeconds > maxTimeoutSeconds)
    return std::unexpected(QCoreApplication::translate("Agent", "请求超时必须在 1 到 600 秒之间。"));
  return limits.validate();
}

static QString encodedKey(const Model &model) {
  if (model.protocol != Protocol::ChatGpt || model.apiKey.isEmpty())
    return QString::fromUtf8(model.apiKey);
  const QJsonObject secret{
      {"access_token", QString::fromUtf8(model.apiKey)},
      {"refresh_token", QString::fromUtf8(model.refreshToken)},
      {"account_id", model.accountId},
      {"expires_at", model.tokenExpiresAt},
      {"email", model.accountLabel}};
  return QString::fromUtf8(QJsonDocument(secret).toJson(QJsonDocument::Compact));
}

struct AssistantSettings::Record : ProviderOptions {
  QUuid uuid;
  QString protocol, baseUrl, modelId, keyRef, apiKey;
  bool loginOnly = false;
  bool stream = true;
  int timeoutSeconds = 60;
  int toolMode = int(ToolMode::Named);
  QString reasoningEffort;

  static void configureConfig(ArrayConfigManager<Record> &config) {
    config.setKeychainNamespace("ZMinecraftLauncher", "assistant");
    config.rollbackNewSecretsOnFailure();
    config.bindKeychainIdentity("uuid", &Record::uuid);
    config.bind("protocol", &Record::protocol);
    config.bind("baseUrl", &Record::baseUrl);
    config.bind("modelId", &Record::modelId);
    config.bind("loginOnly", &Record::loginOnly);
    config.bind("stream", &Record::stream);
    config.bind("timeoutSeconds", &Record::timeoutSeconds);
    config.bind("contextWindow", &Record::window);
    config.bind("outputReserve", &Record::reserve);
    config.bind("maxToolRounds", &Record::maxToolRounds);
    config.bind("toolMode", &Record::toolMode);
    config.bind("reasoningEffort", &Record::reasoningEffort);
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
    const auto proto = parseProtocol(protocol);
    if (!proto || !validate() || (keyRef != "none" && QUuid(keyRef).isNull()))
      return {};
    Model model{*proto, QUrl(baseUrl, QUrl::StrictMode), modelId, {}};
    model.toolMode = ToolMode(toolMode);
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
    if (loginOnly) {
      if (proto != Protocol::ChatGpt || !modelId.isEmpty() ||
          !model.validateService() || keyRef == "none")
        return {};
    } else if (!model.validate() || !model.validateReasoningEffort(reasoningEffort) ||
        timeoutSeconds < 1 ||
        timeoutSeconds > AssistantConfig::maxTimeoutSeconds)
      return {};
    model.baseUrl = model.normalizedBaseUrl();
    return AssistantConfig{std::move(model), stream, timeoutSeconds, *this,
                           reasoningEffort};
  }
};

AssistantSettings::AssistantSettings(const QDir &directory, QObject *parent)
    : QObject(parent), manager(std::make_unique<ArrayConfigManager<Record>>(
                           directory.filePath("assistant.json"), staging)) {}

AssistantSettings::~AssistantSettings() = default;

bool AssistantSettings::hasStoredData() const { return !stored.isEmpty(); }

bool AssistantSettings::hasSavedConfig() const {
  return !stored.isEmpty() && !stored.first().loginOnly;
}

std::optional<Model> AssistantSettings::savedLogin(const QUrl &service) const {
  for (const auto &record : stored) {
    if (!record.loginOnly || record.baseUrl != service.toString(QUrl::FullyEncoded))
      continue;
    if (auto login = record.decode(); login && !login->model.apiKey.isEmpty())
      return login->model;
  }
  return {};
}

QList<AssistantSettings::Profile> AssistantSettings::profiles() const {
  QList<Profile> out;
  for (const auto &item : stored)
    if (!item.loginOnly)
      out.append({item.uuid, item.protocol, item.modelId, item.baseUrl});
  return out;
}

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
  if (!busy())
    emit writeAvailable();
}

void AssistantSettings::activate(AssistantConfig config, bool temporary) {
  const auto id = temporary || !hasSavedConfig() ? QUuid{} : stored.first().uuid;
  // 会话绑定包含配置 ID。转为临时配置时 ID 也发生变化，即使模型和密钥相同。
  const bool changed = active.model != config.model || profileId != id;
  profileId = id;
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
    } else {
      // 首项为当前配置。旧版单条数组直接兼容。损坏条目不静默丢弃。
      bool reachedLogins = false;
      for (const auto &item : std::as_const(staging)) {
        auto decoded = item.decode();
        if (!decoded || (reachedLogins && !item.loginOnly)) {
          error = tr("assistant.json 中的模型配置无效，请修正文件后重试。");
          break;
        }
        reachedLogins = item.loginOnly;
        if (!loaded && !item.loginOnly)
          loaded = std::move(decoded);
      }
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

bool AssistantSettings::selectProfile(const QUuid &id) {
  if (phase != State::Ready || id.isNull() || profileId == id)
    return false;
  for (qsizetype i = 0; i < stored.size(); ++i) {
    if (stored.at(i).loginOnly || stored.at(i).uuid != id)
      continue;
    auto next = stored.at(i).decode();
    if (!next)
      return false;
    staging = stored;
    staging.move(i, 0);
    commit(std::move(*next));
    return true;
  }
  return false;
}

bool AssistantSettings::removeCurrentProfile() {
  if (phase != State::Ready || sessionOnly || stored.size() < 2 ||
      stored.at(1).loginOnly)
    return false;
  auto next = stored.at(1).decode();
  if (!next)
    return false;
  staging = stored.mid(1);
  commit(std::move(*next));
  return true;
}

bool AssistantSettings::apply(AssistantConfig candidate, bool onlyThisSession) {
  return save(std::move(candidate), onlyThisSession, false);
}

bool AssistantSettings::addProfile(AssistantConfig candidate) {
  return save(std::move(candidate), false, true);
}

bool AssistantSettings::save(AssistantConfig candidate, bool onlyThisSession,
                             bool asNew) {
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
  const auto key = encodedKey(model);
  const auto protocol = protocolId(model.protocol);
  const auto baseUrl = model.baseUrl.toString(QUrl::FullyEncoded);
  staging = stored;
  Record item = asNew || !hasSavedConfig() ? Record{} : stored.first();
  // 首次保存模型可直接接管已入钥匙串的登录条目。替换配置时保留配置 ID。
  if (model.protocol == Protocol::ChatGpt) {
    for (qsizetype i = 0; i < staging.size(); ++i) {
      const auto &login = staging.at(i);
      if (login.loginOnly && login.baseUrl == baseUrl && login.apiKey == key) {
        const auto saved = staging.takeAt(i);
        if (item.uuid.isNull())
          item = saved;
        break;
      }
    }
  }
  item.loginOnly = false;
  if (item.uuid.isNull())
    item.uuid = QUuid::createUuid();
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
  static_cast<ProviderOptions &>(item) = candidate.limits;
  item.toolMode = int(model.toolMode);
  item.reasoningEffort = candidate.reasoningEffort;
  if (asNew || !hasSavedConfig())
    staging.prepend(std::move(item));
  else
    staging.first() = std::move(item);
  commit(std::move(candidate));
  return true;
}

bool AssistantSettings::clear() {
  if (sessionOnly && !hasStoredData() && !busy()) {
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

bool AssistantSettings::saveChatGptLogin(const QUrl &service,
                                          const ChatGptTokens &tokens) {
  Model login{Protocol::ChatGpt, service, {}, {}};
  tokens.applyTo(login);
  login.baseUrl = login.normalizedBaseUrl();
  if (phase != State::Ready || login.apiKey.isEmpty() || !login.validateService())
    return false;

  const bool current = active.model.protocol == Protocol::ChatGpt &&
                       active.model.baseUrl == login.baseUrl;
  const bool replace = current && !sessionOnly && hasSavedConfig();
  const auto url = login.baseUrl.toString(QUrl::FullyEncoded);
  staging = stored;
  if (!replace) {
    staging.removeIf([&](const Record &item) {
      return item.loginOnly && item.baseUrl == url;
    });
    Record record;
    record.uuid = QUuid::createUuid();
    record.protocol = protocolId(Protocol::ChatGpt);
    record.baseUrl = url;
    record.loginOnly = true;
    staging.append(std::move(record));
  }
  auto &target = replace ? staging.first() : staging.last();
  target.keyRef = QUuid::createUuid().toString(QUuid::WithoutBraces);
  target.apiKey = encodedKey(login);
  phase = State::Saving;
  emit credentialWriteChanged();
  manager->writeAsync([this, current, login](bool ok, const QString &) {
    const bool committed = ok || manager->lastWriteCommitted();
    if (committed) {
      stored = std::move(staging);
      if (current) {
        auto next = active;
        const auto name = next.model.name;
        const auto mode = next.model.toolMode;
        next.model = login;
        next.model.name = name;
        next.model.toolMode = mode;
        error.clear();
        activate(std::move(next), sessionOnly);
      }
    } else {
      staging.clear();
    }
    phase = State::Ready;
    emit credentialWriteChanged();
    emit loginSaved(committed, ok ? QString{} : committed
        ? tr("配置已更新，但未能删除旧密钥。请检查系统钥匙串。")
        : tr("ChatGPT 登录未保存，请检查系统钥匙串和配置目录权限后重新登录。"));
    emit writeAvailable();
  }, stored);
  return true;
}

void AssistantSettings::renew(const QByteArray &previous,
                              const ChatGptTokens &tokens,
                              ChatGptRefreshPool::Completion done) {
  if (busy()) {
    connect(this, &AssistantSettings::writeAvailable, this,
            [this, previous, tokens, done = std::move(done)] {
              renew(previous, tokens, done);
            }, Qt::SingleShotConnection);
    return;
  }
  // 只更新仍使用本次旧令牌的配置。另存为的副本可能共享同一登录。
  const auto matches = [&](const Model &model) {
    return model.protocol == Protocol::ChatGpt && model.refreshToken == previous;
  };
  const bool currentMatches = matches(active.model);
  staging = stored;
  bool changed = false;
  for (auto &record : staging) {
    auto config = record.decode();
    if (!config || !matches(config->model))
      continue;
    tokens.applyTo(config->model);
    record.apiKey = encodedKey(config->model);
    record.keyRef = QUuid::createUuid().toString(QUuid::WithoutBraces);
    changed = true;
  }
  if (!changed) {
    staging.clear();
    if (currentMatches)
      tokens.applyTo(active.model);
    done({});
    return;
  }
  // 续期不改变模型或会话身份，不能触发 modelChanged 或普通表单保存回调。
  phase = State::Saving;
  emit credentialWriteChanged();
  manager->writeAsync([this, currentMatches, tokens, done = std::move(done)](
                          bool ok, const QString &) {
    // 旧令牌可能已经失效。即使落盘失败，也保留轮换结果供本进程重试。
    stored = std::move(staging);
    if (currentMatches)
      tokens.applyTo(active.model);
    QString warning;
    if (!ok)
      warning = manager->lastWriteCommitted()
                    ? tr("ChatGPT 令牌已更新，但未能删除旧密钥，请检查系统钥匙串。")
                    : tr("ChatGPT 令牌仅在本次运行中更新，请检查系统钥匙串和配置目录权限后重新保存。");
    phase = State::Ready;
    emit credentialWriteChanged();
    done(warning);
    emit writeAvailable();
  }, stored);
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
        if (missingKey())
          error = tr("未找到此服务的密钥，请重新填写并保存。");
        setState(State::Ready);
        emit saveFinished(
            ok ? QString{}
               : tr("配置已更新，但未能删除旧密钥。请检查系统钥匙串。"));
      },
      stored);
}
} // namespace zml::agent
