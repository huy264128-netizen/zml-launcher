#include "GameRunner/OfflineLaunchController.hpp"
#include "AppContext/AppContext.hpp"
#include "InstallVersion/ManagedInstall.hpp"
#include <QFileInfo>
#include <algorithm>

namespace {
bool matches(VersionSpec actual, VersionSpec required) {
    // managed 是存储策略，不影响版本内容匹配。
    actual.managed = required.managed = false;
    return actual == required;
}
}

void OfflineLaunchController::startInstance(const DotMinecraft &minecraft, const Instance &source,
                                           const Profile &profile, GameInstaller &installer) {
    if (isBusy()) {
        emit sendLog(QByteArrayLiteral("A game launch is already active.\n"));
        return;
    }
    auto fail = [this](const QString &message, const QString &path = {}) {
        setPhase(Phase::Idle);
        emit statusChanged(tr("启动失败。"));
        emit failed(message, path);
        emit finished(-1);
    };
    const auto mode = LaunchModes::parse(minecraft.launchMode);
    if (!mode) {
        fail(tr("未知启动模式：%1").arg(minecraft.launchMode));
        return;
    }
    const auto preparedAccount = profile.launchAccount();
    if (!preparedAccount || !preparedAccount->isVerified()) {
        fail(preparedAccount ? tr("请登录微软账号并验证游戏所有权。") : preparedAccount.error());
        return;
    }
    auto lock = InstanceModLock::acquire(source.directory);
    if (!lock) {
        fail(lock.error(), source.directory.path());
        return;
    }
    modLock = std::move(*lock);
    const auto account = *preparedAccount;
    const auto backend = *mode;
    auto directory = std::make_shared<DotMinecraft>(minecraft);
    auto instance = std::make_shared<Instance>(source);
    instance->minecraftDirectory = directory->dotMinecraftDirectory;
    auto launch = [this, directory, instance, account, backend, useGraalVM = context.settings.useGraalVM, fail] {
        if (!instance->directory.isAbsolute() || !QDir().mkpath(instance->directory.absolutePath())) {
            fail(tr("无法创建实例运行目录。"), instance->directory.path());
            return;
        }
        if (!instance->versionAsInstance) emit instanceResolved(*instance);
        startPrepared(*directory, *instance, account, backend, useGraalVM);
    };
    const auto required = source.requiredVersion;
    if (required.minecraftVersion.isEmpty()) {
        fail(tr("实例未指定所需的 Minecraft 版本。"));
        return;
    }
    // 优先重新读取原关联，避免扫描刷新后缓存过期，或误选同版本的自定义配置。
    QList<QDir> candidates;
    if (!source.versionDirectory.path().isEmpty() && source.versionDirectory.path() != ".")
        candidates.append(source.versionDirectory);
    const QDir versions(directory->dotMinecraftDirectory.filePath("versions"));
    for (const auto &name : versions.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
        const QDir path(versions.filePath(name));
        if (!candidates.contains(path)) candidates.append(path);
    }
    for (const auto &path : candidates) {
        if (!source.versionAsInstance && !path.dirName().startsWith("[Managed]")) continue;
        const auto json = path.filePath(path.dirName() + ".json");
        if (!QFileInfo::exists(json)) continue;
        const auto associated = instance->associateVersion(path);
        if (!associated) {
            if (associated.error().code == VersionErrorCode::UnmanagedVersion) continue;
            if (path == source.versionDirectory) {
                fail(associated.error().message, associated.error().path);
                return;
            }
            continue;
        }
        if (matches(instance->usingVersion->spec, required)) {
            instance->requiredVersion = required;
            launch();
            return;
        }
    }
    auto *operation = new QObject(this);
    resolution = operation;
    auto *job = new ManagedInstall(installer, *directory, required, operation);
    auto abort = [this, operation, fail](const QString &message, const QString &path = {}) {
        if (resolution != operation) return;
        resolution.clear();
        operation->deleteLater();
        fail(message, path);
    };
    connect(&installer, &QObject::destroyed, operation, [abort] {
        abort(tr("安装器已销毁，取消启动。"));
    });
    connect(job, &ManagedInstall::failed, operation, abort);
    connect(job, &ManagedInstall::installing, operation, [this, operation](const QString &message) {
        setPhase(Phase::Installing);
        if (resolution == operation) emit statusChanged(message);
    });
    connect(job, &ManagedInstall::succeeded, operation,
            [this, operation, required, instance, abort, launch](const Version &version) {
        if (resolution != operation) return;
        const auto loaded = instance->associateVersion(version.directory);
        if (!loaded) { abort(loaded.error().message, loaded.error().path); return; }
        if (!instance->usingVersion->canUseForIndependentInstance() || !matches(instance->usingVersion->spec, required)) {
            abort(tr("安装后的版本与实例要求不匹配。"));
            return;
        }
        instance->requiredVersion = required;
        resolution.clear();
        operation->deleteLater();
        launch();
    });
    setPhase(Phase::Resolving);
    if (resolution == operation)
        emit statusChanged(tr("正在查询缺失版本 %1…").arg(required.minecraftVersion));
    job->start();
}
