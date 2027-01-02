#include "InstallVersion/ManagedInstall.hpp"
#include "LegacyLoaders_p.hpp"
#include <QSet>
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

QString availableName(const DotMinecraft &root, const QString &base, const QString &reservedName) {
    const auto key = [](const QString &value) {
        return value.normalized(QString::NormalizationForm_C).toCaseFolded();
    };
    QSet<QString> occupied{key(reservedName)};
    for (const auto &node : root.instanceNodes) {
        occupied.insert(key(node.parent));
        occupied.insert(key(node.child));
    }
    for (const auto *folder : {"versions", "instances"}) {
        const QDir dir(root.dotMinecraftDirectory.filePath(folder));
        const auto entries = dir.entryList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot,
                                           QDir::NoSort);
        for (const auto &entry : entries) occupied.insert(key(entry));
    }
    auto name = base;
    for (qsizetype suffix = 2; occupied.contains(key(name)); ++suffix)
        name = base + '-' + QString::number(suffix);
    return name;
}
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
    connect(&installer, &GameInstaller::installationTaskAdded, this,
            [this](const QString &id, DownloadTaskPtr task) {
        if (this->receiver && id == name && (stage == Stage::Vanilla || stage == Stage::Loader || stage == Stage::Repair))
            emit taskAdded(std::move(task));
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

void ManagedInstall::start(const QString &instanceName) {
    if (!receiver) { done(); return; }
    if (!required.mmcPatchHash.isEmpty()) {
        fail(tr("缺少匹配的 MMC 自定义版本，请重新导入原始整合包。"));
        return;
    }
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
            fail(tr("每个实例只能安装一种加载器，请重新选择。"));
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
        fail(tr("安装 OptiFine 需要在首页「基本设置」中选择可信的本地安装包。"));
        return;
    }
    if ((loader == GameInstaller::CleanroomLoader && mc != "1.12.2") ||
        (loader == GameInstaller::Rift && mc != LegacyLoaders::riftMinecraft(loaderVersion))) {
        fail(tr("加载器与 Minecraft 版本不匹配。"));
        return;
    }
    if (installer.isInstalling()) { fail(tr("安装器正在执行其他任务，请稍后重试。")); return; }
    reservedName = instanceName;
    if (installer.completedManifests.test(GameInstaller::Vanilla)) installVanilla();
    else installer.fetchVanillaManifest();
}

void ManagedInstall::repairMmc(const Version &version) {
    if (!receiver) { done(); return; }
    if (installer.isInstalling()) { fail(tr("安装器正在执行其他安装。")); return; }
    if (required.mmcPatchHash.isEmpty() || !version.canUseForIndependentInstance() || version.spec != required) {
        fail(tr("缺少匹配的 MMC 自定义版本，请重新导入原始整合包。"));
        return;
    }
    target = version;
    name = target.directory.dirName();
    stage = Stage::Repair;
    emit installing(tr("正在补齐 Prism / MultiMC 游戏文件…"));
    if (!receiver) { done(); return; }
    installer.installJson(root, target, true);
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
            // 调用方已查找匹配的托管版本。清单返回后再选名，避免改写任何已有目录。
            name = availableName(root, name, reservedName);
            target.directory = QDir(root.dotMinecraftDirectory.filePath("versions/" + name));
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
