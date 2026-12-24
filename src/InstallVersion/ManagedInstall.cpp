#include "InstallVersion/ManagedInstall.hpp"
#include "LegacyLoaders_p.hpp"
#include <QFileInfo>
#include <QRegularExpression>

namespace {
struct Choice {
    GameInstaller::ManifestType type;
    const char *name;
    QString VersionSpec::*field;
};
constexpr Choice choices[] = {
    {GameInstaller::Forge, "Forge", &VersionSpec::forgeVersion},
    {GameInstaller::NeoForge, "NeoForge", &VersionSpec::neoforgeVersion},
    {GameInstaller::Fabric, "Fabric", &VersionSpec::fabricVersion},
    {GameInstaller::Quilt, "Quilt", &VersionSpec::quiltVersion},
    {GameInstaller::CleanroomLoader, "CleanroomLoader", &VersionSpec::cleanroomLoaderVersion},
    {GameInstaller::LiteLoader, "LiteLoader", &VersionSpec::liteloaderVersion},
    {GameInstaller::Rift, "Rift", &VersionSpec::riftVersion},
    {GameInstaller::OptiFine, "OptiFine", &VersionSpec::optifineVersion},
};
}

ManagedInstall::ManagedInstall(GameInstaller &installer, const DotMinecraft &root,
                               VersionSpec required, QObject *receiver)
    : QObject(&installer), installer(installer), root(root), required(std::move(required)),
      target(root.appContext.get()), receiver(receiver) {
    this->required.managed = true;
    connect(&installer, &GameInstaller::ready, this, [this](int type) {
        if (type == GameInstaller::Vanilla && stage == Stage::Manifest) installVanilla();
    });
    connect(&installer, &GameInstaller::manifestFetchFailed, this,
            [this](const QString &type, const QString &error) {
        if (stage == Stage::Manifest && type == "vanilla") fail(error);
    });
    connect(&installer, &GameInstaller::installationFailed, this,
            [this](const QString &id, const QString &error) {
        if (id == name && stage != Stage::Manifest) fail(error);
    });
    connect(&installer, &GameInstaller::installationFinished, this, [this](const QString &id) {
        if (id == name && stage != Stage::Manifest) installed();
    });
}

bool ManagedInstall::done() {
    if (stage == Stage::Done) return false;
    stage = Stage::Done;
    disconnect(&installer, nullptr, this, nullptr);
    deleteLater();
    return receiver;
}

void ManagedInstall::fail(const QString &error, const QString &path) {
    if (done()) emit failed(error, path);
}

void ManagedInstall::start() {
    if (!receiver) { done(); return; }
    const auto &mc = required.minecraftVersion;
    if (mc.trimmed().isEmpty() || mc == "." || mc == ".." || mc.contains('/') ||
        mc.contains('\\') || mc.contains(':') || mc.contains(QChar::Null)) {
        fail(tr("无效的 Minecraft 版本标识。"));
        return;
    }
    name = "[Managed]" + mc;
    for (const auto &item : choices) {
        const auto &version = required.*item.field;
        if (version.isEmpty()) continue;
        if (loader != GameInstaller::Vanilla) {
            fail(tr("尚未实现多个加载器的组合安装，请只选择一种加载器。"));
            return;
        }
        static const QRegularExpression safe(QStringLiteral("^[A-Za-z0-9_][A-Za-z0-9._+-]*$"));
        if (!safe.match(version).hasMatch()) {
            fail(tr("无效的加载器版本标识。"));
            return;
        }
        loader = item.type;
        loaderName = QString::fromLatin1(item.name);
        loaderVersion = version;
        name += '-' + loaderName + '-' + version;
    }
    if (loader == GameInstaller::OptiFine && installer.optifineInstaller.isEmpty()) {
        fail(tr("安装 OptiFine 需要在实例管理中选择可信的本地安装包。"));
        return;
    }
    if ((loader == GameInstaller::CleanroomLoader && mc != "1.12.2") ||
        (loader == GameInstaller::Rift && mc != LegacyLoaders::riftMinecraft(loaderVersion))) {
        fail(tr("加载器与 Minecraft 版本不匹配。"));
        return;
    }
    if (installer.isInstalling()) { fail(tr("安装器正在执行其他任务，请稍后重试。")); return; }
    target.directory = QDir(root.dotMinecraftDirectory.filePath("versions/" + name));
    if (QFileInfo::exists(target.directory.filePath(name + ".json"))) {
        VersionSpec vanilla;
        vanilla.minecraftVersion = mc;
        vanilla.managed = true;
        if (!target.loadJson() || !target.canUseForIndependentInstance() ||
            (target.spec != required && target.spec != vanilla)) {
            fail(tr("目标托管版本已存在不兼容的数据，不能覆盖。"), target.directory.path());
            return;
        }
        if (target.spec == required) {
            if (done()) emit succeeded(target);
        } else {
            installLoader();
        }
        return;
    }
    if (installer.completedManifests.test(GameInstaller::Vanilla)) installVanilla();
    else installer.fetchVanillaManifest();
}

void ManagedInstall::installVanilla() {
    if (!receiver) { done(); return; }
    if (installer.isInstalling()) { fail(tr("安装器正在执行其他安装。")); return; }
    for (const auto *list : {&installer.release, &installer.snapshot, &installer.old_beta, &installer.old_alpha}) {
        for (const auto &entry : *list) {
            if (entry.id != required.minecraftVersion) continue;
            const auto source = entry;
            stage = Stage::Vanilla;
            emit installing(tr("正在安装原版 %1…").arg(source.id));
            if (!receiver) { done(); return; }
            installer.installVanilla(root, source, name, true);
            return;
        }
    }
    fail(tr("原版清单中没有版本 %1。").arg(required.minecraftVersion));
}

void ManagedInstall::installLoader() {
    if (installer.isInstalling()) { fail(tr("安装器正在执行其他安装。")); return; }
    stage = Stage::Loader;
    emit installing(tr("正在安装 %1 %2…").arg(loaderName, loaderVersion));
    if (!receiver) { done(); return; }
    installer.installLoader(root, target, loader, loaderVersion, true);
}

void ManagedInstall::installed() {
    if (!receiver) { done(); return; }
    if (const auto loaded = target.loadJson(); !loaded) {
        fail(loaded.error().message, loaded.error().path);
        return;
    }
    if (stage == Stage::Vanilla && loader != GameInstaller::Vanilla) {
        installLoader();
        return;
    }
    if (!target.canUseForIndependentInstance() || target.spec != required) {
        fail(tr("安装后的版本与实例要求不匹配。"), target.directory.path());
        return;
    }
    if (done()) emit succeeded(target);
}
