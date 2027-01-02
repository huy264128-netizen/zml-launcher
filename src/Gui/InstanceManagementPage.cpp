#include "Gui/InstanceManagementPage.hpp"
#include "CardStrip_p.hpp"
#include "File/ResourceZip.hpp"
#include "LauncherSpacing_p.hpp"
#include "../Download/InstanceTaskObserver_p.hpp"
#include "GameInstance/LoaderDisplayName.hpp"
#include "Gui/InstanceSyncDialog.hpp"
#include "Automation/InstanceAutomation.hpp"
#include <QTimer>
#include "Gui/InstanceLifecycleDialog.hpp"
#include "AppContext/AppContext.hpp"
#include "InstallVersion/ManagedInstall.hpp"
#include "Gui/InstanceTreeWidget.hpp"
#include "Gui/InstalledModsWidget.hpp"
#include "Gui/InstanceResourcesWidget.hpp"
#include "Gui/ModUpdatesDialog.hpp"
#include "Gui/TabManager.hpp"
#include <QTabBar>
#include <QTabWidget>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QFileInfo>
#include <QFileDialog>
#include <QFutureWatcher>
#include <QtConcurrentRun>
#include "InstallVersion/PackImport.hpp"
#include "ModLibrary/ResourceInstaller.hpp"
#include "ModSource/CurseForgeSource.hpp"
#include "Gui/CurseForgeSettings.hpp"
#include <QDialog>
#include <QDialogButtonBox>
#include "InstanceSettingsForm_p.hpp"
#include <QScrollArea>
#include <QScrollBar>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QSet>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QTextDocument>
#include <QVBoxLayout>
#include <algorithm>
#include <QAbstractItemView>

namespace {
void updateDirectoryToolTip(QComboBox *directories) {
    const auto path = QDir::toNativeSeparators(directories->currentText());
    directories->setToolTip(path.isEmpty() ? QString{} : Qt::convertFromPlainText(path));
}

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
QString modLoader(const VersionSpec &spec) {
    if (!spec.fabricVersion.isEmpty()) return "fabric";
    if (!spec.quiltVersion.isEmpty()) return "quilt";
    if (!spec.neoforgeVersion.isEmpty()) return "neoforge";
    if (!spec.forgeVersion.isEmpty() || !spec.cleanroomLoaderVersion.isEmpty()) return "forge";
    return {};
}
bool safeName(const QString &name) {
    return !name.trimmed().isEmpty() && name != "." && name != ".." &&
        !name.contains('/') && !name.contains('\\') && !name.contains(':') && !name.contains(QChar::Null);
}

// 只调整实例目录的建议名称，保留原始清单中的包名供更新时匹配。
const QRegularExpression invalidImportCharacters(
    QStringLiteral(R"rx([\x00-\x1f\x7f\x{202a}-\x{202e}\x{2066}-\x{2069}\x{fffd}<>:"/\\|?*]+|\A\.+|\.+\z)rx"));

QString suggestedImportName(QString name) {
    name = name.trimmed().replace(invalidImportCharacters, "-");
    // 过滤非法字符后，仍可能遇到 CON、NUL.txt 等保留设备名。
    if (name.toUtf8().size() <= 255 && !ResourceZip::validName(name))
        name.prepend('_');
    return name;
}
}

