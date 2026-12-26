#include "CloudStorage/StorageAccount.hpp"
#include "AppContext/ConfigManager.hpp"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QRegularExpression>
#include <QUrl>

namespace zml::storage {

bool StorageAccount::usesOAuth() const {
    return provider == Provider::GoogleDrive || provider == Provider::OneDrive || provider == Provider::Dropbox;
}

QString StorageAccount::credentialScope() const {
    // 更改服务器或身份后不能将旧凭据发往新地址。显示名、默认选择无需重新授权。
    const auto data = QJsonDocument(QJsonArray{provider, endpoint, username, region, clientId})
                          .toJson(QJsonDocument::Compact);
    return QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex());
}

std::expected<void, QString> StorageAccount::validate(bool requireCredentials) const {
    if (uuid.isNull() || name.trimmed().isEmpty() || name.contains('\n') || name.contains('\r'))
        return std::unexpected(QCoreApplication::translate("CloudStorage", "请填写有效的存储账号名称。若仍无法保存，请重新添加账号。"));
    const bool local = provider == Provider::Local;
    const bool dav = provider == Provider::WebDav;
    const bool s3 = provider == Provider::S3;
    if (!local && !dav && !s3 && !usesOAuth())
        return std::unexpected(QCoreApplication::translate("CloudStorage", "未知的存储服务。"));
    if ((!local && !rootDirectory.isEmpty()) || (!dav && !s3 && !endpoint.isEmpty()) ||
        (!dav && (!username.isEmpty() || !password.isEmpty())) ||
        (!s3 && (!region.isEmpty() || !accessKeyId.isEmpty() || !secretAccessKey.isEmpty())) ||
        (!usesOAuth() && (!clientId.isEmpty() || !refreshToken.isEmpty() || !grantedScopes.isEmpty())) ||
        (provider != Provider::GoogleDrive && !clientSecret.isEmpty()))
        return std::unexpected(QCoreApplication::translate("CloudStorage", "账号包含与当前服务不匹配的字段。"));
    if (local && (!QDir::isAbsolutePath(rootDirectory) || rootDirectory.startsWith(':')))
        return std::unexpected(QCoreApplication::translate("CloudStorage", "请指定本地文件夹的绝对路径。"));
    if (dav || s3) {
        const QUrl url(endpoint, QUrl::StrictMode);
        if (!url.isValid() || url.scheme() != "https" || url.host().isEmpty() ||
            url.authority().contains('@') || url.hasQuery() || url.hasFragment() ||
            url.adjusted(QUrl::NormalizePathSegments).path() != url.path())
            return std::unexpected(QCoreApplication::translate("CloudStorage", "请输入 HTTPS 地址，去掉其中的账号、密码、问号后的参数和 # 后的内容。"));
    }
    if (dav && (username.contains(':') || username.trimmed().isEmpty() ||
                (requireCredentials && password.isEmpty())))
        return std::unexpected(QCoreApplication::translate("CloudStorage", "请填写 WebDAV 用户名和密码，用户名不能包含冒号。"));
    if (s3) {
        static const QRegularExpression regionPattern(QStringLiteral("\\A[a-z0-9-]+\\z"));
        static const QRegularExpression keyPattern(QStringLiteral("\\A[A-Za-z0-9_-]+\\z"));
        if (!regionPattern.match(region).hasMatch() ||
            (requireCredentials && (!keyPattern.match(accessKeyId).hasMatch() || secretAccessKey.isEmpty())))
            return std::unexpected(QCoreApplication::translate("CloudStorage", "请检查 S3 区域、Access Key ID 和 Secret Access Key。"));
    }
    if (usesOAuth() && (clientId.trimmed().isEmpty() || clientId.contains(QRegularExpression("\\s")) ||
        (requireCredentials && (refreshToken.isEmpty() ||
         (provider == Provider::GoogleDrive && clientSecret.isEmpty())))))
        return std::unexpected(QCoreApplication::translate("CloudStorage", "请填写桌面应用凭据并完成存储账号授权。"));
    return {};
}

void StorageAccount::configureConfig(ArrayConfigManager<StorageAccount> &manager) {
    manager.setKeychainNamespace("ZMinecraftLauncher", "storageAccounts");
    manager.bindKeychainIdentity("uuid", &StorageAccount::uuid);
    manager.bind("name", &StorageAccount::name);
    manager.bind("provider", &StorageAccount::provider);
    manager.bind("isDefault", &StorageAccount::isDefault);
    manager.bind("rootDirectory", &StorageAccount::rootDirectory);
    manager.bind("endpoint", &StorageAccount::endpoint);
    manager.bind("username", &StorageAccount::username);
    manager.bind("region", &StorageAccount::region);
    manager.bind("clientId", &StorageAccount::clientId);
    manager.bind("grantedScopes", &StorageAccount::grantedScopes);

    manager.bindKeychain("password", &StorageAccount::password, [](const StorageAccount &a) {
        return a.provider == Provider::WebDav ? a.credentialScope() : QString{};
    });
    manager.bindKeychain("refreshToken", &StorageAccount::refreshToken, [](const StorageAccount &a) {
        return a.usesOAuth() ? a.credentialScope() : QString{};
    });
    manager.bindKeychain("clientSecret", &StorageAccount::clientSecret, [](const StorageAccount &a) {
        return a.provider == Provider::GoogleDrive ? a.credentialScope() : QString{};
    });
    const auto s3 = [](const StorageAccount &a) {
        return a.provider == Provider::S3 ? a.credentialScope() : QString{};
    };
    manager.bindKeychain("accessKeyId", &StorageAccount::accessKeyId, s3);
    manager.bindKeychain("secretAccessKey", &StorageAccount::secretAccessKey, s3);
}

} // namespace zml::storage
