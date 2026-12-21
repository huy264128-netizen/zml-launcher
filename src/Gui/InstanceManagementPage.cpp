#include "Gui/InstanceManagementPage.hpp"
#include "AppContext/AppContext.hpp"
#include "InstallVersion/GameInstaller.hpp"
#include "Gui/InstanceTreeWidget.hpp"
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QFileInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QSet>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QVBoxLayout>
#include <algorithm>

namespace {
using Table = QHash<QString, QStringList>;
constexpr std::array<QString VersionSpec::*, 7> fields{
    &VersionSpec::forgeVersion, &VersionSpec::neoforgeVersion, &VersionSpec::fabricVersion,
    &VersionSpec::optifineVersion, &VersionSpec::liteloaderVersion, &VersionSpec::riftVersion,
    &VersionSpec::cleanroomLoaderVersion};
constexpr std::array<Table GameInstaller::*, 7> tables{
    &GameInstaller::forge, &GameInstaller::neoforge, &GameInstaller::fabric, &GameInstaller::optifine,
    &GameInstaller::liteloader, &GameInstaller::rift, &GameInstaller::cleanroomLoader};
constexpr std::array<const char *, 7> names{"Forge", "NeoForge", "Fabric", "OptiFine", "LiteLoader", "Rift", "CleanroomLoader"};
bool sameSpec(VersionSpec a, VersionSpec b) { a.managed = b.managed = false; return a == b; }
bool safeName(const QString &name) {
    return !name.trimmed().isEmpty() && name != "." && name != ".." && !name.startsWith("[Managed]") &&
        !name.contains('/') && !name.contains('\\') && !name.contains(':') && !name.contains(QChar::Null);
}
}

