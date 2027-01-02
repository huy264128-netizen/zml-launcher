#pragma once

#include "GameInstance/version.hpp"
#include <QJsonArray>
#include <QSet>

// 保留规则和下载描述，准备时再按目标平台求值。
struct VersionData {
    QString id;
    QString baseId;
    QByteArray metadataDigest;
    QJsonObject mmcMetadata;
    QByteArray mmcParentDigest;
    QJsonArray denyDocument;
    QString type = QStringLiteral("release");
    QString mainClass;
    QString clientJar;
    QJsonObject clientDownload;
    QJsonObject downloads;
    QList<QJsonObject> libraries;
    JvmDenyList denyList;
    QList<QJsonArray> jvmArgumentLayers;
    QStringList jvmArgsOverride;
    QJsonArray gameArguments;
    bool hasGameArguments = false;
    QString legacyArguments;
    QString assets;
    QJsonObject assetIndex;
    QJsonObject logging;
    JavaRequirement java;
};

namespace VersionDetail {
bool verifySharedMmc(const QDir &directory, const QString &hash);
QString mmcHash(QJsonObject runtime, QJsonObject config, const QJsonArray &deny, const QByteArray &parent);
std::expected<VersionData, VersionError> readMetadata(const QDir &directory);
std::expected<QString, VersionError> mavenPath(const QString &coordinate, const QString &classifier = {});
bool safeRelativePath(const QString &path);
std::expected<QStringList, VersionError> splitLegacy(const QString &text, const QString &path);
}