InstanceManagementPage::InstanceManagementPage(AppContext &context, GameInstaller &installer, QWidget *parent, TabManager *workspace)
    : QWidget(parent), context(context), installer(installer) {
    policies = new zml::automation::InstanceAutomation(context.launcherProfileDir, context.storageAccounts(), this);
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(LauncherSpacing::page);
    layout->setSpacing(16);
    auto *left = new QWidget(this);
    left->setMaximumWidth(420);
    left->setObjectName("homeSidebar");
    sidebarLayout = new QVBoxLayout(left);
    sidebarLayout->setContentsMargins(0, 0, 0, 0);
    sidebarLayout->setSpacing(16);
    // 300 是下限，翻译或字体需要更多空间时仍尊重各按钮的最小宽度。
    sidebarLayout->addStrut(300);
    navigation = new QWidget(left);
    sidebarLayout->addWidget(navigation, 1);
    auto *leftLayout = new QVBoxLayout(navigation);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    leftLayout->setSpacing(LauncherSpacing::gap);
    auto *title = new QLabel(tr("游戏实例"), navigation);
    sidebarHeading = new QHBoxLayout;
    sidebarHeading->addWidget(title, 1);
    leftLayout->addLayout(sidebarHeading);
    directoryControls = new QWidget(navigation);
    auto *directoryLayout = new QVBoxLayout(directoryControls);
    directoryLayout->setContentsMargins(0, 0, 0, 0);
    directoryLayout->setSpacing(LauncherSpacing::gap);
    auto *row = new QHBoxLayout;
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(LauncherSpacing::gap);
    directories = new QComboBox(directoryControls);
    directories->setAccessibleName(tr("游戏目录"));
    directories->setObjectName("managementMinecraftDirectory");
    directories->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    directories->setMinimumContentsLength(16);
    auto *newDirectory = new QPushButton(tr("新建目录…"), directoryControls);
    newDirectory->setObjectName("createMinecraftDirectory");
    directories->setEditable(true);
    directories->setInsertPolicy(QComboBox::NoInsert);
    directories->setCompleter(nullptr);
    directories->lineEdit()->setObjectName("gameDirectory");
    directories->lineEdit()->setAccessibleName(tr("游戏目录"));
    directories->lineEdit()->setPlaceholderText(tr("输入或选择游戏目录"));
    connect(directories, &QComboBox::currentTextChanged, this, [this] {
        updateDirectoryToolTip(directories);
    });
    directoryLayout->addWidget(directories);
    auto *browse = new QPushButton(tr("浏览…"), directoryControls);
    auto *load = new QPushButton(tr("加载目录"), directoryControls);
    browse->setToolTip(tr("选择已有的游戏目录并加载其中的实例。"));
    load->setToolTip(tr("按上方路径重新读取实例和游戏版本。输入路径后也可以按回车。"));
    load->setObjectName("loadGameDirectory");
    row->addWidget(browse);
    row->addWidget(load);
    row->addWidget(newDirectory);
    directoryLayout->addLayout(row);
    connect(browse, &QPushButton::clicked, this, [this] {
        const auto path = QFileDialog::getExistingDirectory(this, tr("选择游戏目录"), directories->currentText());
        if (!path.isEmpty()) selectDirectory(path);
    });
    connect(load, &QPushButton::clicked, this, [this] {
        selectDirectory(QDir::fromNativeSeparators(directories->currentText().trimmed()));
    });
    connect(directories->lineEdit(), &QLineEdit::returnPressed, load, &QPushButton::click);
    leftLayout->addWidget(directoryControls);
    treeHost = new QWidget(navigation);
    treeHost->setObjectName("homeInstancePanel");
    // 小窗口仍给实例树留出可操作的高度，额外空间都分给树。
    treeHost->setMinimumHeight(6 * fontMetrics().lineSpacing());
    treeLayout = new QVBoxLayout(treeHost);
    treeLayout->setContentsMargins(0, 0, 0, 0);
    leftLayout->addWidget(treeHost, 1);
    newButton = new QPushButton(tr("新建实例"), navigation);
    newButton->setObjectName("newManagedInstance");
    auto *actions = new QHBoxLayout;
    actions->setSpacing(10);
    actions->addWidget(newButton, 1);
    importButton = new QPushButton(tr("导入整合包"), navigation);
    importButton->setObjectName("importModpack");
    actions->addWidget(importButton, 1);
    leftLayout->addLayout(actions);
    automationStatus = new QLabel(navigation);
    automationStatus->setObjectName("instanceAutomationStatus");
    automationStatus->setTextFormat(Qt::PlainText);
    automationStatus->setWordWrap(true);
    automationStatus->setTextInteractionFlags(Qt::TextSelectableByMouse);
    automationStatus->hide();
    leftLayout->addWidget(automationStatus);
    connect(importButton, &QPushButton::clicked, this, [this] {
        const auto path = QFileDialog::getOpenFileName(this, tr("导入整合包或选择实例目录中的 mmc-pack.json"), {},
            tr("Prism / MultiMC / Modrinth / CurseForge / ZML (*.mrpack *.zip *.json)"));
        if (!path.isEmpty()) importModpack(path);
    });
    layout->addWidget(left, 1);

    auto *right = new QWidget(this);
    right->setObjectName("homeContent");
    // 窄窗口由主窗口滚动，避免压掉启动设置和模组工具栏的按钮文字。
    right->setMinimumWidth(452);
    auto *rightLayout = new QVBoxLayout(right);
    rightLayout->setContentsMargins(0, 0, 0, 0);
    heading = new QLabel(tr("新建实例"), right);
    auto font = heading->font(); font.setBold(true); font.setPointSize(font.pointSize() + 3); heading->setFont(font);
    title->setFont(font);
    heading->setTextFormat(Qt::PlainText);
    heading->setWordWrap(true);

    setProperty("standaloneCards", true);
    tabs = new QTabWidget(right);
    tabs->setDocumentMode(true);
    tabs->tabBar()->setExpanding(false);
    tabs->setObjectName("managementTabs");
    tabs->tabBar()->setObjectName("managementTabBar");
    settings = new QWidget(tabs);
    // 独立嵌入时没有主导航，资源工具仍由本页承载。
    resourceTabs = workspace ? new QTabWidget(this) : tabs;
    if (workspace) {
        resourceTabs->setObjectName("resourceManagementTabs");
        resourceTabs->setProperty("standaloneCards", true);
        resourceTabs->setDocumentMode(true);
        resourceTabs->tabBar()->setExpanding(false);
        resourceTabs->tabBar()->setObjectName("managementTabBar");
    }
    mods = new InstalledModsWidget(resourceTabs);
    mods->setChangeGuards(policies->changeGuards());
    tabs->addTab(settings, tr("基本设置"));
    resourceTabs->addTab(mods, tr("模组管理"));
    for (auto kind : {ResourceKind::ResourcePack, ResourceKind::ShaderPack,
                      ResourceKind::DataPack, ResourceKind::World}) {
        auto *page = new InstanceResourcesWidget(kind, resourceTabs);
        resourcePages.append(page);
        resourceTabs->addTab(page, InstanceResources::label(kind));
        connect(page, &InstanceResourcesWidget::downloadRequested,
                this, &InstanceManagementPage::downloadResourcesRequested);
    }
    // 按当前目录和实例延迟创建工具。表单在自己的标签内滚动，避免撑大整个首页。
    const auto addTool = [this](const QString &name, const QString &title) {
        auto *page = new QScrollArea(tabs);
        page->setObjectName(name);
        page->viewport()->setAutoFillBackground(false);
        new zml::render::CardGlass(page->viewport(), 10);
        page->setFrameShape(QFrame::NoFrame);
        page->setWidgetResizable(true);
        tabs->addTab(page, title);
        return page;
    };
    lifecyclePage = addTool("manageInstanceLifecycle", tr("复制、备份与存档"));
    migrationPage = addTool("packMigration", tr("跨版本迁移"));
    tabs->setTabToolTip(tabs->indexOf(migrationPage),
                        tr("预览迁移到新版整合包后的文件变化。确认后创建新实例，原实例会保留。"));
    tabs->setUsesScrollButtons(true);
    connect(tabs, &QTabWidget::currentChanged, this, &InstanceManagementPage::showCurrentTool);
    connect(this, &InstanceManagementPage::selectedInstanceChanged, this, &InstanceManagementPage::showCurrentTool);
    rightLayout->addWidget(tabs, 1);
    connect(mods, &InstalledModsWidget::downloadRequested, this, &InstanceManagementPage::downloadModsRequested);
    connect(mods, &InstalledModsWidget::updatesRequested, this,
            [this, workspace](const QString &game, const QStringList &files) {
        if (busy || !minecraft) return;
        std::optional<ModUpdate::Target> current;
        QList<ModUpdate::Target> packs;
        for (const auto &instance : std::as_const(minecraft->instances)) {
            const auto &spec = instance.usingVersion ? instance.usingVersion->spec : instance.requiredVersion;
            ModUpdate::Target target{minecraft->dotMinecraftDirectory, instance.directory, minecraft->modHashIndex,
                                     instance.mods, spec, modLoader(spec), instance.versionAsInstance};
            if (instance.directory.absolutePath() == game) current = target;
            if (!instance.versionAsInstance && QFileInfo::exists(instance.directory.filePath("zml/modpack.json")))
                packs.append(target);
        }
        if (!current) return;
        auto *dialog = new ModUpdatesDialog(this->installer.downloads(), *current, packs, files, this);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->setChangeGuard(policies->changeGuards().update);
        if (!current->versionAsInstance) dialog->enableMigration();
        connect(dialog, &ModUpdatesDialog::taskAdded, this, &InstanceManagementPage::taskAdded);
        connect(dialog, &ModUpdatesDialog::updated, this, &InstanceManagementPage::refreshMods);
        const int tab = tabs->currentIndex();
        setBusy(true);
        connect(dialog, &QDialog::finished, this, [this, game, tab] {
            setBusy(false);
            if (tabs->isTabEnabled(tab)) tabs->setCurrentIndex(tab);
            refreshMods(game);
            refreshResources(game);
        });
        connect(dialog, &ModUpdatesDialog::migrationRequested, this, [this, dialog, game, workspace] {
            dialog->reject();
            if (busy || !minecraft || creating) return;
            for (const auto &item : std::as_const(minecraft->instances)) {
                if (item.directory.absolutePath() == game && item.name() == instanceName->text()) {
                    tabs->setCurrentWidget(migrationPage);
                    if (workspace) workspace->selectTab(this);
                    return;
                }
            }
        });
        dialog->open();
    });
    setupSettings();
    layout->addWidget(right, 2);
    connect(directories, &QComboBox::currentIndexChanged, this, &InstanceManagementPage::loadDirectory);
    connect(newDirectory, &QPushButton::clicked, this, [this] {
        bool ok = false;
        const auto path = QInputDialog::getText(this, tr("新建游戏目录"), tr("游戏目录的完整路径"), QLineEdit::Normal,
                                               defaultMinecraftDirectory().absolutePath(), &ok);
        if (ok && !path.trimmed().isEmpty()) addMinecraftDirectory(QDir(path.trimmed()));
    });
    connect(newButton, &QPushButton::clicked, this, &InstanceManagementPage::newInstance);
    connect(apply, &QPushButton::clicked, this, &InstanceManagementPage::applyChanges);
    connect(refresh, &QPushButton::clicked, this, &InstanceManagementPage::fetchManifests);
    connect(minecraftVersion, &QComboBox::currentIndexChanged, this, [this] { refreshLoaders(true); });
    connect(&installer, &GameInstaller::ready, this, [this] { refreshVersions(); });
    connect(&installer, &GameInstaller::manifestFetchFailed, this, [this](const QString &type, const QString &error) {
        if (!busy) fail(tr("无法获取 %1 版本列表。%2").arg(zml::loaderDisplayName(type), error));
    });
    connect(&installer, &GameInstaller::installationProgress, this, [this](const QString &version, qint64 done, qint64 total) {
        if (busy) status->setText(tr("正在安装 %1：%2 / %3 个文件")
                                      .arg(version, QString::number(done), QString::number(total)));
    });
    connect(&installer, &GameInstaller::installationTaskAdded, this, [this](const QString &, DownloadTaskPtr task) { emit taskAdded(task); });
    setupAutomation();
    connect(this, &InstanceManagementPage::instancesChanged, this, &InstanceManagementPage::syncWatchers);
    reloadDirectories(context.initialGameDirectory());
    loadDirectory();
}