InstanceManagementPage::InstanceManagementPage(AppContext &context, GameInstaller &installer, QWidget *parent)
    : QWidget(parent), context(context), installer(installer) {
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(16, 16, 16, 16);
    layout->setSpacing(16);
    auto *left = new QWidget(this);
    left->setMinimumWidth(300);
    left->setMaximumWidth(420);
    auto *leftLayout = new QVBoxLayout(left);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    directoryControls = new QWidget(left);
    auto *row = new QHBoxLayout(directoryControls);
    row->setContentsMargins(0, 0, 0, 0);
    directories = new QComboBox(directoryControls);
    directories->setObjectName("managementMinecraftDirectory");
    directories->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    directories->setMinimumContentsLength(16);
    auto *newDirectory = new QPushButton(tr("新建目录"), directoryControls);
    newDirectory->setObjectName("createMinecraftDirectory");
    row->addWidget(directories, 1);
    row->addWidget(newDirectory);
    leftLayout->addWidget(directoryControls);
    treeHost = new QWidget(left);
    treeLayout = new QVBoxLayout(treeHost);
    treeLayout->setContentsMargins(0, 0, 0, 0);
    leftLayout->addWidget(treeHost, 1);
    newButton = new QPushButton(tr("新建实例"), left);
    newButton->setObjectName("newManagedInstance");
    leftLayout->addWidget(newButton);
    layout->addWidget(left, 1);

    auto *right = new QWidget(this);
    auto *rightLayout = new QVBoxLayout(right);
    rightLayout->setContentsMargins(0, 0, 0, 0);
    heading = new QLabel(tr("新建实例"), right);
    auto font = heading->font(); font.setBold(true); font.setPointSize(font.pointSize() + 3); heading->setFont(font);
    rightLayout->addWidget(heading);
    form = new QWidget(right);
    auto *grid = new QGridLayout(form);
    grid->setContentsMargins(0, 12, 0, 12);
    instanceName = new QLineEdit(form);
    instanceName->setObjectName("managementInstanceName");
    grid->addWidget(new QLabel(tr("实例名称"), form), 0, 0);
    grid->addWidget(instanceName, 0, 1, 1, 3);
    minecraftVersion = new QComboBox(form);
    minecraftVersion->setObjectName("managementMinecraftVersion");
    grid->addWidget(new QLabel(tr("Minecraft"), form), 1, 0);
    grid->addWidget(minecraftVersion, 1, 1, 1, 3);
    for (size_t i = 0; i < loaders.size(); ++i) {
        loaders[i] = new QComboBox(form);
        loaders[i]->setObjectName(QStringLiteral("management") + names[i]);
        grid->addWidget(new QLabel(QString::fromLatin1(names[i]), form), 2 + int(i / 2), int(i % 2) * 2);
        grid->addWidget(loaders[i], 2 + int(i / 2), int(i % 2) * 2 + 1);
        connect(loaders[i], &QComboBox::currentIndexChanged, this, [this, i] {
            if (loaders[i]->currentData().toString().isEmpty()) return;
            // 核心加载器互斥；OptiFine/LiteLoader 只保留与 Forge/原版的组合。
            const std::array<size_t, 5> core{0, 1, 2, 5, 6};
            if (std::find(core.begin(), core.end(), i) != core.end()) {
                for (const auto other : core) if (other != i) { QSignalBlocker block(loaders[other]); loaders[other]->setCurrentIndex(0); }
                if (i != 0) for (const auto other : {3, 4}) { QSignalBlocker block(loaders[other]); loaders[other]->setCurrentIndex(0); }
            } else {
                for (const auto other : {1, 2, 5, 6}) { QSignalBlocker block(loaders[other]); loaders[other]->setCurrentIndex(0); }
            }
        });
    }
    asVersion = new QCheckBox(tr("作为版本（保存到 versions，而不是 instances）"), form);
    asVersion->setObjectName("managementAsVersion");
    grid->addWidget(asVersion, 6, 0, 1, 4);
    grid->setColumnStretch(1, 1); grid->setColumnStretch(3, 1);
    rightLayout->addWidget(form);
    auto *buttons = new QHBoxLayout;
    refresh = new QPushButton(tr("刷新版本清单"), right);
    refresh->setObjectName("refreshManagementManifests");
    apply = new QPushButton(tr("创建并安装"), right);
    apply->setObjectName("applyInstanceManagement");
    buttons->addWidget(refresh); buttons->addStretch(); buttons->addWidget(apply);
    rightLayout->addLayout(buttons);
    status = new QLabel(right);
    status->setObjectName("instanceManagementStatus"); status->setTextFormat(Qt::PlainText); status->setWordWrap(true);
    rightLayout->addWidget(status);
    rightLayout->addStretch();
    layout->addWidget(right, 2);
    connect(directories, &QComboBox::currentIndexChanged, this, &InstanceManagementPage::loadDirectory);
    connect(newDirectory, &QPushButton::clicked, this, [this] {
        bool ok = false;
        const auto path = QInputDialog::getText(this, tr("新建 .minecraft 目录"), tr("目录路径"), QLineEdit::Normal,
                                               defaultMinecraftDirectory().absolutePath(), &ok);
        if (ok && !path.trimmed().isEmpty()) addMinecraftDirectory(QDir(path.trimmed()));
    });
    connect(newButton, &QPushButton::clicked, this, &InstanceManagementPage::newInstance);
    connect(apply, &QPushButton::clicked, this, &InstanceManagementPage::applyChanges);
    connect(refresh, &QPushButton::clicked, this, &InstanceManagementPage::fetchManifests);
    connect(minecraftVersion, &QComboBox::currentIndexChanged, this, [this] { refreshLoaders(true); });
    connect(&installer, &GameInstaller::ready, this, [this] { refreshVersions(); });
    connect(&installer, &GameInstaller::manifestFetchFailed, this, [this](const QString &type, const QString &error) {
        if (!busy) fail(tr("%1 清单获取失败：%2").arg(type, error));
    });
    connect(&installer, &GameInstaller::installationProgress, this, [this](const QString &version, qint64 done, qint64 total) {
        if (busy) status->setText(tr("正在安装 %1：%2 / %3 个文件").arg(version).arg(done).arg(total));
    });
    connect(&installer, &GameInstaller::installationTaskAdded, this, [this](const QString &, DownloadTaskPtr task) { emit taskAdded(task); });
    reloadDirectories();
    loadDirectory();
}

