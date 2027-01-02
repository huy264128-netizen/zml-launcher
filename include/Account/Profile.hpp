#pragma once

#include "qcontainerfwd.h"
#include "GameInstance/LaunchPlan.hpp"
#include <expected>
#include "qdatetime.h"
#include "qhashfunctions.h"
#include <QStringList>
#include <QJsonValue>
#include <qkeysequence.h>
#include <quuid.h>
template <typename T> class ArrayConfigManager;
// offline 仅用于读取历史资料。
enum class ProfileType{
    online,
    offline,
    custom
};
// 账号的启动参数、启动快照和登录状态接口。
class Profile {
public:
  // 实现类需说明自己支持的启动参数格式。
  bool supportModernBoot = false;
  bool supportLegacyBoot = false;
  QString displayName;
  QString discription;
  ProfileType type = ProfileType::custom;
  virtual ~Profile() = default;
  // 返回启动游戏所需的账号参数；具体格式由实现类决定。
  [[nodiscard]] virtual QStringList getModernArguments() = 0;
  [[nodiscard]] virtual QStringList getLegacyArguments() = 0;
  // 在账号所属线程生成已校验的值快照；不隐式登录或刷新。
  [[nodiscard]] virtual std::expected<LaunchAccount, QString> launchAccount() const = 0;
  // 刷新或检查账号状态。
  virtual void updateStatus() = 0;
};
// 带有效期的令牌；提前 60 秒视为过期以便及时刷新。
struct AccessToken{
    QString value;
    QDateTime expiresAt;
    [[nodiscard]] bool isExpired() const;
};
// 微软正版账号资料；refreshToken 存在系统 Keychain，访问令牌驻留内存。
class MicrosoftOnlineProfile : public Profile {
    public:
    QString username;
    QUuid uuid;
    QString xuid;
    QJsonValue skins; // 登录返回的皮肤列表，仅驻留内存。
    QString refreshToken;
    AccessToken xboxLiveToken;
    AccessToken xstsToken;
private:
    friend class MinecraftAuthSession;
    AccessToken minecraftAccessToken;
    LaunchAccount verifiedAccount;
public:
    static void configureConfig(ArrayConfigManager<MicrosoftOnlineProfile> &manager);
    MicrosoftOnlineProfile();
    void invalidateSession();
    [[nodiscard]] std::expected<LaunchAccount, QString> launchAccount() const override final;
    QStringList getModernArguments() override final;
    QStringList getLegacyArguments() override final;
    void updateStatus() override final;
};
class OfflineProfile : public Profile {
public:
    QString username;
    QUuid uuid;
    static void configureConfig(ArrayConfigManager<OfflineProfile> &manager);
    OfflineProfile();
    [[nodiscard]] static bool isValidUsername(const QString &name);
    [[nodiscard]] static QUuid uuidForName(const QString &name);
    [[nodiscard]] std::expected<LaunchAccount, QString> launchAccount() const override final;
        QStringList getModernArguments() override final;
        QStringList getLegacyArguments() override final;
        void updateStatus() override final;
};