InstanceManagementPage::~InstanceManagementPage() { delete tree; }
int InstanceManagementPage::heightForWidth(int width) const {
    // 首页滚动区按此值决定是否滚动。允许树和右侧视图收缩，同时为换行提示留足高度。
    return layout()->totalMinimumHeightForWidth(width);
}

void InstanceManagementPage::setupSettings() {
    auto *settingsLayout = new QVBoxLayout(settings);
    settingsLayout->setContentsMargins(0, 0, 0, 0);
    settingsLayout->setSpacing(LauncherSpacing::gap);
    auto *buttons = new QHBoxLayout;
    refresh = new QPushButton(tr("刷新版本列表"), settings);
    refresh->setObjectName("refreshManagementManifests");
    apply = new QPushButton(tr("创建并安装"), settings);
    apply->setObjectName("applyInstanceManagement");
    syncButton = new QPushButton(tr("云同步…"), settings);
    syncButton->setObjectName("openInstanceSync");
    connect(syncButton, &QPushButton::clicked, this, &InstanceManagementPage::openInstanceSync);
    automationButton = new QPushButton(tr("实例自动化…"), settings);
    automationButton->setObjectName("openInstanceAutomation");
    connect(automationButton, &QPushButton::clicked, this, &InstanceManagementPage::openAutomation);
    InstalledCards::iconButton(refresh, LauncherIcon::Refresh);
    buttons->addWidget(heading, 1);
    buttons->addWidget(apply);
    buttons->addWidget(syncButton);
    buttons->addWidget(automationButton);
    buttons->addWidget(refresh);
    settingsLayout->addWidget(cardStrip(buttons));

    settingsScroll = new QScrollArea(settings);
    settingsScroll->setObjectName("managementSettingsScroll");
    settingsScroll->setWidgetResizable(true);
    settingsScroll->setFrameShape(QFrame::NoFrame);
    settingsLayout->addWidget(settingsScroll, 1);
    form = new InstanceSettingsForm;
    settingsScroll->setWidget(form);
    settingsScroll->viewport()->setAutoFillBackground(false);
    form->setAutoFillBackground(false);
    instanceName = new QLineEdit(form);
    instanceName->setAccessibleName(tr("实例名称"));
    instanceName->setObjectName("managementInstanceName");
    instanceName->setPlaceholderText(tr("输入实例名称"));
    auto *nameCard = form->addField(instanceName);
    asVersion = new QCheckBox(tr("版本绑定实例"), nameCard);
    asVersion->setObjectName("managementAsVersion");
    asVersion->setToolTip(tr("勾选后保存在 versions 文件夹，创建后无法更换游戏版本或加载器。默认创建可更换版本的独立实例。"));
    connect(asVersion, &QCheckBox::toggled, this, [nameCard](bool checked) {
        nameCard->setSummary(checked ? tr("游戏版本和加载器固定") : QString{});
    });
    nameCard->row->addWidget(asVersion);

    mmcVersion = new QComboBox(form);
    mmcVersion->setObjectName("managementMmcVersion");
    mmcVersion->setAccessibleName(tr("自定义 MMC 版本"));
    mmcVersion->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    mmcVersion->setMinimumContentsLength(14);
    auto *mmcCard = form->addVersion(mmcVersion);
    mmcCard->row->setStretch(0, 1);
    mmcCard->row->setStretch(1, 2);
    connect(mmcVersion, &QComboBox::currentIndexChanged, this, &InstanceManagementPage::updateMmcSelection);
    minecraftVersion = new QComboBox(form);
    minecraftVersion->setAccessibleName(tr("Minecraft 版本"));
    minecraftVersion->setObjectName("managementMinecraftVersion");
    form->addVersion(minecraftVersion, QStringLiteral("Minecraft"));
    auto *title = new QLabel(tr("模组加载器"), form);
    title->setObjectName("instanceLoaderTitle");
    loaderHint = new QLabel(tr("只读"), form);
    loaderHint->setObjectName("instanceLoaderHint");
    form->header->addWidget(title);
    form->header->addStretch();
    form->header->addWidget(loaderHint);
    for (size_t i = 0; i < loaders.size(); ++i) {
        loaders[i] = new QComboBox(form);
        const auto id = QString::fromLatin1(names[i]);
        loaders[i]->setAccessibleName(id);
        loaders[i]->setObjectName(QStringLiteral("management") + id);
        form->addLoader(loaders[i], id);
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
            updateSettingCards();
        });
    }

    auto *optiFineCard = form->cards[3];
    optiFineOptions = new QWidget(optiFineCard);
    auto *options = new QHBoxLayout(optiFineOptions);
    options->setContentsMargins(0, 0, 0, 0);
    auto *warning = new QLabel(tr("安装时会运行包内的补丁程序。"), optiFineOptions);
    warning->setWordWrap(true);
    chooseOptiFine = new QPushButton(optiFineOptions);
    chooseOptiFine->setObjectName("chooseOptiFineInstaller");
    options->addWidget(warning, 1);
    options->addWidget(chooseOptiFine);
    optiFineCard->layout()->addWidget(optiFineOptions);
    connect(loaders[3], &QComboBox::activated, this, [this] {
        if (optiFineOptions->isVisible())
            settingsScroll->ensureWidgetVisible(chooseOptiFine, 0, 16);
    }, Qt::QueuedConnection);
    connect(chooseOptiFine, &QPushButton::clicked, this, [this] {
        const auto file = QFileDialog::getOpenFileName(this, tr("选择可信的 OptiFine 安装包"), {},
                                                       tr("OptiFine 安装包 (*.jar)"));
        if (file.isEmpty()) return;
        this->installer.optifineInstaller = file;
        const auto name = QFileInfo(file).fileName();
        auto shortName = chooseOptiFine->fontMetrics().elidedText(name, Qt::ElideMiddle, 96);
        chooseOptiFine->setText(tr("更换 %1…").arg(shortName.replace('&', "&&")));
        chooseOptiFine->setAccessibleDescription(name);
        chooseOptiFine->setToolTip(Qt::convertFromPlainText(QDir::toNativeSeparators(file)));
    });

    status = new QLabel(settings);
    status->setObjectName("instanceManagementStatus"); status->setTextFormat(Qt::PlainText); status->setWordWrap(true);
    settingsLayout->addWidget(status);
}

