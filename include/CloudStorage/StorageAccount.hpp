#pragma once

#include <QString>
#include <QStringList>
#include <QUuid>
#include <expected>

template <typename T> class ArrayConfigManager;

namespace zml::storage {

// 持久化使用稳定的服务标识，显示名称不参与账号或密钥匹配。
namespace Provider {
inline const QString Local = QStringLiteral("local");
inline const QString WebDav = QStringLiteral("webdav");
inline const QString GoogleDrive = QStringLiteral("google-drive");
inline const QString OneDrive = QStringLiteral("onedrive");
inline const QString Dropbox = QStringLiteral("dropbox");
inline const QString S3 = QStringLiteral("s3");
}

struct StorageAccount {
    QUuid uuid;
    QString name;
    QString provider;
    bool isDefault = false;
    QString rootDirectory; // 本地绝对路径。WebDAV 目录及 S3 桶路径直接包含在 endpoint 中。
    QString endpoint;
    QString username;
    QString region;
    QString clientId;
    QStringList grantedScopes; // 刷新响应可能省略 scope，此时保留上次授予的范围。

    // 只保存在系统 Keychain。OAuth access token 不属于持久化账号。
    QString password;
    QString refreshToken;
    QString clientSecret;
    QString accessKeyId;
    QString secretAccessKey;

    [[nodiscard]] bool usesOAuth() const;
    [[nodiscard]] QString credentialScope() const;
    [[nodiscard]] std::expected<void, QString> validate(bool requireCredentials = true) const;
    static void configureConfig(ArrayConfigManager<StorageAccount> &manager);
};

} // namespace zml::storage
