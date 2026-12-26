#pragma once
#include "GameInstance/version.hpp"
#include "ModSource/ModInfo.hpp"
#include <QTemporaryDir>

// 在游戏根目录内暂存，确保可通过目录重命名发布。
struct Modpack {
    explicit Modpack(const QDir &root)
        : workspace(root.filePath(".zml-import-XXXXXX")), game(workspace.filePath("game")) {}
    QTemporaryDir workspace;
    QDir game;
    QString name;
    VersionSpec spec;
    QList<VersionInstallFile> files;
    // 只记录有效客户端文件的相对路径、大小和摘要，不保存下载地址或本机路径。
    QJsonObject updateManifest;
    // 仅在本次可信来源导入中传递依赖证据，随临时工作区释放，不从包内 JSON 采信。
    QList<ModInfo> verifiedMods;
    static std::expected<std::shared_ptr<Modpack>, QString> unpack(const QString &path, const QDir &root);
};