QDir InstanceManagementPage::defaultMinecraftDirectory() { return QDir(QCoreApplication::applicationDirPath() + "/.minecraft"); }
void InstanceManagementPage::showEvent(QShowEvent *event) {
    QWidget::showEvent(event);
    fetchWhenVisible();
}
void InstanceManagementPage::fetchWhenVisible() {
    if (!queried && !busy && isVisible() && tabs->currentWidget() == settings) {
        queried = true;
        fetchManifests();
    }
}
void InstanceManagementPage::setupHome(QWidget *runtime, QWidget *launchPanel) {
    runtimePage = runtime;
    if (launchPanel) {
        sidebarLayout->addWidget(launchPanel);
        tabs->insertTab(0, runtimePage, tr("启动与运行"));
        tabs->setCurrentWidget(runtimePage);
    }
    connect(tabs, &QTabWidget::currentChanged, this, &InstanceManagementPage::fetchWhenVisible);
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
    QSignalBlocker edit(directories->lineEdit());
    directories->clear();
    QSet<QString> seen;
    for (const auto &directory : context.minecraftDirs) {
        const auto path = directory.dotMinecraftDirectory.absolutePath();
        if (!QDir(path).exists() || seen.contains(path)) continue;
        seen.insert(path); directories->addItem(QDir::toNativeSeparators(path), path);
    }
    if (!selected.isEmpty() && !seen.contains(selected))
        directories->addItem(QDir::toNativeSeparators(selected), selected);
    directories->setCurrentIndex(directories->findData(selected));
    updateDirectoryToolTip(directories);
}
void InstanceManagementPage::selectDirectory(const QString &path) {
    if (busy) {
        pendingDirectory = path;
        return;
    }
    pendingDirectory.clear();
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
    } catch (const std::exception &) {
        fail(tr("无法创建或打开游戏目录。请检查路径和写入权限。\n%1")
                 .arg(QDir::toNativeSeparators(directory.absolutePath())));
        return false;
    }
}
void InstanceManagementPage::loadDirectory() {
    if (busy) return;
    delete tree; tree = nullptr;
    minecraft.reset();
    const auto path = directories->currentData().toString();
    if (!path.isEmpty() && QDir(path).exists()) minecraft = DotMinecraft::open(QDir(path), context);
    rebuildTree();
    refreshMmcVersions({});
    refreshVersions();
    syncWatchers();
    if (minecraft && !minecraft->selectedInstance.isEmpty()) editInstance(minecraft->selectedInstance);
    else if (tabs->currentWidget() == runtimePage || (minecraft && tabs->currentWidget() == lifecyclePage))
        resetNewInstance();
    else newInstance();
    emit directoryLoaded();
}
void InstanceManagementPage::rebuildTree() {
    delete tree; tree = nullptr;
    if (!minecraft) return;
    tree = new InstanceTreeWidget(*minecraft, treeHost);
    treeLayout->addWidget(tree);
    tree->show();
    connect(tree, &InstanceTreeWidget::instanceSelected, this, [this](const QString &name) {
        editInstance(name);
        emit treeInstanceSelected(name);
    });
    tree->enableInstanceOperations([this](const QString &path) -> std::expected<void, QString> {
        if (busy || policies->isRunning(QDir(path)) || !policies->activeJob(QDir(path)).isNull())
            return std::unexpected(tr("实例正在运行或执行任务，请等待结束后再试。"));
        return {};
    });
    connect(tree, &InstanceTreeWidget::instanceAboutToMove, this, [this](const QString &path) {
        movingPath = path;
        policies->forget(QDir(path));
        watched.remove(path);
    });
    connect(tree, &InstanceTreeWidget::instanceMoveAborted, this, [this] {
        movingPath.clear();
        syncWatchers();
    });
    connect(tree, &InstanceTreeWidget::instancesChanged, this, [this](const QString &root) {
        movingPath.clear();
        refreshVersions();
        if (!creating) {
            if (minecraft->selectedInstance.isEmpty()) newInstance();
            else editInstance(minecraft->selectedInstance);
        }
        emit instancesChanged(root);
    });
}
void InstanceManagementPage::refreshResources(const QString &gameDirectory) {
    for (auto *page : resourcePages) page->refreshIfCurrent(gameDirectory);
}
void InstanceManagementPage::refreshMods(const QString &gameDirectory) {
    if (minecraft)
        for (const auto &item : std::as_const(minecraft->instances))
            if (item.directory.absolutePath() == gameDirectory)
                mods->setTrustedModReleases(item.directory, item.mods.trustedReleases());
    mods->refreshIfCurrent(gameDirectory);
}
void InstanceManagementPage::refreshInstances(const DotMinecraft &root, const QString &restoredName) {
    if (!minecraft || minecraft->dotMinecraftDirectory != root.dotMinecraftDirectory) return;
    minecraft->instances = root.instances;
    minecraft->versions = root.versions;
    refreshMmcVersions(mmcVersion->currentData().toString());
    updateMmcSelection();
    minecraft->instanceNodes = root.instanceNodes;
    minecraft->modHashIndex = root.modHashIndex;
    if (tree) tree->refresh();
    if (!busy && !creating && !restoredName.isEmpty() && instanceName->text() == restoredName)
        editInstance(restoredName);
}
void InstanceManagementPage::newInstance() {
    if (busy) return;
    tabs->setCurrentWidget(settings);
    resetNewInstance();
}
void InstanceManagementPage::resetNewInstance() {
    clearToolPages();
    creating = true;
    settingsScroll->verticalScrollBar()->setValue(0);
    mods->clearInstance();
    for (auto *page : resourcePages) page->clearInstance();
    editingSpec = {};
    refreshMmcVersions({});
    editingIdentity.reset();
    heading->setText(tr("新建实例"));
    heading->setToolTip({});
    heading->setAccessibleName({});
    instanceName->setReadOnly(false); instanceName->clear();
    asVersion->setVisible(true); asVersion->setChecked(false);
    apply->setText(tr("创建并安装"));
    refreshLoaders(true);
    setBusy(false);
    status->setText(minecraft ? tr("原版无需加载器。更换 Minecraft 版本后，请重新选择加载器。") : tr("请先在右侧选择或新建游戏目录。"));
    emit selectedInstanceChanged({});
}
void InstanceManagementPage::editInstance(const QString &name) {
    if (busy || !minecraft) return;
    for (const auto &instance : std::as_const(minecraft->instances)) {
        if (instance.name() != name) continue;
        clearToolPages();
        creating = false; editingSpec = instance.requiredVersion;
        settingsScroll->verticalScrollBar()->setValue(0);
        const auto identity = directoryIdentity(QFileInfo(instance.directory.path()).filesystemFilePath());
        editingIdentity = identity ? std::optional<FileIdentity>(*identity) : std::nullopt;
        const auto &spec = instance.usingVersion ? instance.usingVersion->spec : editingSpec;
        mods->setInstance(instance.directory, minecraft->modLibrary(), instance.mods, modLoader(spec));
        mods->setTrustedModReleases(instance.directory, instance.mods.trustedReleases());
        for (auto *page : resourcePages) page->setInstance(instance.directory, minecraft->modLibrary());
        resetOptiFineInstaller();
        const auto pattern = tr("管理实例：%1");
        const auto title = pattern.arg(name);
        const auto metrics = heading->fontMetrics();
        heading->setText(pattern.arg(metrics.elidedText(name, Qt::ElideMiddle, 24 * metrics.averageCharWidth())));
        heading->setToolTip(Qt::convertFromPlainText(title));
        heading->setAccessibleName(title);
        instanceName->setText(name); instanceName->setReadOnly(true);
        asVersion->setChecked(instance.versionAsInstance); asVersion->hide();
        apply->setText(tr("保存并安装"));
        refreshMmcVersions(editingSpec.mmcPatchHash);
        refreshVersions();
        { QSignalBlocker block(minecraftVersion); minecraftVersion->setCurrentIndex(minecraftVersion->findData(editingSpec.minecraftVersion)); }
        for (size_t i = 0; i < fields.size(); ++i) { QSignalBlocker block(loaders[i]); loaders[i]->clear(); loaders[i]->addItem(tr("无"), editingSpec.*fields[i]); }
        refreshLoaders(false);
        setBusy(false);
        status->setText(instance.versionAsInstance
            ? tr("这是版本绑定实例。要更换游戏版本或加载器，请新建独立实例。")
            : QString{});
        emit selectedInstanceChanged(instance.directory.path());
        return;
    }
}
void InstanceManagementPage::refreshMmcVersions(const QString &hash) {
    const QSignalBlocker block(mmcVersion);
    mmcVersion->clear();
    mmcVersion->addItem(tr("普通版本"), QString{});
    QHash<QString, QList<int>> variants;
    if (minecraft) for (const auto &version : std::as_const(minecraft->versions)) {
        const auto &spec = version.spec;
        if (!version.canUseForIndependentInstance() || spec.mmcPatchHash.isEmpty() ||
            mmcVersion->findData(spec.mmcPatchHash) >= 0) continue;
        QStringList parts{spec.minecraftVersion};
        for (size_t i = 0; i < fields.size(); ++i)
            if (!(spec.*fields[i]).isEmpty()) parts << QString::fromLatin1(names[i]) + ' ' + spec.*fields[i];
        const auto label = parts.join(" · ");
        variants[label].append(mmcVersion->count());
        mmcVersion->addItem(label, spec.mmcPatchHash);
    }
    for (const auto &indices : std::as_const(variants)) {
        if (indices.size() < 2) continue;
        for (int i : indices)
            mmcVersion->setItemText(i, mmcVersion->itemData(i).toString().left(8) + " · " + mmcVersion->itemText(i));
    }
    if (!hash.isEmpty() && mmcVersion->findData(hash) < 0)
        mmcVersion->addItem(tr("缺失或损坏 · %1").arg(hash.left(12)), hash);
    mmcVersion->setCurrentIndex(mmcVersion->findData(hash));
    mmcVersion->view()->setMinimumWidth(mmcVersion->view()->sizeHintForColumn(0) + 36);
}

