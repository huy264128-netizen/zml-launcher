#include "GameRunner/OfflineLaunchController.hpp"
#include "../Download/InstanceTaskObserver_p.hpp"
#include "AppContext/AppContext.hpp"
#include "InstallVersion/ManagedInstall.hpp"
#include <QFileInfo>
#include <QLockFile>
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
        emit sendLog(tr("已有游戏启动任务正在进行。\n").toUtf8());
        return;
    }
    const auto account = profile.launchAccount();
    if (!account || !account->isVerified()) {
        emit failed(account ? tr("请登录微软账号并验证游戏所有权。") : account.error(), {});
        emit finished(-1);
        return;
    }
    auto lock = InstanceModLock::acquire(source.directory);
    if (!lock) {
        emit failed(lock.error(), source.directory.path());
        emit finished(-1);
        return;
    }
    startReserved(minecraft, source, *account, installer, std::move(*lock), {});
}

void OfflineLaunchController::startReserved(const DotMinecraft &minecraft, const Instance &source,
        const LaunchAccount &account, GameInstaller &installer,
        InstanceModLock::Ptr reservation, std::shared_ptr<QLockFile> files) {
    modLock = std::move(reservation);
    sharedFiles = std::move(files);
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
    if (!account.isVerified() || !modLock || !modLock->covers(source.directory)) {
        fail(tr("启动账号失效或实例目录已更改，请重新启动。"));
        return;
    }
    const auto backend = *mode;
    auto directory = std::make_shared<DotMinecraft>(minecraft);
    auto instance = std::make_shared<Instance>(source);
    instance->minecraftDirectory = directory->dotMinecraftDirectory;
    auto launch = [this, directory, instance, account, backend, fail] {
        if (!instance->directory.isAbsolute() || !modLock->covers(instance->directory) ||
            (verifyDirectories && !verifyDirectories()) || !QDir().mkpath(instance->directory.absolutePath())) {
            fail(tr("无法创建实例运行目录。"), instance->directory.path());
            return;
        }
        if (!instance->versionAsInstance) emit instanceResolved(*instance);
        startPrepared(*directory, *instance, account, backend);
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
    if (!source.versionAsInstance) {
        const QDir versions(directory->dotMinecraftDirectory.filePath("versions"));
        for (const auto &name : versions.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
            const QDir path(versions.filePath(name));
            if (!candidates.contains(path)) candidates.append(path);
        }
    }
    bool repairMmc = false;
    for (const auto &path : candidates) {
        const auto json = path.filePath(path.dirName() + ".json");
        if (!QFileInfo::exists(json)) continue;
        if (verifyDirectories) {
            const QFileInfo candidate(path.absolutePath());
            const auto parent = QFileInfo(candidate.canonicalFilePath()).absolutePath();
            const auto versions = QDir(directory->dotMinecraftDirectory.canonicalPath()).filePath("versions");
            if (candidate.isSymLink() || candidate.isJunction() || parent != versions) {
                if (path == source.versionDirectory) {
                    fail(tr("此实例的关联版本不在当前游戏目录的 versions 文件夹内，或使用了链接。请重新加载游戏目录。"),
                         path.path());
                    return;
                }
                continue;
            }
        }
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
            // 完整 MMC 补丁自带版本清单，但客户端和远程依赖可能尚未下载。
            if (!source.versionAsInstance && !required.mmcPatchHash.isEmpty()) {
                const auto plan = instance->usingVersion->installationPlan(instance->minecraftDirectory);
                if (!plan) { fail(plan.error().message, plan.error().path); return; }
                repairMmc = std::ranges::any_of(plan->files, [](const VersionInstallFile &file) {
                    return !file.url.isEmpty() && !QFileInfo::exists(file.path);
                });
                if (repairMmc) break;
            }
            launch();
            return;
        }
    }
    if (source.versionAsInstance) {
        fail(tr("版本绑定实例的文件缺失或已改变，请重新加载游戏目录。"), source.versionDirectory.path());
        return;
    }
    // GameInstaller 必须自行持有 install.lock，完成后再接回共享文件的读取租约。
    if (sharedFiles) sharedFiles->unlock();
    auto *operation = new QObject(this);
    resolution = operation;
    auto *job = new ManagedInstall(installer, *directory, required, operation);
    if (auto added = zml::downloads::forInstance(installer.downloads(), source.directory))
        connect(job, &ManagedInstall::taskAdded, job, std::move(added));
    auto abort = [this, operation, fail](const QString &message, const QString &path = {}) {
        if (resolution != operation) return;
        resolution.clear();
        operation->deleteLater();
        fail(message, path);
    };
    connect(&installer, &QObject::destroyed, operation, [abort] {
        abort(tr("安装任务已结束，游戏未能启动。请重新启动游戏。"));
    });
    connect(job, &ManagedInstall::failed, operation, abort);
    connect(job, &ManagedInstall::installing, operation, [this, operation, fail](const QString &message) {
        if (verifyDirectories && !verifyDirectories()) {
            // ManagedInstall 在该信号返回后复核接收者，必须同步取消，阻止提交到被替换的目录。
            resolution.clear();
            delete operation;
            fail(tr("查询版本期间实例目录已改变，请重新加载。"));
            return;
        }
        setPhase(Phase::Installing);
        if (resolution == operation) emit statusChanged(message);
    });
    connect(job, &ManagedInstall::succeeded, operation,
            [this, operation, required, instance, abort, launch](const Version &version) {
        if (resolution != operation) return;
        if (verifyDirectories && !verifyDirectories()) {
            abort(tr("安装期间实例目录已改变，请重新加载。"));
            return;
        }
        if (sharedFiles && !sharedFiles->tryLock(0)) {
            abort(tr("安装后有其他任务正在修改游戏文件，请稍后重试。"));
            return;
        }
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
    if (resolution == operation && !repairMmc)
        emit statusChanged(tr("正在查询缺失版本 %1…").arg(required.minecraftVersion));
    if (resolution != operation) job->deleteLater();
    else if (repairMmc) job->repairMmc(*instance->usingVersion);
    else job->start();
}
