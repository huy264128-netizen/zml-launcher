#pragma once

#include "CloudStorage/StorageAccount.hpp"
#include "CloudStorage/StorageCapabilities.hpp"
#include <QHash>
#include <QObject>
#include <functional>
#include <memory>

class QDir;
class QNetworkAccessManager;

namespace zml::storage {
struct AccessGrant;

// 在所属 Qt 线程操作。一次只运行一个配置/授权/检测操作，结果通过 finished 交付。
// busy 时拒绝新操作，返回 false。其他调用可能同步完成，例如纯本地账号保存。
class StorageManager final : public QObject {
    Q_OBJECT
public:
    enum class State { Loading, Ready, LoadError, Saving, Authorizing, Checking };
    explicit StorageManager(const QDir &directory, QObject *parent = nullptr);
    ~StorageManager() override;

    [[nodiscard]] State state() const { return current; }
    [[nodiscard]] QString loadError() const { return readError; }
    [[nodiscard]] bool busy() const { return current != State::Ready && current != State::LoadError; }
    [[nodiscard]] QList<StorageAccount> accounts() const; // 不向调用者返回 Keychain 字段
    [[nodiscard]] QUuid defaultAccountId() const;
    [[nodiscard]] std::optional<StorageCapabilities> capabilities(const QUuid &id) const;
    // 仅用于服务明确拒绝某项能力。超时、限流和单个文件的权限错误不应触发降级。
    bool markUnsupported(const StorageCapabilities &snapshot, Capability feature);

    bool reload();
    // 新账号 uuid 留空。编辑时，空凭据仅在服务及身份未改变时沿用。
    bool save(StorageAccount account, bool authorize = false);
    bool remove(const QUuid &id);
    // 仅同步预览需要在检测有效期内暂存本次 OAuth 访问令牌。
    bool check(const QUuid &id, bool forSync = false);
    void cancel(); // 只取消授权或检测，已开始提交的配置不能中断。

signals:
    void stateChanged();
    void capabilitiesChanged(QUuid id);
    void finished(QUuid id, QString error);

private:
    friend class InstanceSync;
    bool checkingForSync = false;
    QHash<QUuid, QByteArray> syncTokens;
    void changeState(State state);
    void complete(const QUuid &id, QString error = {});
    void commit(const QUuid &id, QList<StorageAccount> next, std::function<void()> afterSave = {});
    void authenticate(StorageAccount account, bool interactive);
    void probe(StorageAccount account, AccessGrant access);
    void read(const QUuid &id, const QString &writeError = {});
    void stopNetwork();

    State current = State::Ready;
    QString readError;
    QUuid activeId;
    QList<StorageAccount> stored;
    QList<StorageAccount> staging;
    std::unique_ptr<ArrayConfigManager<StorageAccount>> config;
    QHash<QUuid, StorageCapabilities> reports;
    QNetworkAccessManager *network = nullptr;
};

} // namespace zml::storage