void InstanceManagementPage::updateMmcSelection() {
    const bool custom = mmcVersion->currentIndex() > 0;
    const bool editable = creating || !asVersion->isChecked();
    if (custom && creating) asVersion->setChecked(false);
    asVersion->setEnabled(!custom);
    mmcVersion->setEnabled(editable && mmcVersion->count() > 1);
    mmcVersion->setToolTip(mmcVersion->count() == 1 ? tr("普通版本（暂无自定义 MMC 版本）")
                                                     : Qt::convertFromPlainText(mmcVersion->currentText()));
    static_cast<InstanceSettingCard *>(mmcVersion->parentWidget())->setSummary(
        custom ? mmcVersion->currentData().toString().left(12) : QString{}, custom);
    minecraftVersion->setEnabled(editable && !custom);
    const auto spec = selectedSpec();
    const bool missing = custom && spec.minecraftVersion.isEmpty();
    apply->setEnabled(!busy && minecraft.has_value() && editable && !missing);
    if (custom) {
        QSignalBlocker block(minecraftVersion);
        minecraftVersion->setCurrentIndex(minecraftVersion->findData(spec.minecraftVersion));
        refreshLoaders(true);
        for (size_t i = 0; i < fields.size(); ++i) {
            QSignalBlocker lock(loaders[i]);
            loaders[i]->setCurrentIndex(loaders[i]->findData(spec.*fields[i]));
        }
        updateSettingCards();
    } else refreshLoaders(false);
}

