#pragma once

#include "GameInstance/dotMinecraft.hpp"
#include "InstallVersion/GameInstaller.hpp"

// 创建实例和启动补装共享相同的命名、冲突检查、安装顺序和结果校验。
// 安装器持有此对象，取消接收结果时已提交的安装仍持有有效的 Version。
class ManagedInstall final : public QObject {
    Q_OBJECT
public:
    ManagedInstall(GameInstaller &installer, const DotMinecraft &root, VersionSpec required,
                   QObject *receiver);
    // 为尚未落盘的新实例预留名称。
    void start(const QString &instanceName = {});
    // 仅补齐已匹配的托管 MMC 运行时，保留导入的补丁清单。
    void repairMmc(const Version &version);

signals:
    void installing(const QString &description);
    void taskAdded(DownloadTaskPtr task);
    void succeeded(const Version &version);
    void failed(const QString &message, const QString &path = {});

private:
    void installVanilla();
    void installLoader();
    void installed();
    void fail(const QString &error, const QString &path = {});
    bool done();
    GameInstaller &installer;
    DotMinecraft root;
    VersionSpec required;
    Version target;
    QPointer<QObject> receiver;
    GameInstaller::ManifestType loader = GameInstaller::Vanilla;
    QString loaderVersion;
    QString loaderName;
    QString reservedName;
    QString name;
    enum class Stage { Manifest, Vanilla, Loader, Repair, Done } stage = Stage::Manifest;
};