InstanceManagementPage::~InstanceManagementPage() { delete tree; }
QDir InstanceManagementPage::defaultMinecraftDirectory() { return QDir(QCoreApplication::applicationDirPath() + "/.minecraft"); }
void InstanceManagementPage::showEvent(QShowEvent *event) {
    QWidget::showEvent(event);
    if (!queried) { queried = true; fetchManifests(); }
}
void InstanceManagementPage::fetchManifests() {
    if (busy) return;
    // 已有成功缓存不在首次显示时重取；手动刷新才强制更新。
    const bool force = sender() == refresh;
    if (force || !installer.completedManifests.test(GameInstaller::Vanilla)) installer.fetchVanillaManifest();
    using Fetch = void (GameInstaller::*)();
    const std::array<Fetch, 7> fetch{&GameInstaller::fetchForgeManifest, &GameInstaller::fetchNeoForgeManifest,
        &GameInstaller::fetchFabricManifest, &GameInstaller::fetchOptiFineManifest, &GameInstaller::fetchLiteLoaderManifest,
        &GameInstaller::fetchRiftManifest, &GameInstaller::fetchCleanroomLoaderManifest};
    const std::array<int, 7> types{GameInstaller::Forge, GameInstaller::NeoForge, GameInstaller::Fabric, GameInstaller::OptiFine,
        GameInstaller::LiteLoader, GameInstaller::Rift, GameInstaller::CleanroomLoader};
    for (size_t i = 0; i < fetch.size(); ++i)
        if (force || !installer.completedManifests.test(types[i])) (installer.*fetch[i])();
    refreshVersions();
}
void InstanceManagementPage::reloadDirectories(const QString &selected) {
    QSignalBlocker block(directories);
    directories->clear();
    QSet<QString> seen;
    for (const auto &directory : context.minecraftDirs) {
        const auto path = directory.dotMinecraftDirectory.absolutePath();
        if (!QDir(path).exists() || seen.contains(path)) continue;
        seen.insert(path); directories->addItem(QDir::toNativeSeparators(path), path);
    }
    const auto index = directories->findData(selected);
    if (index >= 0) directories->setCurrentIndex(index);
}
bool InstanceManagementPage::addMinecraftDirectory(const QDir &directory) {
    if (busy) return false;
    try {
        auto root = DotMinecraft::create(directory, context);
        const auto previous = context.minecraftDirs;
        context.minecraftDirs.removeIf([&](const DotMinecraft &entry) { return entry.dotMinecraftDirectory.absolutePath() == root.dotMinecraftDirectory.absolutePath(); });
        context.minecraftDirs.append(root);
        const auto saved = context.saveGameDirectories();
        if (!saved) { context.minecraftDirs = previous; fail(saved.error()); return false; }
        reloadDirectories(root.dotMinecraftDirectory.absolutePath());
        loadDirectory();
        return true;
    } catch (const std::exception &error) { fail(QString::fromUtf8(error.what())); return false; }
}
void InstanceManagementPage::loadDirectory() {
    if (busy) return;
    delete tree; tree = nullptr;
    minecraft.reset();
    const auto path = directories->currentData().toString();
    if (!path.isEmpty()) minecraft = DotMinecraft::open(QDir(path), context);
    rebuildTree();
    refreshVersions();
    if (minecraft && !minecraft->selectedInstance.isEmpty()) editInstance(minecraft->selectedInstance);
    else newInstance();
}
void InstanceManagementPage::rebuildTree() {
    delete tree; tree = nullptr;
    if (!minecraft) return;
    tree = new InstanceTreeWidget(*minecraft, treeHost);
    treeLayout->addWidget(tree);
    tree->show();
    connect(tree, &InstanceTreeWidget::instanceSelected, this, &InstanceManagementPage::editInstance);
}
void InstanceManagementPage::newInstance() {
    if (busy) return;
    creating = true;
    editingSpec = {};
    heading->setText(tr("新建实例"));
    instanceName->setReadOnly(false); instanceName->clear();
    asVersion->setVisible(true); asVersion->setChecked(false);
    apply->setText(tr("创建并安装"));
    refreshLoaders(true);
    setBusy(false);
    status->setText(minecraft ? tr("填写名称和版本后创建。独立实例保存在 instances，共享依赖保存在托管版本库。") : tr("请先选择或新建 .minecraft 目录。"));
}
void InstanceManagementPage::editInstance(const QString &name) {
    if (busy || !minecraft) return;
    for (const auto &instance : std::as_const(minecraft->instances)) {
        if (instance.name() != name) continue;
        creating = false; editingSpec = instance.requiredVersion;
        heading->setText(tr("管理实例：%1").arg(name));
        instanceName->setText(name); instanceName->setReadOnly(true);
        asVersion->setChecked(instance.versionAsInstance); asVersion->hide();
        apply->setText(tr("保存并安装"));
        refreshVersions();
        { QSignalBlocker block(minecraftVersion); minecraftVersion->setCurrentIndex(minecraftVersion->findData(editingSpec.minecraftVersion)); }
        for (size_t i = 0; i < fields.size(); ++i) { QSignalBlocker block(loaders[i]); loaders[i]->clear(); loaders[i]->addItem(tr("无"), editingSpec.*fields[i]); }
        refreshLoaders(false);
        setBusy(false);
        status->setText(instance.versionAsInstance
            ? tr("已安装的版本仅展示版本和加载器信息，保留其原始 JSON、JAR 及自定义修改。")
            : tr("修改 Minecraft 版本后会清除旧加载器选择，保存时安装新的共享依赖。"));
        return;
    }
}
void InstanceManagementPage::refreshVersions() {
    const auto selected = minecraftVersion->currentData().toString();
    QSignalBlocker block(minecraftVersion);
    minecraftVersion->clear();
    QSet<QString> seen;
    auto append = [&](const QString &id) { if (!id.isEmpty() && !seen.contains(id)) { seen.insert(id); minecraftVersion->addItem(id, id); } };
    for (const auto *list : {&installer.release, &installer.snapshot, &installer.old_beta, &installer.old_alpha})
        for (const auto &version : *list) append(version.id);
    if (minecraft) for (const auto &version : minecraft->versions) append(version.spec.minecraftVersion);
    append(editingSpec.minecraftVersion);
    const auto index = minecraftVersion->findData(selected);
    if (index >= 0) minecraftVersion->setCurrentIndex(index);
    refreshLoaders(false);
}
void InstanceManagementPage::refreshLoaders(bool reset) {
    const auto version = minecraftVersion->currentData().toString();
    for (size_t i = 0; i < loaders.size(); ++i) {
        const auto selected = reset ? QString{} : loaders[i]->currentData().toString();
        auto available = (installer.*tables[i]).value(version);
        if (minecraft) for (const auto &local : minecraft->versions)
            if (local.spec.minecraftVersion == version && !(local.spec.*fields[i]).isEmpty()) available.append(local.spec.*fields[i]);
        if (!reset && editingSpec.minecraftVersion == version && !(editingSpec.*fields[i]).isEmpty()) available.append(editingSpec.*fields[i]);
        available.removeDuplicates();
        QSignalBlocker block(loaders[i]);
        loaders[i]->clear(); loaders[i]->addItem(tr("无"), QString{});
        for (const auto &loader : available) loaders[i]->addItem(loader, loader);
        const auto index = loaders[i]->findData(selected);
        if (index >= 0) loaders[i]->setCurrentIndex(index);
        loaders[i]->setEnabled(!busy && (creating || !asVersion->isChecked()) && !available.isEmpty());
    }
}
VersionSpec InstanceManagementPage::selectedSpec() const {
    VersionSpec spec;
    spec.minecraftVersion = minecraftVersion->currentData().toString();
    for (size_t i = 0; i < fields.size(); ++i) spec.*fields[i] = loaders[i]->currentData().toString();
    return spec;
}
void InstanceManagementPage::setBusy(bool value) {
    busy = value;
    const bool editable = creating || !asVersion->isChecked();
    directoryControls->setEnabled(!busy);
    treeHost->setEnabled(!busy);
    newButton->setEnabled(!busy && minecraft.has_value());
    form->setEnabled(!busy && minecraft.has_value() && editable);
    apply->setVisible(editable);
    apply->setEnabled(!busy && minecraft.has_value() && editable);
    refresh->setEnabled(!busy);
    if (!busy) refreshLoaders(false);
}
void InstanceManagementPage::fail(const QString &message) { status->setText(message); }
void InstanceManagementPage::applyChanges() {
    if (busy || !minecraft) return;
    if (!creating && asVersion->isChecked()) return;
    const auto name = instanceName->text().trimmed();
    const auto spec = selectedSpec();
    if (!safeName(name) || spec.minecraftVersion.isEmpty()) { fail(tr("请填写有效名称并选择 Minecraft 版本。")); return; }
    if (creating && (minecraft->instanceFolderNames().contains(name) ||
        std::any_of(minecraft->instances.cbegin(), minecraft->instances.cend(), [&](const Instance &i) { return i.name() == name; }) ||
        QFileInfo::exists(minecraft->dotMinecraftDirectory.filePath("instances/" + name)) || QFileInfo::exists(minecraft->dotMinecraftDirectory.filePath("versions/" + name)))) {
        fail(tr("名称已被实例、目录或集合使用。")); return;
    }
    installAndStore(name, spec, asVersion->isChecked(), creating);
}
void InstanceManagementPage::commitInstance(const QString &name, const VersionSpec &spec, bool versionMode, bool create, const Version &dependency) {
    if (!minecraft) return;
    auto saved = minecraft->storeInstance(name, spec, versionMode, dependency, create);
    if (!saved) { setBusy(false); fail(saved.error()); return; }
    const auto selected = minecraft->selectInstance(name);
    const auto previous = context.minecraftDirs;
    context.minecraftDirs.removeIf([this](const DotMinecraft &root) { return root.dotMinecraftDirectory.absolutePath() == minecraft->dotMinecraftDirectory.absolutePath(); });
    context.minecraftDirs.append(*minecraft);
    const auto registered = context.saveGameDirectories();
    if (!registered) context.minecraftDirs = previous;
    setBusy(false);
    rebuildTree();
    editInstance(name);
    if (!selected) fail(selected.error());
    else if (!registered) fail(registered.error());
    else status->setText(tr("已保存：%1").arg(name));
    emit instancesChanged(minecraft->dotMinecraftDirectory.absolutePath());
}
void InstanceManagementPage::installAndStore(const QString &name, const VersionSpec &spec, bool versionMode, bool create) {
    if (installer.isInstalling()) { fail(tr("安装器正在执行其他任务，请稍后重试。")); return; }
    for (const auto &version : std::as_const(minecraft->versions))
        if (version.canUseForIndependentInstance() && sameSpec(spec, version.spec)) { commitInstance(name, spec, versionMode, create, version); return; }
    if (!spec.optifineVersion.isEmpty() || !spec.liteloaderVersion.isEmpty() || !spec.riftVersion.isEmpty() || !spec.cleanroomLoaderVersion.isEmpty()) {
        fail(tr("所选加载器的安装尚未实现；目前可安装原版、Forge、NeoForge 和 Fabric。")); return;
    }
    const int primaryLoaders = (!spec.forgeVersion.isEmpty() ? 1 : 0) +
                               (!spec.neoforgeVersion.isEmpty() ? 1 : 0) +
                               (!spec.fabricVersion.isEmpty() ? 1 : 0);
    if (primaryLoaders > 1) {
        fail(tr("Forge、NeoForge 和 Fabric 不能同时安装。")); return;
    }
    const VanillaVersion *vanilla = nullptr;
    for (const auto *list : {&installer.release, &installer.snapshot, &installer.old_beta, &installer.old_alpha})
        for (const auto &entry : *list) if (entry.id == spec.minecraftVersion) vanilla = &entry;
    if (!vanilla) { fail(tr("原版清单尚未包含该版本，请刷新后重试。")); return; }
    auto targetName = QStringLiteral("[Managed]") + spec.minecraftVersion;
    if (!spec.forgeVersion.isEmpty()) targetName += "-Forge-" + spec.forgeVersion;
    if (!spec.neoforgeVersion.isEmpty()) targetName += "-NeoForge-" + spec.neoforgeVersion;
    if (!spec.fabricVersion.isEmpty()) targetName += "-Fabric-" + spec.fabricVersion;
    auto root = std::make_shared<DotMinecraft>(*minecraft);
    auto version = std::make_shared<Version>(context);
    version->directory = QDir(root->dotMinecraftDirectory.filePath("versions/" + targetName));
    const bool needsLoader = primaryLoaders == 1;
    bool resume = false;
    if (QFileInfo::exists(version->directory.filePath(targetName + ".json"))) {
        const auto loaded = version->loadJson();
        auto vanillaSpec = spec;
        vanillaSpec.forgeVersion.clear();
        vanillaSpec.neoforgeVersion.clear();
        vanillaSpec.fabricVersion.clear();
        if (!loaded || !version->canUseForIndependentInstance() || !sameSpec(version->spec, vanillaSpec)) {
            fail(tr("目标托管版本已存在不兼容的数据，不能覆盖。")); return;
        }
        resume = true;
    }
    setBusy(true);
    QPointer<InstanceManagementPage> page(this);
    auto *job = new QObject(&installer); // 目标 Version 比异步安装长寿，页面关闭也不会悬空。
    auto loaderStarted = std::make_shared<bool>(false);
    auto abort = [job, page, version, root](const QString &error) {
        job->deleteLater();
        if (page) { page->setBusy(false); page->fail(error); }
    };
    connect(&installer, &GameInstaller::installationFailed, job, [targetName, abort](const QString &id, const QString &error) { if (id == targetName) abort(error); });
    auto startLoader = [thisInstaller = &installer, root, version, spec, loaderStarted] {
        *loaderStarted = true;
        if (!spec.forgeVersion.isEmpty()) thisInstaller->installForge(*root, *version, spec.forgeVersion, true);
        else if (!spec.neoforgeVersion.isEmpty()) thisInstaller->installNeoForge(*root, *version, spec.neoforgeVersion, true);
        else if (!spec.fabricVersion.isEmpty()) thisInstaller->installFabric(*root, *version, spec.fabricVersion, true);
    };
    connect(&installer, &GameInstaller::installationFinished, job,
        [page, job, root, version, name, spec, versionMode, create, targetName, needsLoader, loaderStarted, startLoader, abort](const QString &id) {
            if (id != targetName) return;
            const auto loaded = version->loadJson();
            if (!loaded) { abort(loaded.error().message); return; }
            if (!*loaderStarted && needsLoader) { startLoader(); return; }
            if (!version->canUseForIndependentInstance() || !sameSpec(version->spec, spec)) { abort(QStringLiteral("Installed version does not match the requested version.")); return; }
            job->deleteLater();
            if (page) page->commitInstance(name, spec, versionMode, create, *version);
        });
    if (resume && needsLoader) startLoader();
    else installer.installVanilla(*root, *vanilla, targetName, true);
}
