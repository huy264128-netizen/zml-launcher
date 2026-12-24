#pragma once
#include "GameInstance/version.hpp"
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
    static std::expected<std::shared_ptr<Modpack>, QString> unpack(const QString &path, const QDir &root);
};
