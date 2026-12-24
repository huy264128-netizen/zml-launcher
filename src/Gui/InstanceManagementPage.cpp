#include "Gui/InstanceManagementPage.hpp"
#include "AppContext/AppContext.hpp"
#include "InstallVersion/ManagedInstall.hpp"
#include "Gui/InstanceTreeWidget.hpp"
#include "Gui/InstalledModsWidget.hpp"
#include <QTabWidget>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QFileInfo>
#include <QFileDialog>
#include <QFutureWatcher>
#include <QtConcurrentRun>
#include "InstallVersion/Modpack.hpp"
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
constexpr std::array<QString VersionSpec::*, 8> fields{
    &VersionSpec::forgeVersion, &VersionSpec::neoforgeVersion, &VersionSpec::fabricVersion,
    &VersionSpec::optifineVersion, &VersionSpec::liteloaderVersion, &VersionSpec::riftVersion,
    &VersionSpec::cleanroomLoaderVersion, &VersionSpec::quiltVersion};
constexpr std::array<Table GameInstaller::*, 8> tables{
    &GameInstaller::forge, &GameInstaller::neoforge, &GameInstaller::fabric, &GameInstaller::optifine,
    &GameInstaller::liteloader, &GameInstaller::rift, &GameInstaller::cleanroomLoader, &GameInstaller::quilt};
