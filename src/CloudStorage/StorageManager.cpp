#include "CloudStorage/StorageManager.hpp"
#include "AppContext/ConfigManager.hpp"
#include "StorageOAuth_p.hpp"

#include <QTimer>
#include <algorithm>

namespace zml::storage {
namespace {
auto findAccount(const QList<StorageAccount> &accounts, const QUuid &id) {
    return std::ranges::find(accounts, id, &StorageAccount::uuid);
}

QList<StorageAccount> updated(QList<StorageAccount> accounts, StorageAccount item) {
    if (accounts.isEmpty()) item.isDefault = true;
    if (item.isDefault)
        for (auto &account : accounts) account.isDefault = false;
    const auto old = std::ranges::find(accounts, item.uuid, &StorageAccount::uuid);
    if (old == accounts.end()) accounts.append(std::move(item));
    else *old = std::move(item);
    return accounts;
}
} // namespace

StorageManager::StorageManager(const QDir &directory, QObject *parent)
    : QObject(parent), config(std::make_unique<ArrayConfigManager<StorageAccount>>(
          directory.filePath("storageAccounts.json"), staging)) {
    reload();
}

StorageManager::~StorageManager() {
    stopNetwork();
}

QList<StorageAccount> StorageManager::accounts() const {
    auto metadata = stored;
    for (auto &item : metadata) {
        item.password.clear();
        item.clientSecret.clear();
        item.refreshToken.clear();
        item.accessKeyId.clear();
        item.secretAccessKey.clear();
    }
    return metadata;
}

QUuid StorageManager::defaultAccountId() const {
    for (const auto &item : stored)
        if (item.isDefault) return item.uuid;
    return {};
}

std::optional<StorageCapabilities> StorageManager::capabilities(const QUuid &id) const {
    const auto it = reports.constFind(id);
    if (it == reports.cend() || it->expiry.hasExpired()) return std::nullopt;
    return it.value();
}

bool StorageManager::markUnsupported(const StorageCapabilities &snapshot, Capability feature) {
    const auto it = reports.find(snapshot.accountId);
    if (it == reports.end() || it->checkId != snapshot.checkId || it->expiry.hasExpired())
        return false;
    it->features[feature] = Support::Unsupported;
    if (feature == Capability::QuotaQuery) it->availableBytes.reset();
    emit capabilitiesChanged(snapshot.accountId);
    return true;
}

void StorageManager::changeState(State state) {
    current = state;
    emit stateChanged();
}

void StorageManager::stopNetwork() {
    if (auto *old = std::exchange(network, nullptr)) old->deleteLater();
}

void StorageManager::complete(const QUuid &id, QString error) {
    const auto completedId = id;
    activeId = QUuid{};
    checkingForSync = false;
    stopNetwork();
    changeState(readError.isEmpty() ? State::Ready : State::LoadError);
    emit finished(completedId, error);
}

bool StorageManager::reload() {
    if (busy()) return false;
    read({});
    return true;
}

void StorageManager::read(const QUuid &id, const QString &writeError) {
    reports.clear();
    syncTokens.clear();
    changeState(State::Loading);
    staging.clear();
    config->readAsync([this, id, writeError](bool ok, const QString &message) {
        readError = ok ? QString{} : (message.isEmpty() ? tr("无法读取存储账号。") : message);
        if (ok) {
            bool hasDefault = false;
            for (const auto &item : std::as_const(staging)) {
                if (const auto valid = item.validate(false); !valid) {
                    readError = valid.error();
                    break;
                }
                if (hasDefault && item.isDefault) {
                    readError = tr("存储账号配置中存在多个默认账号。");
                    break;
                }
                hasDefault |= item.isDefault;
            }
        }
        if (readError.isEmpty()) stored = std::move(staging);
        staging.clear();
        complete(id, readError.isEmpty() ? writeError : readError);
    });
}

void StorageManager::commit(const QUuid &id, QList<StorageAccount> next, std::function<void()> afterSave) {
    reports.remove(id);
    syncTokens.remove(id);
    changeState(State::Saving);
    staging = std::move(next);
    config->writeAsync([this, id, afterSave = std::move(afterSave)](bool ok, const QString &error) {
        if (!ok) {
            // Keychain 清理可能在 JSON 已提交后失败，必须重新读取实际状态。
            read(id, error.isEmpty() ? tr("无法保存存储账号。") : error);
            return;
        }
        stored = std::move(staging);
        if (afterSave) afterSave();
        else complete(id);
    }, stored);
}

bool StorageManager::save(StorageAccount account, bool authorize) {
    if (current != State::Ready) return false;
    const auto old = findAccount(stored, account.uuid);
    if (account.uuid.isNull()) {
        account.uuid = QUuid::createUuid();
    } else if (old == stored.cend() || old->provider != account.provider) {
        complete(account.uuid, tr("账号不存在或服务类型已改变，请新建账号。"));
        return true;
    } else if (old->credentialScope() == account.credentialScope()) {
        if (account.password.isEmpty()) account.password = old->password;
        if (account.accessKeyId.isEmpty()) account.accessKeyId = old->accessKeyId;
        if (account.secretAccessKey.isEmpty() && account.accessKeyId == old->accessKeyId)
            account.secretAccessKey = old->secretAccessKey;
        if (account.clientSecret.isEmpty()) account.clientSecret = old->clientSecret;
        if (!authorize && account.clientSecret == old->clientSecret) {
            account.refreshToken = old->refreshToken;
            account.grantedScopes = old->grantedScopes;
        }
    }
    account.name = account.name.trimmed();
    const auto id = account.uuid;
    if (auto valid = account.validate(!authorize); !valid) {
        complete(id, valid.error());
    } else if (authorize) {
        authenticate(std::move(account), true);
    } else {
        commit(id, updated(stored, std::move(account)));
    }
    return true;
}

bool StorageManager::remove(const QUuid &id) {
    if (current != State::Ready) return false;
    auto next = stored;
    if (!next.removeIf([&](const auto &item) { return item.uuid == id; })) {
        complete(id, tr("指定的存储账号不存在。"));
        return true;
    }
    if (defaultAccountId() == id && !next.isEmpty()) next.first().isDefault = true;
    commit(id, std::move(next));
    return true;
}

bool StorageManager::check(const QUuid &id, bool forSync) {
    if (current != State::Ready) return false;
    checkingForSync = forSync;
    reports.remove(id);
    syncTokens.remove(id);
    const auto it = findAccount(stored, id);
    if (it == stored.cend()) complete(id, tr("指定的存储账号不存在。"));
    else if (const auto valid = it->validate(); !valid) complete(id, valid.error());
    else if (it->usesOAuth()) authenticate(*it, false);
    else probe(*it, {});
    return true;
}

void StorageManager::authenticate(StorageAccount account, bool interactive) {
    activeId = account.uuid;
    reports.remove(activeId);
    syncTokens.remove(activeId);
    auto *session = network = new QNetworkAccessManager(this);
    auto *auth = new StorageOAuth(*session, session);
    changeState(State::Authorizing);
    if (session != network) return;
    auth->start(account, interactive, [this, session, account, interactive](auto tokens) mutable {
        if (session != network) return;
        stopNetwork();
        const auto id = account.uuid;
        if (!tokens) return complete(id, tokens.error());
        QStringList scopes;
        for (const auto &scope : std::as_const(tokens->access.scopes))
            scopes.append(QString::fromLatin1(scope));
        scopes.sort();
        const bool changed = account.refreshToken != tokens->refreshToken || account.grantedScopes != scopes;
        account.grantedScopes = std::move(scopes);
        account.refreshToken = tokens->refreshToken;
        if (auto valid = account.validate(); !valid) return complete(id, valid.error());
        if (interactive) {
            commit(id, updated(stored, std::move(account)));
        } else if (changed) {
            // 先保存平台轮换的 refresh token，再交给检测使用短期 access token。
            commit(id, updated(stored, account), [this, account, access = tokens->access] {
                probe(account, access);
            });
        } else {
            probe(account, tokens->access);
        }
    });
}

void StorageManager::probe(StorageAccount account, AccessGrant access) {
    activeId = account.uuid;
    auto *session = network = new QNetworkAccessManager(this);
    auto *probe = new StorageProbe(*session, session);
    changeState(State::Checking);
    if (session != network) return;
    const auto token = checkingForSync ? access.token : QByteArray{};
    probe->start(std::move(account), std::move(access), [this, session, token](StorageProbe::Result report) {
        if (session != network) return;
        if (!report) return complete(activeId, report.error());
        reports.insert(report->accountId, *report);
        if (!token.isEmpty()) {
            syncTokens.insert(report->accountId, token);
            QTimer::singleShot(std::chrono::minutes(5), this, [this, id = report->accountId, check = report->checkId] {
                if (reports.value(id).checkId == check) syncTokens.remove(id);
            });
        }
        complete(activeId);
    });
}

void StorageManager::cancel() {
    if (current == State::Authorizing || current == State::Checking)
        complete(activeId, tr("已取消。"));
}

} // namespace zml::storage
