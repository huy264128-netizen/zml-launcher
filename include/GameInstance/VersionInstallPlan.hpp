#pragma once

#include <QList>
#include <QStringList>
#include <QUrl>

// 仅描述本地目标和下载元数据，不执行网络请求。
struct VersionInstallFile {
    enum class Kind { Client, Library, Native, AssetIndex, Logging, Asset };
    Kind kind = Kind::Library;
    QString path;
    QUrl url;
    QString sha1;
    qint64 size = -1;
    bool onClasspath = false;
    bool extractNative = false;
    QStringList exclude;
};

struct VersionInstallPlan {
    QList<VersionInstallFile> files;
    QString assetIndexPath;
    QString assetIndexId;
};