void InstanceManagementPage::refreshVersions() {
    const auto selected = minecraftVersion->currentData().toString();
    QSignalBlocker block(minecraftVersion);
    minecraftVersion->setPlaceholderText({});
    minecraftVersion->clear();
    QSet<QString> seen;
    auto append = [&](const QString &id) { if (!id.isEmpty() && !seen.contains(id)) { seen.insert(id); minecraftVersion->addItem(id, id); } };
    for (const auto *list : {&installer.release, &installer.snapshot, &installer.old_beta, &installer.old_alpha})
        for (const auto &version : *list) append(version.id);
    if (minecraft) for (const auto &version : minecraft->versions) append(version.spec.minecraftVersion);
    append(editingSpec.minecraftVersion);
    const auto index = minecraftVersion->findData(selected);
    if (index >= 0) minecraftVersion->setCurrentIndex(index);
    if (!minecraftVersion->count()) minecraftVersion->setPlaceholderText(tr("请刷新版本列表"));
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
        loaders[i]->setEnabled(!busy && mmcVersion->currentIndex() <= 0 && (creating || !asVersion->isChecked()) && !available.isEmpty());
    }
    if (reset || installer.optifineInstaller.isEmpty()) resetOptiFineInstaller();
    updateSettingCards();
}
void InstanceManagementPage::updateSettingCards() {
    const bool readOnly = mmcVersion->currentIndex() > 0 || (!creating && asVersion->isChecked());
    loaderHint->setVisible(readOnly);
    minecraftVersion->setToolTip(minecraftVersion->currentText().isEmpty() ? QString{} :
                                 Qt::convertFromPlainText(minecraftVersion->currentText()));
    for (size_t i = 0; i < loaders.size(); ++i) {
        auto *combo = loaders[i];
        const bool selected = !combo->currentData().toString().isEmpty();
        const int count = combo->count() - 1;
        QString summary;
        if (selected) summary = tr("已选择");
        else if (readOnly) summary = tr("未使用");
        else if (minecraftVersion->currentIndex() < 0) summary = tr("请先选择游戏版本");
        else if (count > 0) summary = tr("%1 个可选版本").arg(count);
        else summary = tr("暂无可用版本");
        form->cards[i]->setSummary(summary, selected);
        combo->setToolTip(selected ? Qt::convertFromPlainText(combo->currentText()) : QString{});
    }
    optiFineOptions->setVisible(!readOnly && !loaders[3]->currentData().toString().isEmpty());
}
void InstanceManagementPage::resetOptiFineInstaller() {
    installer.optifineInstaller.clear();
    chooseOptiFine->setText(tr("选择 OptiFine 安装包…"));
    chooseOptiFine->setAccessibleDescription({});
    chooseOptiFine->setToolTip({});
}
VersionSpec InstanceManagementPage::selectedSpec() const {
    if (mmcVersion->currentIndex() > 0) {
        if (minecraft) for (const auto &version : std::as_const(minecraft->versions))
            if (version.canUseForIndependentInstance() && version.spec.mmcPatchHash == mmcVersion->currentData().toString()) {
                auto spec = version.spec;
                spec.managed = false;
                return spec;
            }
        return {};
    }
    VersionSpec spec;
    spec.minecraftVersion = minecraftVersion->currentData().toString();
    for (size_t i = 0; i < fields.size(); ++i) spec.*fields[i] = loaders[i]->currentData().toString();
    return spec;
}
void InstanceManagementPage::setBusy(bool value, QWidget *activeTool) {
    const bool changed = busy != value;
    busy = value;
    const bool editable = creating || !asVersion->isChecked();
    directoryControls->setEnabled(!busy);
    treeHost->setEnabled(!busy);
    newButton->setEnabled(!busy && minecraft.has_value());
    importButton->setEnabled(!busy && minecraft.has_value());
    form->setEnabled(!busy && minecraft.has_value());
    minecraftVersion->setEnabled(editable);
    apply->setVisible(editable);
    apply->setEnabled(!busy && minecraft.has_value() && editable);
    refresh->setEnabled(!busy);
    const bool selected = !busy && !creating && minecraft.has_value();
    syncButton->setEnabled(selected);
    automationButton->setEnabled(selected);
    // 任务中保留操作页，方便查看进度或取消迁移。
    tabs->setTabEnabled(tabs->indexOf(lifecyclePage), activeTool == lifecyclePage || (!busy && minecraft));
    tabs->setTabEnabled(tabs->indexOf(migrationPage), activeTool == migrationPage || (selected && !asVersion->isChecked()));
    if (resourceTabs != tabs) {
        resourceTabs->setEnabled(selected);
    } else {
        tabs->setTabEnabled(tabs->indexOf(mods), selected);
        for (auto *page : resourcePages) tabs->setTabEnabled(tabs->indexOf(page), selected);
    }
    if (!busy) updateMmcSelection();
    if (changed) {
        fetchWhenVisible();
        emit busyChanged();
    }
    if (changed && !busy && !pendingDirectory.isEmpty()) {
        // 当前完成回调可能还在刷新旧目录。只在回到事件循环且没有更新请求时切换。
        QTimer::singleShot(0, this, [this, path = pendingDirectory] {
            if (!busy && path == pendingDirectory) selectDirectory(path);
        });
    }
}
void InstanceManagementPage::fail(const QString &message) { status->setText(message); }
void InstanceManagementPage::openInstanceSync() {
    if (busy || creating || !minecraft) return;
    for (const auto &item : std::as_const(minecraft->instances)) {
        if (item.name() != instanceName->text()) continue;
        const auto &spec = item.versionAsInstance && item.usingVersion ? item.usingVersion->spec : item.requiredVersion;
        zml::storage::SyncTarget target{minecraft->dotMinecraftDirectory, item.directory, spec,
                                        minecraft->modHashIndex, item.mods};
        auto *dialog = new InstanceSyncDialog(context.storageAccounts(), std::move(target), this);
        if (const auto reserved = policies->reserveManualSync(*dialog); !reserved) {
            delete dialog;
            return fail(reserved.error());
        }
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        setBusy(true);
        connect(dialog, &QDialog::finished, this, [this, dialog, game = item.directory.absolutePath()](int result) {
            setBusy(false);
            refreshMods(game);
            refreshResources(game);
            const auto requested = dialog->requestedVersion();
            if (result == QDialog::Accepted && requested) prefillVersion(QDir(game), *requested);
            emit storageContextChanged();
        });
        dialog->open();
        return;
    }
}
void InstanceManagementPage::prefillVersion(const QDir &game, const VersionSpec &spec) {
    if (!minecraft || creating || asVersion->isChecked()) return;
    for (const auto &item : std::as_const(minecraft->instances)) {
        if (item.name() != instanceName->text() || item.directory.absolutePath() != game.absolutePath() ||
            item.versionAsInstance) continue;
        // 仅用户从手动同步界面请求时预填，安装和保存仍须另行确认。
        editingSpec = spec;
        refreshMmcVersions(spec.mmcPatchHash);
        resetOptiFineInstaller();
        refreshVersions();
        const QSignalBlocker block(minecraftVersion);
        minecraftVersion->setCurrentIndex(minecraftVersion->findData(editingSpec.minecraftVersion));
        refreshLoaders(false);
        for (size_t i = 0; i < fields.size(); ++i) {
            const QSignalBlocker loaderBlock(loaders[i]);
            loaders[i]->setCurrentIndex(loaders[i]->findData(editingSpec.*fields[i]));
        }
        refreshLoaders(false);
        status->setText(tr("已从云端清单填入版本，尚未保存。请核对后点击“保存并安装”。"));
        return;
    }
}
void InstanceManagementPage::clearToolPages() {
    // 禁用标签可能同步切换到另一页。先移除旧实例的预览和恢复记录，避免刷新到旧目标。
    for (auto *page : {lifecyclePage, migrationPage})
        if (auto *old = page->takeWidget()) old->deleteLater();
}

void InstanceManagementPage::showCurrentTool() {
    if (busy || !minecraft) return;
    if (tabs->currentWidget() == lifecyclePage) {
        if (auto *panel = qobject_cast<InstanceLifecycleDialog *>(lifecyclePage->widget()))
            panel->refreshCurrentTab();
        else
            setupLifecyclePage();
    }
    if (tabs->currentWidget() == migrationPage && !migrationPage->widget() && !creating)
        setupMigrationPage();
}

void InstanceManagementPage::setupLifecyclePage() {
    const auto path = selectedInstanceDirectory();
    const auto game = path.isEmpty() ? std::nullopt : std::optional<QDir>(path);
    auto *panel = new InstanceLifecycleDialog(minecraft->dotMinecraftDirectory, game, lifecyclePage);
    panel->embedIn(lifecyclePage);
    connect(panel, &InstanceLifecycleDialog::busyChanged, this, [this](bool value) {
        setBusy(value, value ? lifecyclePage : nullptr);
    });
    connect(panel, &InstanceLifecycleDialog::contentsChanged, this, [this, path] {
        if (!path.isEmpty()) refreshResources(path);
        emit storageContextChanged();
    });
    connect(panel, &QDialog::accepted, this, [this, panel] {
        const auto name = panel->publishedInstance();
        const auto message = panel->completionMessage();
        tabs->setCurrentWidget(settings);
        auto updated = DotMinecraft::open(minecraft->dotMinecraftDirectory, context);
        if (!updated) {
            lifecyclePage->takeWidget()->deleteLater();
            fail(tr("文件已保存，无法重新打开游戏目录。"));
            emit storageContextChanged();
            return;
        }
        const auto selected = updated->selectInstance(name);
        const auto saved = context.rememberGameDirectory(*updated);
        delete tree; tree = nullptr;
        minecraft = std::move(updated);
        rebuildTree();
        editInstance(name);
        if (!selected) fail(tr("文件已保存，无法选中实例：%1").arg(selected.error()));
        else if (!saved) fail(tr("文件已保存，无法更新目录列表：%1").arg(saved.error()));
        else status->setText(message);
        emit instancesChanged(minecraft->dotMinecraftDirectory.absolutePath());
        emit storageContextChanged();
    });
}
bool InstanceManagementPage::availableName(const QString &name) const {
    if (!safeName(name)) return false;
    for (const auto &node : std::as_const(minecraft->instanceNodes))
        if (node.parent == name || node.child == name) return false;
    for (const auto &instance : std::as_const(minecraft->instances))
        if (instance.name() == name) return false;
    for (const auto *folder : {"instances/", "versions/"}) {
        const QFileInfo entry(minecraft->dotMinecraftDirectory.filePath(folder + name));
        if (entry.exists() || entry.isSymLink() || entry.isJunction()) return false;
    }
    return true;
}

