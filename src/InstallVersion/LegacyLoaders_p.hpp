#pragma once

#include "ForgeInstaller_p.hpp"

namespace LegacyLoaders {
using ForgeInstall::Package;
using ForgeInstall::Result;
inline const auto liteManifest = QStringLiteral("https://bmclapi2.bangbang93.com/maven/com/mumfrey/liteloader/versions.json");

// 上游 v1.0.4-106 的 profile.json 继承 1.13.2，其余原项目构建面向 1.13。
// 安装时仍逐包检查实际的 inheritsFrom。
inline QString riftMinecraft(const QString &id) {
    return id == "1.0.4-106" ? QStringLiteral("1.13.2") : QStringLiteral("1.13");
}

Result<QPair<QJsonObject, QUrl>> findLiteBuild(const QJsonObject &manifest, const QString &minecraft, const QString &id);
Result<Package> litePackage(const QString &path, const QString &id, const QUrl &url, const QJsonObject &build);
Result<Package> riftPackage(const QString &path, const QString &minecraft, const QString &id, const QUrl &url);
Result<Package> optifinePackage(const QString &installer, const QString &workspace, const QString &minecraft,
                                const QString &id, const QString &java, const QString &client,
                                const ForgeInstall::Cancel &cancelled);
}
