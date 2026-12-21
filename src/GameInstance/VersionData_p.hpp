#pragma once

#include "GameInstance/version.hpp"
#include <QJsonArray>

// 保留规则和下载描述，准备时再按目标平台求值。
struct VersionData {
    QString id;
    QString baseId;
    QString type = QStringLiteral("release");
    QString mainClass;
    QString clientJar;
    QJsonObject clientDownload;
    QJsonObject downloads;
    QList<QJsonObject> libraries;
    QList<QJsonArray> jvmArgumentLayers;
    QJsonArray gameArguments;
    bool hasGameArguments = false;
    QString legacyArguments;
    QString assets;
    QJsonObject assetIndex;
    QJsonObject logging;
    int javaMajorVersion = 0;
};

namespace VersionDetail {
bool safeRelativePath(const QString &path);
std::expected<QStringList, VersionError> splitLegacy(const QString &text, const QString &path);
}