QString InstanceManagementPage::importNameError(const QString &name) const {
    if (name.isEmpty()) return tr("请输入新实例名称。");
    if (name.toUtf8().size() > 255) return tr("名称过长，请缩短至 255 个 UTF-8 字节以内。");
    if (name.startsWith('.') || name.endsWith('.')) return tr("实例名称不能以点开头或结尾。");
    if (!name.isValidUtf16() || name.contains(invalidImportCharacters))
        return tr("名称不能包含 \\ / : * ? \" < > | 或控制字符。");
    if (!ResourceZip::validName(name)) return tr("这是系统保留名称，请换个名称。");
    if (!availableName(name)) return tr("名称已被实例、版本或分组使用，请换个名称。");
    return {};
}

void InstanceManagementPage::importOnlineModpack(const QString &sourceId, const ModFile &file) {
    if (busy || !minecraft) return;
    tabs->setCurrentWidget(settings);
    setBusy(true);
    status->setText(tr("正在下载并校验整合包 %1…").arg(file.fileName));
    (void)downloadModpackArchive(installer.downloads(), sourceId, file, [this](DownloadTaskPtr task) {
        emit taskAdded(task);
    }).then(this, [this, name = file.fileName](ArchiveDownload archive) {
        if (!archive) { setBusy(false); fail(archive.error()); return; }
        const auto path = (*archive)->filePath(name);
        readModpack(path, {}, std::move(*archive));
    });
}

void InstanceManagementPage::importModpack(const QString &path, const QString &requestedName) {
    if (busy || !minecraft) return;
    tabs->setCurrentWidget(settings);
    setBusy(true);
    status->setText(tr("正在识别整合包格式…"));
    (void)QtConcurrent::run([path] { return zml::lifecycle::isInstanceImport(path); })
        .then(this, [this, path, requestedName](zml::lifecycle::Result<bool> instance) {
            if (instance && !*instance) {
                readModpack(path, requestedName);
                return;
            }
            setBusy(false);
            if (!instance) { fail(instance.error()); return; }
            status->clear();
            const QFileInfo file(path);
            const auto source = file.isFile() && file.fileName() == "mmc-pack.json" ? file.absolutePath() : path;
            tabs->setCurrentWidget(lifecyclePage);
            if (!lifecyclePage->widget()) setupLifecyclePage();
            auto *panel = qobject_cast<InstanceLifecycleDialog *>(lifecyclePage->widget());
            panel->importInstance(source, requestedName);
        });
}

void InstanceManagementPage::readModpack(const QString &path, const QString &requestedName,
                                         std::shared_ptr<QTemporaryDir> archive) {
    status->setText(tr("正在读取整合包…"));
    (void)QtConcurrent::run([path, root = minecraft->dotMinecraftDirectory,
                             archive = std::move(archive)]() -> std::expected<PackImport, QString> {
        auto result = PackImport::open(path, root);
        if (archive && result && result->isCurseForge() != path.endsWith(".zip", Qt::CaseInsensitive))
            return std::unexpected(tr("整合包清单与下载来源不符。"));
        return result;
    }).then(this, [this, requestedName, path](std::expected<PackImport, QString> result) {
        if (!result) { setBusy(false); fail(result.error()); return; }
        auto job = std::make_shared<PackImport>(std::move(*result));
        QString name = requestedName.trimmed();
        bool includeOptional = false;
        if (requestedName.isEmpty()) {
            QDialog dialog(this);
            dialog.setWindowTitle(tr("导入整合包"));
            auto *layout = new QVBoxLayout(&dialog);
            auto *info = new QLabel(tr("%1 · Minecraft %2\n游戏会运行包内的模组和脚本。请只导入来源可信的整合包。")
                                        .arg(job->taskName(), job->pack->spec.minecraftVersion), &dialog);
            info->setTextFormat(Qt::PlainText);
            layout->addWidget(info);
            auto *directory = new QLabel(tr("游戏目录：%1").arg(QDir::toNativeSeparators(currentMinecraftDirectory())), &dialog);
            directory->setTextFormat(Qt::PlainText);
            directory->setWordWrap(true);
            layout->addWidget(directory);
            if (job->isCurseForge() && path.endsWith(".json", Qt::CaseInsensitive))
                layout->addWidget(new QLabel(tr("只导入清单中列出的文件。要同时导入随包提供的配置等文件，请选择完整的 ZIP 包。"), &dialog));
            QCheckBox *optional = nullptr;
            if (const auto count = job->optionalCount()) {
                optional = new QCheckBox(tr("同时安装 %1 个可选文件").arg(count), &dialog);
                layout->addWidget(optional);
            } else if (!job->isCurseForge()) {
                layout->addWidget(new QLabel(tr("包含客户端可选文件，跳过服务端专用文件。"), &dialog));
            }
            auto *label = new QLabel(tr("新实例名称"), &dialog);
            layout->addWidget(label);
            auto *input = new QLineEdit(suggestedImportName(job->pack->name), &dialog);
            input->setObjectName("importPackInstanceName");
            label->setBuddy(input);
            layout->addWidget(input);
            auto *error = new QLabel(&dialog);
            error->setObjectName("importPackNameError");
            error->setTextFormat(Qt::PlainText);
            error->setWordWrap(true);
            layout->addWidget(error);
            auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
            auto *confirm = buttons->button(QDialogButtonBox::Ok);
            confirm->setText(tr("导入整合包"));
            confirm->setProperty("primary", true);
            buttons->button(QDialogButtonBox::Cancel)->setText(tr("取消"));
            layout->addWidget(buttons);
            const auto validate = [this, input, error, confirm] {
                const auto message = importNameError(input->text().trimmed());
                error->setText(message);
                error->setVisible(!message.isEmpty());
                input->setAccessibleDescription(message);
                confirm->setEnabled(message.isEmpty());
                return message.isEmpty();
            };
            connect(input, &QLineEdit::textChanged, &dialog, validate);
            connect(buttons, &QDialogButtonBox::accepted, &dialog, [&dialog, validate] {
                // 编辑期间磁盘上可能新建了同名目录，保留弹窗和已解包的文件以便改名。
                if (validate()) dialog.accept();
            });
            connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
            validate();
            input->setFocus();
            if (dialog.exec() != QDialog::Accepted) {
                setBusy(false); status->setText(tr("已取消导入。")); return;
            }
            name = input->text().trimmed();
            includeOptional = optional && optional->isChecked();
            if (job->needsApi(includeOptional) && !CurseForgeSource::available())
                configureCurseForge(this);
        }
        if (const auto error = importNameError(name); !error.isEmpty()) { setBusy(false); fail(error); return; }
        if (installer.isInstalling()) { setBusy(false); fail(tr("其他安装任务正在进行，请稍后重试。")); return; }
        if (!job->isCurseForge()) { downloadPack(job, name); return; }
        status->setText(tr("正在检查 CurseForge 文件和下载权限…"));
        (void)QtConcurrent::run([job, library = minecraft->modLibrary(), includeOptional] {
            return job->prepare(library, includeOptional);
        }).then(this, [this, job, name](std::expected<void, QString> ready) {
            if (!ready) { setBusy(false); fail(ready.error()); return; }
            downloadPack(job, name);
        });
    });
}

