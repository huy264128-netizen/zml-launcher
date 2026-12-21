#include "GameRunner/OfflineLaunchController.hpp"
#include "AppContext/AppContext.hpp"
#include "InstallVersion/GameInstaller.hpp"
#include <QFileInfo>
#include <algorithm>

namespace {
bool matches(VersionSpec actual, VersionSpec required) {
    // managed 是存储策略，不影响版本内容匹配。
    actual.managed = required.managed = false;
    return actual == required;
}
bool safeSegment(const QString &value) {
    return !value.isEmpty() && value != "." && value != ".." && !value.contains('/') &&
        !value.contains('\\') && !value.contains(':') && !value.contains(QChar::Null);
}
bool hasUnsupportedLoader(const VersionSpec &spec) {
    return !spec.optifineVersion.isEmpty() || !spec.liteloaderVersion.isEmpty() ||
        !spec.riftVersion.isEmpty() || !spec.cleanroomLoaderVersion.isEmpty();
}
int primaryLoaderCount(const VersionSpec &spec) {
    return (!spec.forgeVersion.isEmpty() ? 1 : 0) +
           (!spec.neoforgeVersion.isEmpty() ? 1 : 0) +
           (!spec.fabricVersion.isEmpty() ? 1 : 0);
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
    if (minecraft.launchMode != "process" && minecraft.launchMode != "jni") {
        fail(tr("未知启动模式：%1").arg(minecraft.launchMode));
        return;
    }
    const auto preparedAccount = profile.launchAccount();
    if (!preparedAccount || !preparedAccount->isVerified()) {
        fail(preparedAccount ? tr("请登录微软账号并验证游戏所有权。") : preparedAccount.error());
        return;
    }
    const auto account = *preparedAccount;
    const auto backend = minecraft.launchMode == "jni" ? Backend::Jni : Backend::Process;
    auto directory = std::make_shared<DotMinecraft>(minecraft);
    auto instance = std::make_shared<Instance>(source);
    instance->minecraftDirectory = directory->dotMinecraftDirectory;
    auto launch = [this, directory, instance, account, backend, fail] {
        if (!instance->directory.isAbsolute() || !QDir().mkpath(instance->directory.absolutePath())) {
            fail(tr("无法创建实例运行目录。"), instance->directory.path());
            return;
        }
        if (instance->selectedJvm.isEmpty() && instance->usingVersion) {
            auto &ctx = directory->appContext.get();
            const int requiredMajor = std::max(8, instance->usingVersion->requiredJavaMajorVersion());
            auto matched = ctx.findCompatibleJvm(requiredMajor);
            if (!matched && ctx.jvmList.isEmpty()) {
                ctx.scanJvm();
                matched = ctx.findCompatibleJvm(requiredMajor);
            }
            if (!matched) {
                fail(tr("未找到满足 Java %1 及以上的兼容运行时，请安装对应版本的 Java 或在启动设置中手动指定。")
                         .arg(requiredMajor));
                return;
            }
            instance->selectedJvm = matched->path.absolutePath();
        }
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
    if (hasUnsupportedLoader(required)) {
        fail(tr("所需加载器的自动安装尚未实现；目前支持原版、Forge、NeoForge 和 Fabric。"));
        return;
    }
    const int loaders = primaryLoaderCount(required);
    if (loaders > 1) {
        fail(tr("Forge、NeoForge 和 Fabric 不能同时自动安装。"));
        return;
    }
    const bool needsLoader = loaders == 1;
    const auto sourceName = required.minecraftVersion;
    if (!safeSegment(sourceName) ||
        (!required.forgeVersion.isEmpty() && !safeSegment(required.forgeVersion)) ||
        (!required.neoforgeVersion.isEmpty() && !safeSegment(required.neoforgeVersion)) ||
        (!required.fabricVersion.isEmpty() && !safeSegment(required.fabricVersion))) {
        fail(tr("无效的 Minecraft 或加载器版本标识。"));
        return;
    }
    auto name = QStringLiteral("[Managed]") + sourceName;
    if (!required.forgeVersion.isEmpty()) name += QStringLiteral("-Forge-") + required.forgeVersion;
    if (!required.neoforgeVersion.isEmpty()) name += QStringLiteral("-NeoForge-") + required.neoforgeVersion;
    if (!required.fabricVersion.isEmpty()) name += QStringLiteral("-Fabric-") + required.fabricVersion;
    const QDir target(versions.filePath(name));
    auto installVersion = std::make_shared<Version>(directory->appContext.get());
    installVersion->directory = target;
    bool resumeLoader = false;
    if (QFileInfo::exists(target.filePath(name + ".json"))) {
        auto vanillaSpec = required;
        vanillaSpec.forgeVersion.clear();
        vanillaSpec.neoforgeVersion.clear();
        vanillaSpec.fabricVersion.clear();
        const auto loaded = installVersion->loadJson();
        if (needsLoader && loaded && installVersion->canUseForIndependentInstance() &&
            matches(installVersion->spec, vanillaSpec)) {
            resumeLoader = true;
        } else {
            fail(tr("目标版本目录已存在不匹配或无法解析的版本，不能覆盖。"), target.path());
            return;
        }
    }
    if (installer.isInstalling()) {
        fail(tr("安装器正在执行其他安装，请完成后重试。"));
        return;
    }
    auto *operation = new QObject(this);
    resolution = operation;
    auto loaderStarted = std::make_shared<bool>(false);
    auto abort = [this, operation, fail, installVersion, directory](const QString &message) {
        if (resolution != operation) return;
        resolution.clear();
        operation->deleteLater(); // resolution 已清空，后续回调不会再触发启动。
        fail(message);
    };
    connect(&installer, &QObject::destroyed, operation, [abort] {
        abort(tr("安装器已销毁，取消启动。"));
    });
    connect(&installer, &GameInstaller::manifestFetchFailed, operation,
        [abort](const QString &type, const QString &error) {
            if (type == "vanilla") abort(error);
        });
    connect(&installer, &GameInstaller::installationFailed, operation,
        [abort, name](const QString &id, const QString &error) {
            if (id == name) abort(error);
        });
    auto startLoader = [this, operation, directory, installVersion, required, &installer, loaderStarted, abort] {
        if (resolution != operation) return;
        if (installer.isInstalling()) { abort(tr("安装器正在执行其他安装。")); return; }
        *loaderStarted = true;
        setPhase(Phase::Installing);
        if ((!required.forgeVersion.isEmpty() || !required.neoforgeVersion.isEmpty()) &&
            installer.javaHome.isEmpty()) {
            auto &ctx = directory->appContext.get();
            const int minJava = std::max(8, installVersion->requiredJavaMajorVersion());
            auto matched = ctx.findCompatibleJvm(minJava);
            if (!matched && ctx.jvmList.isEmpty()) {
                ctx.scanJvm();
                matched = ctx.findCompatibleJvm(minJava);
            }
            if (matched)
                installer.javaHome = matched->path.absolutePath();
        }
        if (!required.forgeVersion.isEmpty()) {
            emit statusChanged(tr("正在安装缺失加载器 Forge %1…").arg(required.forgeVersion));
            installer.installForge(*directory, *installVersion, required.forgeVersion, true);
        } else if (!required.neoforgeVersion.isEmpty()) {
            emit statusChanged(tr("正在安装缺失加载器 NeoForge %1…").arg(required.neoforgeVersion));
            installer.installNeoForge(*directory, *installVersion, required.neoforgeVersion, true);
        } else if (!required.fabricVersion.isEmpty()) {
            emit statusChanged(tr("正在安装缺失加载器 Fabric %1…").arg(required.fabricVersion));
            installer.installFabric(*directory, *installVersion, required.fabricVersion, true);
        }
    };
    connect(&installer, &GameInstaller::installationFinished, operation,
        [this, operation, instance, installVersion, target, required, name, needsLoader, loaderStarted, startLoader, abort, launch](const QString &id) {
            if (id != name || resolution != operation) return;
            if (needsLoader && !*loaderStarted) {
                const auto reloaded = installVersion->loadJson();
                if (!reloaded) { abort(reloaded.error().message); return; }
                startLoader();
                return;
            }
            const auto loaded = instance->associateVersion(target);
            if (!loaded) { abort(loaded.error().message); return; }
            if (!instance->usingVersion->canUseForIndependentInstance() || !matches(instance->usingVersion->spec, required)) {
                abort(tr("安装后的版本与实例要求不匹配。"));
                return;
            }
            instance->requiredVersion = required;
            resolution.clear();
            operation->deleteLater();
            setPhase(Phase::Idle);
            launch();
        });
    if (resumeLoader) {
        startLoader();
        return;
    }
    auto install = [this, operation, directory, target, required, &installer, abort] {
        if (resolution != operation || currentPhase == Phase::Installing) return;
        if (installer.isInstalling()) { abort(tr("安装器正在执行其他安装。")); return; }
        for (const auto *list : {&installer.release, &installer.snapshot, &installer.old_beta, &installer.old_alpha}) {
            for (const auto &entry : *list) {
                if (entry.id != required.minecraftVersion) continue;
                const auto selected = entry;
                setPhase(Phase::Installing);
                emit statusChanged(tr("正在安装缺失版本 %1…").arg(selected.id));
                installer.installVanilla(*directory, selected, target.dirName(), true);
                return;
            }
        }
        abort(tr("原版清单中没有版本 %1。").arg(required.minecraftVersion));
    };
    connect(&installer, &GameInstaller::ready, operation, [install](int type) {
        if (type == GameInstaller::Vanilla) install();
    });
    setPhase(Phase::Resolving);
    emit statusChanged(tr("正在查询缺失版本 %1…").arg(name));
    if (installer.completedManifests.test(GameInstaller::Vanilla)) install();
    else installer.fetchVanillaManifest();
}