constexpr std::array<const char *, 8> names{"Forge", "NeoForge", "Fabric", "OptiFine", "LiteLoader", "Rift", "CleanroomLoader", "Quilt"};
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
    auto *actions = new QHBoxLayout;
    actions->addWidget(newButton);
    importButton = new QPushButton(tr("导入整合包"), left);
    importButton->setObjectName("importModpack");
    actions->addWidget(importButton);
    leftLayout->addLayout(actions);
    connect(importButton, &QPushButton::clicked, this, [this] {
        const auto path = QFileDialog::getOpenFileName(this, tr("导入 Modrinth 整合包"), {},
                                                       tr("Modrinth 整合包 (*.mrpack *.zip)"));
        if (!path.isEmpty()) importModpack(path);
    });
    layout->addWidget(left, 1);

    auto *right = new QWidget(this);
    auto *rightLayout = new QVBoxLayout(right);
    rightLayout->setContentsMargins(0, 0, 0, 0);
    heading = new QLabel(tr("新建实例"), right);
    auto font = heading->font(); font.setBold(true); font.setPointSize(font.pointSize() + 3); heading->setFont(font);
    rightLayout->addWidget(heading);
    tabs = new QTabWidget(right);
    tabs->setObjectName("managementTabs");
    auto *settings = new QWidget(tabs);
    auto *settingsLayout = new QVBoxLayout(settings);
    mods = new InstalledModsWidget(tabs);
    tabs->addTab(settings, tr("基本设置"));
    tabs->addTab(mods, tr("模组管理"));
    rightLayout->addWidget(tabs, 1);
    connect(mods, &InstalledModsWidget::downloadRequested, this, &InstanceManagementPage::downloadModsRequested);
    form = new QWidget(settings);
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
            // 安装器只支持单个加载器。读取已有组合时阻塞信号，用户改选时才清空其它项。
            if (!loaders[i]->currentData().toString().isEmpty()) {
                for (size_t other = 0; other < loaders.size(); ++other) {
                    if (other == i) continue;
                    const QSignalBlocker block(loaders[other]);
                    loaders[other]->setCurrentIndex(0);
                }
            }
            resetOptiFineInstaller();
        });
    }
    asVersion = new QCheckBox(tr("作为版本（保存到 versions，而不是 instances）"), form);
    asVersion->setObjectName("managementAsVersion");
    grid->addWidget(asVersion, 6, 0, 1, 4);
    chooseOptiFine = new QPushButton(form);
    chooseOptiFine->setObjectName("chooseOptiFineInstaller");
    grid->addWidget(chooseOptiFine, 7, 0, 1, 4);
    connect(chooseOptiFine, &QPushButton::clicked, this, [this] {
        const auto file = QFileDialog::getOpenFileName(this, tr("选择可信的 OptiFine 安装包"), {},
                                                       tr("OptiFine 安装包 (*.jar)"));
        if (file.isEmpty()) return;
        this->installer.optifineInstaller = file;
        chooseOptiFine->setText(tr("安装时将运行 %1 的补丁程序，点击更换").arg(QFileInfo(file).fileName()));
        chooseOptiFine->setToolTip(file);
    });
    grid->setColumnStretch(1, 1); grid->setColumnStretch(3, 1);
    settingsLayout->addWidget(form);
    auto *buttons = new QHBoxLayout;
    refresh = new QPushButton(tr("刷新版本清单"), settings);
    refresh->setObjectName("refreshManagementManifests");
    apply = new QPushButton(tr("创建并安装"), settings);
    apply->setObjectName("applyInstanceManagement");
    buttons->addWidget(refresh); buttons->addStretch(); buttons->addWidget(apply);
    settingsLayout->addLayout(buttons);
    status = new QLabel(settings);
    status->setObjectName("instanceManagementStatus"); status->setTextFormat(Qt::PlainText); status->setWordWrap(true);
    settingsLayout->addWidget(status);
    settingsLayout->addStretch();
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
    reloadDirectories(context.initialGameDirectory());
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
    const std::array<Fetch, 8> fetch{&GameInstaller::fetchForgeManifest, &GameInstaller::fetchNeoForgeManifest,
        &GameInstaller::fetchFabricManifest, &GameInstaller::fetchOptiFineManifest, &GameInstaller::fetchLiteLoaderManifest,
        &GameInstaller::fetchRiftManifest, &GameInstaller::fetchCleanroomLoaderManifest, &GameInstaller::fetchQuiltManifest};
    const std::array<int, 8> types{GameInstaller::Forge, GameInstaller::NeoForge, GameInstaller::Fabric, GameInstaller::OptiFine,
        GameInstaller::LiteLoader, GameInstaller::Rift, GameInstaller::CleanroomLoader, GameInstaller::Quilt};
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
void InstanceManagementPage::selectDirectory(const QString &path) {
    if (busy) return;
    reloadDirectories(path);
    loadDirectory();
}
bool InstanceManagementPage::addMinecraftDirectory(const QDir &directory) {
    if (busy) return false;
    try {
        auto root = DotMinecraft::create(directory, context);
        const auto saved = context.rememberGameDirectory(root);
        if (!saved) { fail(saved.error()); return false; }
        reloadDirectories(root.dotMinecraftDirectory.absolutePath());
        loadDirectory();
        emit instancesChanged(root.dotMinecraftDirectory.absolutePath());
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
void InstanceManagementPage::refreshMods(const QString &gameDirectory) {
    mods->refreshIfCurrent(gameDirectory);
}
void InstanceManagementPage::newInstance() {
    if (busy) return;
    creating = true;
    tabs->setCurrentIndex(0);
    mods->clearInstance();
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
        const auto &spec = instance.usingVersion ? instance.usingVersion->spec : editingSpec;
        QString loader;
        if (!spec.fabricVersion.isEmpty()) loader = "fabric";
        else if (!spec.quiltVersion.isEmpty()) loader = "quilt";
        else if (!spec.neoforgeVersion.isEmpty()) loader = "neoforge";
        else if (!spec.forgeVersion.isEmpty() || !spec.cleanroomLoaderVersion.isEmpty()) loader = "forge";
        mods->setInstance(instance.directory, minecraft->modLibrary(), instance.mods, loader);
        resetOptiFineInstaller();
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
    if (reset || installer.optifineInstaller.isEmpty()) resetOptiFineInstaller();
    chooseOptiFine->setVisible(!loaders[3]->currentData().toString().isEmpty() && (creating || !asVersion->isChecked()));
}
void InstanceManagementPage::resetOptiFineInstaller() {
    installer.optifineInstaller.clear();
    chooseOptiFine->setText(tr("选择可信的 OptiFine 安装包…（安装时会运行其补丁程序）"));
    chooseOptiFine->setToolTip({});
    chooseOptiFine->setVisible(!loaders[3]->currentData().toString().isEmpty() && (creating || !asVersion->isChecked()));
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
    importButton->setEnabled(newButton->isEnabled());
    form->setEnabled(!busy && minecraft.has_value() && editable);
    apply->setVisible(editable);
    apply->setEnabled(!busy && minecraft.has_value() && editable);
    refresh->setEnabled(!busy);
    tabs->setTabEnabled(1, !busy && !creating && minecraft.has_value());
    if (!busy) refreshLoaders(false);
}
void InstanceManagementPage::fail(const QString &message) { status->setText(message); }
bool InstanceManagementPage::availableName(const QString &name) const {
    return safeName(name) && !minecraft->instanceFolderNames().contains(name) &&
        std::none_of(minecraft->instances.cbegin(), minecraft->instances.cend(), [&](const Instance &i) { return i.name() == name; }) &&
        !QFileInfo::exists(minecraft->dotMinecraftDirectory.filePath("instances/" + name)) &&
        !QFileInfo::exists(minecraft->dotMinecraftDirectory.filePath("versions/" + name));
}

void InstanceManagementPage::importModpack(const QString &path, const QString &requestedName) {
    if (busy || !minecraft) return;
    setBusy(true);
    status->setText(tr("正在读取整合包…"));
    auto *watcher = new QFutureWatcher<decltype(Modpack::unpack(path, minecraft->dotMinecraftDirectory))>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, requestedName] {
        const auto result = watcher->result();
        watcher->deleteLater();
        if (!result) { setBusy(false); fail(result.error()); return; }
        auto pack = *result;
        QString name = requestedName.trimmed();
        if (requestedName.isEmpty()) {
            bool ok = false;
            name = QInputDialog::getText(this, tr("导入整合包"),
                tr("Minecraft %1 · 包含客户端可选文件。请仅导入可信来源的整合包。\n新实例名称").arg(pack->spec.minecraftVersion),
                QLineEdit::Normal, pack->name, &ok).trimmed();
            if (!ok) { setBusy(false); status->setText(tr("已取消导入。")); return; }
        }
        if (!availableName(name)) { setBusy(false); fail(tr("实例名称无效或已被使用。")); return; }
        if (installer.isInstalling()) { setBusy(false); fail(tr("安装器忙，请稍后重试。")); return; }
        auto *job = new QObject(this);
        connect(&installer, &GameInstaller::installationFailed, job, [this, job](const QString &id, const QString &error) {
            if (id != "Modrinth") return;
            job->deleteLater();
            setBusy(false);
            fail(error);
        });
        connect(&installer, &GameInstaller::installationFinished, job, [this, job, pack, name](const QString &id) {
            if (id != "Modrinth") return;
            job->deleteLater();
            disconnect(&installer, nullptr, job, nullptr);
            setBusy(false);
            installAndStore(name, pack->spec, false, true, pack);
        });
        installer.downloadModpack(*minecraft, pack);
    });
    watcher->setFuture(QtConcurrent::run(&Modpack::unpack, path, minecraft->dotMinecraftDirectory));
}