void InstanceManagementPage::downloadPack(const std::shared_ptr<PackImport> &job, const QString &name) {
    if (installer.isInstalling()) { setBusy(false); fail(tr("其他安装任务正在进行，请稍后重试。")); return; }
    auto *receiver = new QObject(this);
    connect(&installer, &GameInstaller::installationFailed, receiver,
            [this, receiver, job](const QString &id, const QString &error) {
        if (id != job->taskName()) return;
        disconnect(&installer, nullptr, receiver, nullptr);
        receiver->deleteLater();
        setBusy(false);
        fail(error);
    });
    connect(&installer, &GameInstaller::installationFinished, receiver,
            [this, receiver, job, name](const QString &id) {
        if (id != job->taskName()) return;
        disconnect(&installer, nullptr, receiver, nullptr);
        receiver->deleteLater();
        auto publish = [this, job, name](std::expected<void, QString> ready) {
            if (!ready) { setBusy(false); fail(ready.error()); return; }
            setBusy(false);
            installAndStore(name, job->pack->spec, false, true, job->pack);
        };
        if (!job->isCurseForge()) { publish({}); return; }
        status->setText(tr("正在安装 CurseForge 文件…"));
        (void)QtConcurrent::run([job, library = minecraft->modLibrary()] {
            return job->linkFiles(library);
        }).then(this, std::move(publish));
    });
    installer.downloadModpack(*minecraft, job->pack);
}

void InstanceManagementPage::applyChanges() {
    if (busy || !minecraft) return;
    if (!creating && asVersion->isChecked()) return;
    const auto name = instanceName->text().trimmed();
    const auto spec = selectedSpec();
    if (mmcVersion->currentIndex() > 0 && spec.mmcPatchHash.isEmpty()) {
        fail(tr("自定义 MMC 版本缺失或损坏，请重新导入原包。")); return;
    }
    if (!safeName(name) || spec.minecraftVersion.isEmpty()) { fail(tr("请填写有效名称并选择 Minecraft 版本。")); return; }
    if (creating && !availableName(name)) {
        fail(tr("名称已被实例、版本或分组使用，请换个名称。")); return;
    }
    installAndStore(name, spec, asVersion->isChecked(), creating);
}
void InstanceManagementPage::commitInstance(const QString &name, const VersionSpec &spec, bool versionMode, bool create, const Version &dependency, const std::shared_ptr<Modpack> &pack,
                                            InstanceModLock::Ptr held) {
    if (!minecraft) return;
    if (!create) {
        const QDir game(minecraft->dotMinecraftDirectory.filePath("instances/" + name));
        const auto id = directoryIdentity(QFileInfo(game.absolutePath()).filesystemFilePath());
        if (!editingIdentity || !id || *editingIdentity != *id) {
            setBusy(false);
            return fail(tr("实例目录已被替换，请重新加载后再保存。"));
        }
        if (!held) {
            const auto reserved = InstanceModLock::acquire(game);
            if (!reserved) { setBusy(false); return fail(reserved.error()); }
            held = *reserved;
            const auto policy = policies->policy(game);
            if (!policy) { setBusy(false); return fail(policy.error()); }
            if (policy->beforeUpdate) {
                setBusy(true);
                status->setText(tr("正在为版本变更创建配置修订版…"));
                (void)QtConcurrent::run([protect = policies->changeGuards().update, game, held] {
                    return protect(game, held, {});
                }).then(this, [this, name, spec, versionMode, dependency, pack, held](std::expected<void, QString> result) {
                    if (!result) { setBusy(false); return fail(result.error()); }
                    commitInstance(name, spec, versionMode, false, dependency, pack, held);
                });
                return;
            }
        }
    }
    auto saved = minecraft->storeInstance(name, spec, versionMode, dependency, create, pack ? pack->game.path() : QString{},
                                          pack && pack->updateManifest.value("source") == "modrinth"
                                              ? pack->updateManifest : QJsonObject{}, std::move(held));
    if (!saved) { setBusy(false); fail(saved.error()); return; }
    const auto selected = minecraft->selectInstance(name);
    // 保存实例关联时保留该目录最近保存的运行方式。
    for (const auto &registered : std::as_const(context.minecraftDirs))
        if (registered.dotMinecraftDirectory.canonicalPath() == minecraft->dotMinecraftDirectory.canonicalPath()) {
            minecraft->launchMode = registered.launchMode;
            break;
        }
    const auto registered = context.rememberGameDirectory(*minecraft);
    auto finish = [this, name, selected, registered](std::expected<void, QString> result) {
        setBusy(false);
        rebuildTree();
        editInstance(name);
        if (!selected) fail(selected.error());
        else if (!registered) fail(registered.error());
        else if (!result) fail(tr("实例已导入，模组来源记录未保存：%1").arg(result.error()));
        else status->setText(tr("已保存：%1").arg(name));
        emit instancesChanged(minecraft->dotMinecraftDirectory.absolutePath());
    };
    if (pack && pack->updateManifest.value("source") == "curseforge") {
        for (const auto &instance : std::as_const(minecraft->instances)) {
            if (instance.name() != name) continue;
            setBusy(true);
            status->setText(tr("正在保存模组信息…"));
            for (const auto &record : std::as_const(pack->verifiedMods))
                for (const auto &release : record.releases)
                    instance.mods.rememberRelease(record.project.ref, release);
            (void)QtConcurrent::run(&PackImport::recordOrigins, instance.directory, pack->updateManifest,
                                    instance.mods, minecraft->modLibrary()).then(this, std::move(finish));
            return;
        }
    }
    finish({});
}
void InstanceManagementPage::installAndStore(const QString &name, const VersionSpec &spec, bool versionMode, bool create, std::shared_ptr<Modpack> pack) {
    if (installer.isInstalling()) { fail(tr("安装器正在执行其他任务，请稍后重试。")); return; }
    for (const auto &version : std::as_const(minecraft->versions))
        if (version.canUseForIndependentInstance() && sameSpec(spec, version.spec)) { commitInstance(name, spec, versionMode, create, version, pack); return; }
    setBusy(true);
    status->setText(tr("正在检查本机是否已安装所选版本…"));
    auto *job = new ManagedInstall(installer, *minecraft, spec, this);
    if (!create && editingIdentity) {
        const QDir game(minecraft->dotMinecraftDirectory.filePath("instances/" + name));
        if (directoryIdentity(game.filesystemAbsolutePath()) == *editingIdentity) {
            if (auto added = zml::downloads::forInstance(installer.downloads(), game))
                connect(job, &ManagedInstall::taskAdded, job, std::move(added));
        }
    }
    connect(job, &ManagedInstall::installing, status, &QLabel::setText);
    connect(job, &ManagedInstall::failed, this, [this](const QString &error, const QString &path) {
        setBusy(false);
        fail(path.isEmpty() ? error : error + '\n' + path);
    });
    connect(job, &ManagedInstall::succeeded, this,
            [this, name, spec, versionMode, create, pack](const Version &version) {
        commitInstance(name, spec, versionMode, create, version, pack);
    });
    job->start(name);
}
