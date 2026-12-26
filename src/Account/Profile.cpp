#include "Account/Profile.hpp"
#include "AppContext/ConfigManager.hpp"
#include "GameInstance/LaunchPlan.hpp"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QRegularExpression>

#include <QDebug>

bool AccessToken::isExpired() const {
  if (value.isEmpty() || !expiresAt.isValid())
    return true;
  return QDateTime::currentDateTimeUtc().addSecs(60) >= expiresAt.toUTC();
}

MicrosoftOnlineProfile::MicrosoftOnlineProfile() {
  type = ProfileType::online;
  supportModernBoot = true;
}

void MicrosoftOnlineProfile::configureConfig(
    ArrayConfigManager<MicrosoftOnlineProfile> &manager) {
  manager.bindKeychainIdentity("uuid", &MicrosoftOnlineProfile::uuid);
  manager.bind("username", &MicrosoftOnlineProfile::username);
  manager.bind("xuid", &MicrosoftOnlineProfile::xuid);
  manager.bind("displayName", &MicrosoftOnlineProfile::displayName);
  manager.bind("description", &MicrosoftOnlineProfile::discription);
  // 保留历史钥匙串服务名，避免遗失已保存的刷新令牌。
  manager.setKeychainNamespace("ZMinecraftLauncher", "onlineProfiles");
  manager.bindKeychain("refreshToken", &MicrosoftOnlineProfile::refreshToken);
}

QStringList MicrosoftOnlineProfile::getModernArguments() {
  const auto account = launchAccount();
  if (!account) {
    qWarning() << "Microsoft account is not ready for launch:" << account.error();
    return {};
  }
  QStringList args{QStringLiteral("--username"), account->username,
                   QStringLiteral("--uuid"), account->uuid.toString(QUuid::Id128),
                   QStringLiteral("--accessToken"), account->accessToken,
                   QStringLiteral("--userType"), account->userType};
  if (!account->xuid.isEmpty())
    args << QStringLiteral("--xuid") << account->xuid;
  if (!account->clientId.isEmpty())
    args << QStringLiteral("--clientId") << account->clientId;
  return args;
}

QStringList MicrosoftOnlineProfile::getLegacyArguments() {
  qWarning() << "Microsoft legacy launch arguments are not supported";
  return {};
}

void MicrosoftOnlineProfile::invalidateSession() {
  xboxLiveToken = {};
  xstsToken = {};
  minecraftAccessToken = {};
  verifiedAccount = {};
}

void MicrosoftOnlineProfile::updateStatus() {
  if (xboxLiveToken.isExpired())
    xboxLiveToken = {};
  if (xstsToken.isExpired())
    xstsToken = {};
  if (minecraftAccessToken.isExpired()) {
    minecraftAccessToken = {};
    verifiedAccount = {};
  }
}

OfflineProfile::OfflineProfile() {
  type = ProfileType::offline;
}

bool OfflineProfile::isValidUsername(const QString &name) {
  static const QRegularExpression pattern(QStringLiteral("\\A[A-Za-z0-9_]{1,16}\\z"));
  return pattern.match(name).hasMatch();
}

QUuid OfflineProfile::uuidForName(const QString &name) {
  if (!isValidUsername(name))
    return {};
  // 与 Java UUID.nameUUIDFromBytes 的 MD5/type-3 位布局一致，不附加命名空间。
  auto bytes = QCryptographicHash::hash("OfflinePlayer:" + name.toUtf8(), QCryptographicHash::Md5);
  bytes[6] = char((static_cast<unsigned char>(bytes[6]) & 0x0f) | 0x30);
  bytes[8] = char((static_cast<unsigned char>(bytes[8]) & 0x3f) | 0x80);
  return QUuid::fromRfc4122(bytes);
}

std::expected<LaunchAccount, QString> MicrosoftOnlineProfile::launchAccount() const {
  if (username.isEmpty() || uuid.isNull())
    return std::unexpected(QCoreApplication::translate("Account", "微软账号尚未完成登录，缺少玩家资料。"));
  if (minecraftAccessToken.isExpired())
    return std::unexpected(QCoreApplication::translate("Account", "微软账号访问令牌已过期或未刷新，请先刷新或重新登录。"));
  if (!verifiedAccount.isVerified() || verifiedAccount.uuid != uuid ||
      verifiedAccount.username != username || verifiedAccount.xuid != xuid ||
      verifiedAccount.accessToken != minecraftAccessToken.value)
    return std::unexpected(QCoreApplication::translate("Account", "请重新登录并验证 Java 版游戏所有权。"));
  return verifiedAccount;
}

std::expected<LaunchAccount, QString> OfflineProfile::launchAccount() const {
  return std::unexpected(QCoreApplication::translate("Account", "离线资料不能用于启动，请登录微软账号并验证游戏所有权。"));
}

void OfflineProfile::configureConfig(ArrayConfigManager<OfflineProfile> &manager) {
  manager.bind("uuid", &OfflineProfile::uuid);
  manager.bind("username", &OfflineProfile::username);
  manager.bind("displayName", &OfflineProfile::displayName);
  manager.bind("description", &OfflineProfile::discription);
}

QStringList OfflineProfile::getModernArguments() {
  return {};
}

QStringList OfflineProfile::getLegacyArguments() {
  qWarning() << "Offline account launch arguments are not implemented";
  return {};
}

void OfflineProfile::updateStatus() {}