void InstanceManagementPage::applyChanges() {
    if (busy || !minecraft) return;
    if (!creating && asVersion->isChecked()) return;
    const auto name = instanceName->text().trimmed();
    const auto spec = selectedSpec();
    if (!safeName(name) || spec.minecraftVersion.isEmpty()) { fail(tr("请填写有效名称并选择 Minecraft 版本。")); return; }
    if (creating && !availableName(name)) {
        fail(tr("名称已被实例、目录或集合使用。")); return;
    }
    installAndStore(name, spec, asVersion->isChecked(), creating);
}
void InstanceManagementPage::commitInstance(const QString &name, const VersionSpec &spec, bool versionMode, bool create, const Version &dependency, const std::shared_ptr<Modpack> &pack) {
    if (!minecraft) return;
    auto saved = minecraft->storeInstance(name, spec, versionMode, dependency, create, pack ? pack->game.path() : QString{});
    if (!saved) { setBusy(false); fail(saved.error()); return; }
    const auto selected = minecraft->selectInstance(name);
    // 首页可能在编辑期间保存了新的目录运行方式，实例管理页只负责改实例关联。
    for (const auto &registered : std::as_const(context.minecraftDirs))
        if (registered.dotMinecraftDirectory.canonicalPath() == minecraft->dotMinecraftDirectory.canonicalPath()) {
            minecraft->launchMode = registered.launchMode;
            break;
        }
    const auto registered = context.rememberGameDirectory(*minecraft);
    setBusy(false);
    rebuildTree();
    editInstance(name);
    if (!selected) fail(selected.error());
    else if (!registered) fail(registered.error());
    else status->setText(tr("已保存：%1").arg(name));
    emit instancesChanged(minecraft->dotMinecraftDirectory.absolutePath());
}
void InstanceManagementPage::installAndStore(const QString &name, const VersionSpec &spec, bool versionMode, bool create, std::shared_ptr<Modpack> pack) {
    if (installer.isInstalling()) { fail(tr("安装器正在执行其他任务，请稍后重试。")); return; }
    for (const auto &version : std::as_const(minecraft->versions))
        if (version.canUseForIndependentInstance() && sameSpec(spec, version.spec)) { commitInstance(name, spec, versionMode, create, version, pack); return; }
    setBusy(true);
    status->setText(tr("正在查找适用的托管版本…"));
    auto *job = new ManagedInstall(installer, *minecraft, spec, this);
    connect(job, &ManagedInstall::installing, status, &QLabel::setText);
    connect(job, &ManagedInstall::failed, this, [this](const QString &error, const QString &path) {
        setBusy(false);
        fail(path.isEmpty() ? error : error + '\n' + path);
    });
    connect(job, &ManagedInstall::succeeded, this,
            [this, name, spec, versionMode, create, pack](const Version &version) {
        commitInstance(name, spec, versionMode, create, version, pack);
    });
    job->start();
}
