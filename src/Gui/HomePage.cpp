#include "Gui/HomePage.hpp"
#include "Download/DownloadManager.hpp"
#include "InstallVersion/GameInstaller.hpp"
#include "Gui/InstanceTreeWidget.hpp"
#include "Gui/DownloadListWidget.hpp"
#include "Gui/GameLogWidget.hpp"
#include "Gui/RuntimeMonitorWidget.hpp"
#include "Gui/LauncherSettingsDialog.hpp"
#include "Gui/LaunchModeSelector.hpp"
#include "Gui/JvmArgumentsDialog.hpp"
#include "Gui/ServerDialog.hpp"
#include "Gui/LaunchDiagnosticsDialog.hpp"
#include <QDialog>
#include <QStackedWidget>
#include <QTabBar>

#include <QComboBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QVBoxLayout>
#include <algorithm>
#include <limits>

namespace {
QLabel *plainLabel(QWidget *parent, const QString &name = {}) {
    auto *label = new QLabel(parent);
    label->setObjectName(name);
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    return label;
}
}

HomePage::HomePage(AppContext &context, DownloadManager &downloads, QWidget *parent)
    : QWidget(parent), context(context), downloads(downloads),
      controller(new OfflineLaunchController(context, this)),
      authSession(new MinecraftAuthSession(this)) {
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(16, 16, 16, 16);
    layout->setSpacing(16);
    auto *sidebar = new QWidget(this);
    sidebar->setObjectName("homeSidebar");
    sidebar->setMinimumWidth(300);
    sidebar->setMaximumWidth(420);
    auto *left = new QVBoxLayout(sidebar);
    left->setContentsMargins(0, 0, 0, 0);
    auto *title = plainLabel(sidebar);
    title->setText(tr("游戏实例"));
    auto titleFont = title->font();
    titleFont.setPointSize(titleFont.pointSize() + 3);
    titleFont.setBold(true);
    title->setFont(titleFont);
    left->addWidget(title);
    directoryControls = new QWidget(sidebar);
    left->addWidget(directoryControls);
    treeContainer = new QWidget(sidebar);
    treeContainer->setObjectName("homeInstancePanel");
    treeLayout = new QVBoxLayout(treeContainer);
    treeLayout->setContentsMargins(0, 0, 0, 0);
    left->addWidget(treeContainer, 1);
    layout->addWidget(sidebar, 1);

    auto *right = new QWidget(this);
    right->setObjectName("homeContent");
    auto *rightLayout = new QVBoxLayout(right);
    rightLayout->setContentsMargins(0, 0, 0, 0);
    auto *stack = new QStackedWidget(right);
    stack->setObjectName("homeStack");
    auto *tabs = new QTabBar(right);
    tabs->setObjectName("homeTabs");
    tabs->setShape(QTabBar::RoundedSouth);
    tabs->setExpanding(false);
    tabs->setDrawBase(false);
    downloadList = new DownloadListWidget(&downloads, right);
    downloadList->setObjectName("homeDownloads");
    contentTabs.createTab(tr("下载管理"), downloadList);
    logs = new GameLogWidget(right);
    logs->setObjectName("homeGameLog");
    contentTabs.createTab(tr("游戏日志"), logs);
    contentTabs.createTab(tr("运行监控"), new RuntimeMonitorWidget(*controller, right));
    contentTabs.setupTabView(tabs, stack);
    rightLayout->addWidget(stack, 1);
    auto *tools = new QHBoxLayout;
    tools->addWidget(tabs);
    tools->addStretch();
    auto *servers = new QPushButton(tr("服务器"), right);
    servers->setObjectName("openServers");
    tools->addWidget(servers);
    connect(servers, &QPushButton::clicked, this, &HomePage::openServers);
    auto *diagnostics = new QPushButton(tr("启动诊断"), right);
    diagnostics->setObjectName("openDiagnostics");
    tools->addWidget(diagnostics);
    connect(diagnostics, &QPushButton::clicked, this, &HomePage::openDiagnostics);
    rightLayout->addLayout(tools);
    layout->addWidget(right, 2);

    settingsDialog = new QDialog(this);
    settingsDialog->setObjectName("launchSettingsDialog");
    settingsDialog->setWindowTitle(tr("启动设置"));
    settingsDialog->resize(700, 600);
    auto *settingsLayout = new QVBoxLayout(settingsDialog);
    settings = new QWidget(settingsDialog);
    settingsLayout->addWidget(settings);
    auto *form = new QFormLayout(settings);
    form->setContentsMargins(0, 4, 0, 4);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    auto *directoryRow = new QHBoxLayout(directoryControls);
    directoryRow->setContentsMargins(0, 0, 0, 0);
    gameRoot = new QLineEdit(directoryControls);
    gameRoot->setObjectName("gameDirectory");
    gameRoot->setPlaceholderText(tr("包含 versions、libraries、assets 的 .minecraft 目录"));
    auto *browse = new QPushButton(tr("浏览…"), directoryControls);
    auto *load = new QPushButton(tr("加载"), directoryControls);
    load->setObjectName("loadGameDirectory");
    directoryRow->addWidget(gameRoot, 1);
    directoryRow->addWidget(browse);
    directoryRow->addWidget(load);
    versions = new QComboBox(settings);
    versions->setObjectName("versionSelector");
    form->addRow(tr("游戏版本"), versions);
    workingDirectory = plainLabel(settings, "gameWorkingDirectory");
    workingDirectory->setTextInteractionFlags(Qt::TextSelectableByMouse);
    form->addRow(tr("运行目录"), workingDirectory);
    auto *onlineAccountControls = new QWidget(settings);
    auto *onlineLayout = new QVBoxLayout(onlineAccountControls);
    onlineLayout->setContentsMargins(0, 0, 0, 0);
    auto *onlineRow = new QHBoxLayout;
    onlineRow->setContentsMargins(0, 0, 0, 0);
    onlineAccounts = new QComboBox(onlineAccountControls);
    onlineAccounts->setObjectName("onlineAccountSelector");
    signInOnline = new QPushButton(tr("登录微软账号"), onlineAccountControls);
    signInOnline->setObjectName("signInMicrosoft");
    refreshOnline = new QPushButton(tr("刷新令牌"), onlineAccountControls);
    refreshOnline->setObjectName("refreshMicrosoft");
    removeOnline = new QPushButton(tr("移除"), onlineAccountControls);
    removeOnline->setObjectName("removeMicrosoft");
    onlineRow->addWidget(onlineAccounts, 1);
    onlineRow->addWidget(signInOnline);
    onlineRow->addWidget(refreshOnline);
    onlineRow->addWidget(removeOnline);
    onlineLayout->addLayout(onlineRow);
    authStatus = plainLabel(onlineAccountControls, "microsoftAuthStatus");
    authStatus->setText(tr("使用微软正版账号登录以验证 Minecraft: Java Edition 所有权。"));
    onlineLayout->addWidget(authStatus);
    form->addRow(tr("微软账号"), onlineAccountControls);

    uuid = plainLabel(settings, "playerUuid");
    uuid->setTextInteractionFlags(Qt::TextSelectableByMouse);
    form->addRow(tr("玩家 UUID"), uuid);
    auto *javaRow = new QHBoxLayout;
    java = new QComboBox(settings);
    java->setObjectName("javaSelector");
    java->setEditable(true);
    java->setInsertPolicy(QComboBox::NoInsert);
    java->lineEdit()->setPlaceholderText(tr("留空或选择自动匹配，或输入 Java 安装目录"));
    auto *browseJava = new QPushButton(tr("浏览…"), settings);
    browseJava->setObjectName("browseJava");
    auto *scan = new QPushButton(tr("扫描 Java"), settings);
    scan->setObjectName("scanJava");
    javaRow->addWidget(java, 1);
    javaRow->addWidget(browseJava);
    javaRow->addWidget(scan);
    form->addRow(tr("Java"), javaRow);
    javaAutoHint = plainLabel(settings, "javaAutoHint");
    form->addRow(QString{}, javaAutoHint);
    editArguments = new QPushButton(tr("编辑内存、垃圾收集器和 JVM 参数…"), settings);
    editArguments->setObjectName("editJvmArguments");
    form->addRow(tr("实例参数"), editArguments);
    connect(editArguments, &QPushButton::clicked, this, &HomePage::editJvmArguments);
    backend = new QComboBox(settings);
    backend->setObjectName("backendSelector");
    populateLaunchModes(backend);
    form->addRow(tr("运行方式"), backend);
    backendNote = plainLabel(settings, "backendNote");
    form->addRow(QString{}, backendNote);
    settingsStatus = plainLabel(settingsDialog, "launchSettingsStatus");
    settingsLayout->addWidget(settingsStatus);
    auto *settingsButtons = new QHBoxLayout;
    cancelLogin = new QPushButton(tr("取消登录"), settingsDialog);
    cancelLogin->setObjectName("cancelMicrosoftLogin");
    settingsButtons->addWidget(cancelLogin);
    connect(cancelLogin, &QPushButton::clicked, this, &HomePage::cancelAuthentication);
    settingsButtons->addStretch();
    auto *settingsClose = new QPushButton(tr("关闭"), settingsDialog);
    saveSettings = new QPushButton(tr("保存启动设置"), settingsDialog);
    saveSettings->setObjectName("saveLaunchSettings");
    settingsButtons->addWidget(settingsClose);
    settingsButtons->addWidget(saveSettings);
    settingsLayout->addLayout(settingsButtons);
    connect(saveSettings, &QPushButton::clicked, this, [this] {
        if (saveLaunchSettings()) settingsStatus->setText(tr("已保存当前实例的 Java、账号和本目录的运行方式。"));
    });
    connect(settingsClose, &QPushButton::clicked, settingsDialog, &QDialog::hide);

    launch = new QPushButton(tr("启动游戏"), sidebar);
    launch->setObjectName("launchGame");
    launch->setMinimumHeight(46);
    launch->setDefault(true);
    left->addWidget(launch);
    auto *actions = new QHBoxLayout;
    auto *configure = new QPushButton(tr("启动设置"), sidebar);
    configure->setObjectName("launchSettings");
    stop = new QPushButton(tr("停止"), sidebar);
    stop->setObjectName("stopGame");
    actions->addWidget(configure);
    openDefaults = new QPushButton(tr("全局设置"), sidebar);
    openDefaults->setObjectName("launcherSettings");
    actions->addWidget(openDefaults);
    connect(openDefaults, &QPushButton::clicked, this, &HomePage::openLauncherSettings);
    actions->addWidget(stop);
    left->addLayout(actions);
    status = plainLabel(sidebar, "launchStatus");
    status->setText(tr("双击选择实例，在启动设置中登录微软账号。"));
    left->addWidget(status);
    error = plainLabel(sidebar, "launchError");
    error->setTextInteractionFlags(Qt::TextSelectableByMouse);
    error->hide();
    left->addWidget(error);

    connect(configure, &QPushButton::clicked, this, [this] {
        settingsStatus->clear();
        settingsDialog->show();
        settingsDialog->raise();
        settingsDialog->activateWindow();
    });


    connect(browse, &QPushButton::clicked, this, [this] {
        const auto path = QFileDialog::getExistingDirectory(this, tr("选择游戏目录"), gameRoot->text());
        if (!path.isEmpty()) { gameRoot->setText(path); loadDirectory(); }
    });
    connect(load, &QPushButton::clicked, this, &HomePage::loadDirectory);
    connect(gameRoot, &QLineEdit::returnPressed, this, &HomePage::loadDirectory);
    connect(gameRoot, &QLineEdit::textChanged, this, &HomePage::updateActions);
    connect(versions, &QComboBox::currentIndexChanged, this, &HomePage::selectVersion);
    connect(onlineAccounts, &QComboBox::currentIndexChanged, this, &HomePage::updatePlayer);
    connect(onlineAccounts, &QComboBox::currentIndexChanged, settingsStatus, &QLabel::clear);
    connect(java, &QComboBox::currentTextChanged, settingsStatus, &QLabel::clear);
    connect(backend, &QComboBox::currentIndexChanged, settingsStatus, &QLabel::clear);
    connect(signInOnline, &QPushButton::clicked, this, &HomePage::signInMicrosoftAccount);
    connect(refreshOnline, &QPushButton::clicked, this, &HomePage::refreshMicrosoftAccount);
    connect(removeOnline, &QPushButton::clicked, this, &HomePage::removeMicrosoftAccount);
    connect(java, &QComboBox::currentTextChanged, this, &HomePage::refreshLaunchOptions);
    connect(browseJava, &QPushButton::clicked, this, [this] {
        const auto path = QFileDialog::getExistingDirectory(this, tr("选择 Java 安装目录"), effectiveJavaSelection());
        if (!path.isEmpty()) java->setEditText(path);
    });
    connect(scan, &QPushButton::clicked, this, [this] { refreshJava(true); });

    connectAuthentication();
    const auto updateBackendNote = [this] {
        const auto mode = LaunchModes::parse(backend->currentData().toString());
        if (!mode)
            backendNote->setText(tr("未知运行方式，请重新选择。"));
        else
            backendNote->setText(*mode == LaunchModes::Backend::Jni
                ? tr("每次启动使用独立的 ZML 宿主进程，游戏退出后可以再次启动。")
                : tr("游戏在独立进程中运行，退出后可以再次启动。"));
        updateActions();
    };
    connect(backend, &QComboBox::currentIndexChanged, this, updateBackendNote);
    updateBackendNote();
    connect(launch, &QPushButton::clicked, this, [this] { launchGame(); });
    connect(stop, &QPushButton::clicked, this, [this] {
        if (authSession->isBusy()) cancelAuthentication();
        else controller->stop();
    });
    connect(controller, &OfflineLaunchController::refreshRequired, this, [this](const QUuid &id) {
        const int index = onlineAccounts->currentIndex();
        if (index < 0 || this->context.OnlineProfiles.at(index).uuid != id ||
            authSession->isBusy() || loadingAccounts || savingAccounts) {
            controller->failRefresh(tr("无法刷新原启动账号，请重新登录后启动。"));
            return;
        }
        auto &account = this->context.OnlineProfiles[index];
        account.invalidateSession();
        refreshOnlineAccounts(id);
        authSession->refresh(account);
        updateActions();
    });
    connect(controller, &OfflineLaunchController::instanceResolved, this, [this](const Instance &resolved) {
        if (!minecraft || !resolved.usingVersion || resolved.minecraftDirectory != minecraft->dotMinecraftDirectory)
            return;
        const auto update = [&](DotMinecraft &root) {
            for (auto &instance : root.instances) {
                if (instance.directory != resolved.directory || instance.requiredVersion != resolved.requiredVersion)
                    continue;
                instance.usingVersion = resolved.usingVersion;
                instance.versionDirectory = resolved.versionDirectory;
                instance.versionError.reset();
                auto cached = std::find_if(root.versions.begin(), root.versions.end(),
                    [&](const Version &version) { return version.directory == resolved.versionDirectory; });
                if (cached == root.versions.end()) root.versions.append(*resolved.usingVersion);
                else *cached = *resolved.usingVersion;
                break;
            }
        };
        update(*minecraft);
        for (auto &root : this->context.minecraftDirs)
            if (root.dotMinecraftDirectory == resolved.minecraftDirectory) update(root);
        updateJavaHint();
    });
    connect(controller, &OfflineLaunchController::sendLog, logs, &GameLogWidget::appendLog);
    connect(controller, &OfflineLaunchController::finished, logs, &GameLogWidget::finish);
    connect(controller, &OfflineLaunchController::finished, this, [this](int code) { lastExit = code; });
    connect(controller, &OfflineLaunchController::statusChanged, status, &QLabel::setText);
    connect(controller, &OfflineLaunchController::failed, this, &HomePage::showError);
    connect(controller, &OfflineLaunchController::phaseChanged, this, [this] { updateActions(); });
    refreshJava(context.settings.scanJavaOnStartup);
    QPointer<HomePage> guard(this);
    context.whenOnlineProfilesReady([guard](bool ok, const QString &err) {
        if (!guard) return;
        guard->loadingAccounts = !ok;
        guard->refreshOnlineAccounts();
        if (!ok && !err.isEmpty())
            guard->authStatus->setText(tr("无法读取微软账号，请检查系统钥匙串后重启启动器。%1").arg(err));
        guard->selectVersion();
    });
    updatePlayer();
    gameRoot->setText(context.initialGameDirectory());
    if (QDir(gameRoot->text()).exists()) loadDirectory();
    else status->setText(tr("请在“全局设置”中创建游戏目录，或浏览并加载已有目录。"));
    updateActions();
}

HomePage::~HomePage() {
    // 安装器先销毁，让下载管理器继续持有尚未结束的下载及其暂存目录。
    delete instanceTree;
    delete installer;
}

void HomePage::reloadDirectory(const QString &path) {
    if (isBusy()) return;
    gameRoot->setText(path);
    loadDirectory();
}
void HomePage::addDownloadTask(DownloadTaskPtr task) { downloadList->addTask(task); }

void HomePage::openLauncherSettings() {
    if (isBusy()) return;
    if (launcherSettings) {
        launcherSettings->raise();
        launcherSettings->activateWindow();
        return;
    }
    auto *dialog = new LauncherSettingsDialog(context, this);
    launcherSettings = dialog;
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    connect(dialog, &LauncherSettingsDialog::loginRequested, this, [this] {
        if (authSession->isBusy()) cancelAuthentication();
        else signInMicrosoftAccount();
    });
    if (!loadingAccounts) dialog->updateAccounts();
    dialog->setLoginState(loadingAccounts, isBusy(), authStatus->text());
    connect(dialog, &QDialog::accepted, this, [this] {
        refreshJava(false);
        reloadDirectory(context.initialGameDirectory());
        emit gameDirectorySaved(context.initialGameDirectory());
    });
    dialog->open();
}

void HomePage::editJvmArguments() {
    if (isBusy() || !minecraft || versions->currentIndex() < 0) return;
    auto *dialog = new JvmArgumentsDialog(minecraft->instances.at(versions->currentIndex()), settingsDialog);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    connect(dialog, &QDialog::accepted, this, [this, dialog] {
        const auto &edited = dialog->instance();
        const auto update = [&](DotMinecraft &root) {
            for (auto &instance : root.instances)
                if (instance.config == edited.config) instance.jvmArguments = edited.jvmArguments;
        };
        if (minecraft) update(*minecraft);
        for (auto &root : context.minecraftDirs)
            if (root.dotMinecraftDirectory == edited.minecraftDirectory) update(root);
        settingsStatus->setText(tr("已保存 %1 的 JVM 参数。").arg(edited.name()));
    });
    dialog->open();
}

void HomePage::loadDirectory() {
    if (controller->isBusy()) return;
    error->hide();
    delete instanceTree;
    instanceTree = nullptr;
    minecraft.reset();
    const QSignalBlocker blocker(versions);
    versions->clear();
    const auto path = gameRoot->text().trimmed();
    if (path.isEmpty() || !QFileInfo(path).isDir()) {
        showError(tr("游戏目录不存在。"), path);
        updateActions();
        return;
    }
    minecraft = DotMinecraft::open(QDir(path), context);
    if (minecraft) {
        backend->setCurrentIndex(backend->findData(minecraft->launchMode));
        instanceTree = new InstanceTreeWidget(*minecraft, treeContainer);
        treeLayout->addWidget(instanceTree, 1);
        instanceTree->show();
        connect(instanceTree, &InstanceTreeWidget::instanceSelected, this, [this](const QString &name) {
            for (int i = 0; i < versions->count(); ++i)
                if (versions->itemData(i).toString() == name) {
                    if (versions->currentIndex() == i) selectVersion();
                    else versions->setCurrentIndex(i);
                    break;
                }
        });
    }
    if (minecraft)
        for (const auto &instance : minecraft->instances) {
            auto text = instance.name();
            if (instance.versionError) text += tr("（无法解析）");
            versions->addItem(text, instance.name());
        }
    int selected = -1;
    if (minecraft)
        for (int i = 0; i < versions->count(); ++i)
            if (versions->itemData(i).toString() == minecraft->selectedInstance) selected = i;
    versions->setCurrentIndex(selected);
    if (versions->count() == 0)
        status->setText(tr("还没有游戏实例，请到“实例管理”创建或导入整合包。"));
    else
        status->setText(tr("双击选择实例，可在启动设置中更改账号和 Java。"));
    selectVersion();
}

void HomePage::selectVersion() {
    settingsStatus->clear();
    if (!minecraft || versions->currentIndex() < 0) {
        workingDirectory->clear();
        if (!context.settings.defaultAccount.isEmpty())
            onlineAccounts->setCurrentIndex(onlineAccounts->findData(context.settings.defaultAccount));
        updateJavaHint();
        updateActions();
        return;
    }
    const auto &instance = minecraft->instances.at(versions->currentIndex());
    const auto name = instance.name();
    if (minecraft->selectedInstance != name) {
        if (const auto selected = minecraft->selectInstance(name); !selected) {
            const QSignalBlocker blocker(versions);
            versions->setCurrentIndex(versions->findData(minecraft->selectedInstance));
            showError(selected.error());
            updateActions();
            return;
        }
        if (instanceTree) instanceTree->refresh();
    }
    workingDirectory->setText(instance.directory.absolutePath());
    if (!instance.selectedJvm.isEmpty()) {
        java->setEditText(instance.selectedJvm);
    } else {
        const QSignalBlocker blocker(java);
        java->setCurrentIndex(0);
        java->setEditText(java->itemText(0));
    }
    updateJavaHint();
    const auto account = instance.selectedOnlineAccount.isEmpty() ? context.settings.defaultAccount : instance.selectedOnlineAccount;
    // 已保存的账号被移除时要求明确重选，避免误用列表中的另一个账号。
    onlineAccounts->setCurrentIndex(account.isEmpty() ? (onlineAccounts->count() ? 0 : -1)
                                                      : onlineAccounts->findData(account));
    updatePlayer();
    if (instance.versionError) showError(instance.versionError->message, instance.versionError->path);
    else error->hide();
    updateActions();
}

QString HomePage::effectiveJavaSelection() const {
    const QString text = java->currentText().trimmed();
    if (text.isEmpty() || text == tr("自动按版本匹配"))
        return {};
    return text;
}

void HomePage::refreshLaunchOptions() {
    updateJavaHint();
    updateActions();
}

void HomePage::updateJavaHint() {
    if (context.settings.useGraalVM) {
        javaAutoHint->setText(tr("启动时会自动检查本机镜像，需要构建时才匹配兼容的 Java。"));
        return;
    }
    const QString selected = effectiveJavaSelection();
    if (!selected.isEmpty()) {
        javaAutoHint->setText(tr("已手动指定 Java：%1").arg(selected));
        return;
    }
    if (!minecraft || versions->currentIndex() < 0) {
        javaAutoHint->setText(tr("启动时将按实例所需的 Minecraft 版本自动匹配兼容 Java。"));
        return;
    }
    const auto &instance = minecraft->instances.at(versions->currentIndex());
    if (!instance.usingVersion) {
        javaAutoHint->setText(tr("安装并关联版本后将自动按版本要求匹配兼容 Java。"));
        return;
    }
    const int requiredMajor = std::max(8, instance.usingVersion->requiredJavaMajorVersion());
    if (const auto matched = context.findCompatibleJvm(requiredMajor)) {
        javaAutoHint->setText(tr("自动匹配（Java %1+）：%2 · %3")
                                  .arg(requiredMajor)
                                  .arg(matched->name, matched->path.absolutePath()));
    } else {
        javaAutoHint->setText(tr("未找到满足 Java %1+ 的兼容运行时，请安装对应 Java 或手动指定。")
                                  .arg(requiredMajor));
    }
}

void HomePage::refreshJava(bool scan) {
    if (controller->isBusy()) return;
    const auto previous = effectiveJavaSelection();
    if (scan) context.scanJvm();
    const QSignalBlocker blocker(java);
    java->clear();
    java->addItem(tr("自动按版本匹配"), QString{});
    for (const auto &runtime : context.jvmList) {
        java->addItem(runtime.path.absolutePath(), runtime.path.absolutePath());
        java->setItemData(java->count() - 1, runtime.name + " (" + runtime.version + ')', Qt::ToolTipRole);
    }
    if (!previous.isEmpty()) java->setEditText(previous);
    else java->setCurrentIndex(0);
    updateJavaHint();
    updateActions();
}

void HomePage::refreshOnlineAccounts(const QUuid &selectUuid) {
    const QString previous = selectUuid.isNull()
                                 ? onlineAccounts->currentData().toString()
                                 : selectUuid.toString(QUuid::Id128);
    const QSignalBlocker blocker(onlineAccounts);
    onlineAccounts->clear();
    for (const auto &profile : context.OnlineProfiles) {
        const QString id = profile.uuid.toString(QUuid::Id128);
        const QString state = !profile.launchAccount()
                                  ? tr("需刷新")
                                  : tr("已就绪");
        onlineAccounts->addItem(tr("%1（%2）").arg(profile.username, state), id);
    }
    if (!previous.isEmpty()) {
        onlineAccounts->setCurrentIndex(onlineAccounts->findData(previous));
    }
    if (launcherSettings && !loadingAccounts && !savingAccounts) launcherSettings->updateAccounts();
    updatePlayer();
    updateActions();
}

bool HomePage::isBusy() const {
    return controller->isBusy() || authSession->isBusy() || savingAccounts || repairTarget;
}

void HomePage::updatePlayer() {
    const auto index = onlineAccounts->currentIndex();
    uuid->setText(index < 0 ? tr("请先登录微软账号。")
                            : context.OnlineProfiles.at(index).uuid.toString(QUuid::WithoutBraces));
    updateActions();
}

void HomePage::connectAuthentication() {
    connect(authSession, &MinecraftAuthSession::stageChanged, this, [this](const QString &msg) {
        authStatus->setText(msg);
        if (launcherSettings) launcherSettings->setLoginState(loadingAccounts, true, msg, authSession->isBusy());
        if (pendingOnlineLaunch || controller->phase() == OfflineLaunchController::Phase::Refreshing)
            status->setText(msg);
    });
    connect(authSession, &MinecraftAuthSession::authenticated, this,
            [this](MicrosoftOnlineProfile profile) {
        savingAccounts = true;
        const auto previous = this->context.OnlineProfiles;
        const auto previousId = QUuid::fromRfc4122(QByteArray::fromHex(onlineAccounts->currentData().toString().toLatin1()));
        auto existing = std::find_if(this->context.OnlineProfiles.begin(), this->context.OnlineProfiles.end(),
            [&](const MicrosoftOnlineProfile &entry) { return entry.uuid == profile.uuid; });
        if (existing == this->context.OnlineProfiles.end())
            this->context.OnlineProfiles.append(profile);
        else
            *existing = profile;
        refreshOnlineAccounts(profile.uuid);
        const auto shouldLaunch = std::exchange(pendingOnlineLaunch, std::nullopt);
        QPointer<HomePage> guard(this);
        this->context.saveOnlineProfiles([guard, previous, previousId, profile, shouldLaunch](bool ok, const QString &err) {
            if (!guard) return;
            guard->savingAccounts = false;
            if (!ok) {
                guard->context.OnlineProfiles = previous;
                guard->refreshOnlineAccounts(previousId);
                guard->authStatus->setText(tr("无法将微软账号保存到系统钥匙串：%1").arg(err));
                const auto message = tr("无法保存微软账号（钥匙串不可用，不会回退明文）：%1").arg(err);
                if (guard->controller->phase() == OfflineLaunchController::Phase::Refreshing)
                    guard->controller->failRefresh(message);
                else guard->showError(message);
                guard->updateActions();
                return;
            }
            guard->authStatus->setText(tr("已登录并保存：%1").arg(profile.username));
            if (guard->launcherSettings)
                guard->launcherSettings->updateAccounts(profile.uuid.toString(QUuid::Id128));
            guard->updatePlayer();
            guard->updateActions();
            if (guard->controller->phase() == OfflineLaunchController::Phase::Refreshing)
                guard->controller->resumeAfterRefresh(profile);
            else if (shouldLaunch)
                guard->launchWithOnlineProfile(profile, *shouldLaunch);
        });
    });
    connect(authSession, &MinecraftAuthSession::failed, this, [this](const QString &msg) {
        const bool wasLaunch = pendingOnlineLaunch.has_value();
        pendingOnlineLaunch.reset();
        authStatus->setText(msg);
        if (controller->phase() == OfflineLaunchController::Phase::Refreshing)
            controller->failRefresh(msg);
        else if (wasLaunch)
            showError(msg);
        updateActions();
    });
}

void HomePage::cancelAuthentication() {
    if (!authSession->isBusy()) return;
    // 每次取消都丢弃整个会话，旧浏览器回调、超时和网络回复不能落入下一次登录。
    disconnect(authSession, nullptr, this, nullptr);
    authSession->deleteLater();
    authSession = new MinecraftAuthSession(this);
    connectAuthentication();
    if (controller->phase() == OfflineLaunchController::Phase::Refreshing) controller->stop();
    if (pendingOnlineLaunch) status->setText(tr("已取消登录刷新及后续启动。"));
    pendingOnlineLaunch.reset();
    authStatus->setText(tr("已取消微软登录。"));
    updateActions();
}

void HomePage::signInMicrosoftAccount() {
    if (isBusy() || loadingAccounts) return;
    pendingOnlineLaunch.reset();
    authSession->signIn();
    updateActions();
}

void HomePage::refreshMicrosoftAccount() {
    if (isBusy() || loadingAccounts) return;
    const auto index = onlineAccounts->currentIndex();
    if (index < 0) return;
    pendingOnlineLaunch.reset();
    // 主动刷新失败（例如已失去所有权）后不得继续使用旧会话。
    auto &profile = context.OnlineProfiles[index];
    profile.invalidateSession();
    refreshOnlineAccounts(profile.uuid);
    authSession->refresh(profile);
    updateActions();
}

void HomePage::removeMicrosoftAccount() {
    if (isBusy() || loadingAccounts) return;
    const QString id = onlineAccounts->currentData().toString();
    if (id.isEmpty()) return;
    savingAccounts = true;
    const auto previous = context.OnlineProfiles;
    context.OnlineProfiles.removeIf([&](const MicrosoftOnlineProfile &entry) {
        return entry.uuid.toString(QUuid::Id128) == id;
    });
    refreshOnlineAccounts();
    QPointer<HomePage> guard(this);
    context.saveOnlineProfiles([guard, previous, id](bool ok, const QString &err) {
        if (!guard) return;
        guard->savingAccounts = false;
        if (!ok) {
            guard->context.OnlineProfiles = previous;
            guard->refreshOnlineAccounts(QUuid::fromRfc4122(QByteArray::fromHex(id.toLatin1())));
            guard->authStatus->setText(tr("移除微软账号失败：%1").arg(err));
            guard->updateActions();
            return;
        }
        guard->authStatus->setText(tr("已移除所选微软账号。"));
        if (guard->context.settings.defaultAccount == id) {
            auto settings = guard->context.settings;
            settings.defaultAccount.clear();
            if (auto saved = guard->context.saveLauncherSettings(settings); !saved)
                guard->authStatus->setText(tr("已移除账号，但未能清除全局默认选择。%1").arg(saved.error()));
        }
        guard->updateActions();
    });
}

void HomePage::updateActions() {
    const auto busy = isBusy();
    settings->setEnabled(!busy);
    openDefaults->setEnabled(!busy);
    if (launcherSettings) launcherSettings->setLoginState(loadingAccounts, busy, authStatus->text(), authSession->isBusy());
    cancelLogin->setVisible(authSession->isBusy());
    directoryControls->setEnabled(!busy);
    treeContainer->setEnabled(!busy);
    signInOnline->setEnabled(!loadingAccounts);
    const bool hasOnlineSelection = onlineAccounts->currentIndex() >= 0;
    refreshOnline->setEnabled(!busy && hasOnlineSelection);
    removeOnline->setEnabled(!busy && hasOnlineSelection);
    bool loadedPath = false;
    if (minecraft)
        loadedPath = QFileInfo(gameRoot->text().trimmed()).canonicalFilePath() == minecraft->dotMinecraftDirectory.canonicalPath();
    editArguments->setEnabled(loadedPath && versions->currentIndex() >= 0);
    saveSettings->setEnabled(!busy && !loadingAccounts && loadedPath && versions->currentIndex() >= 0);
    const auto mode = LaunchModes::parse(backend->currentData().toString());
    // 已构建的镜像不依赖 Java，是否需要工具链由准备线程确定。
    bool javaReady = context.settings.useGraalVM || !effectiveJavaSelection().isEmpty();
    if (!javaReady && loadedPath && versions->currentIndex() >= 0) {
        const auto &inst = minecraft->instances.at(versions->currentIndex());
        if (!inst.usingVersion)
            javaReady = true; // 安装完版本后再自动匹配
        else
            javaReady = context.findCompatibleJvm(inst.usingVersion->requiredJavaMajorVersion()).has_value();
    }
    const bool accountReady = !loadingAccounts && hasOnlineSelection;
    const bool ready = loadedPath && versions->currentIndex() >= 0 &&
        (minecraft->instances.at(versions->currentIndex()).usingVersion ||
         (!minecraft->instances.at(versions->currentIndex()).versionAsInstance &&
          !minecraft->instances.at(versions->currentIndex()).requiredVersion.minecraftVersion.isEmpty())) &&
        accountReady && javaReady && mode.has_value();
    launch->setEnabled(!busy && ready);
    stop->setText(authSession->isBusy() ? tr("取消登录") : tr("停止"));
    stop->setEnabled(controller->isBusy() || authSession->isBusy());
}

void HomePage::showError(const QString &message, const QString &path) {
    error->setText(path.isEmpty() ? message : message + '\n' + path);
    error->show();
    status->setText(tr("无法启动，请检查下方提示。"));
}

bool HomePage::saveLaunchSettings() {
    if (isBusy() || loadingAccounts || !minecraft || versions->currentIndex() < 0) return false;
    const auto fail = [this](const QString &message) {
        settingsStatus->setText(message);
        showError(message);
        return false;
    };
    const auto mode = LaunchModes::parse(backend->currentData().toString());
    if (!mode) return fail(tr("请先选择运行方式。"));
    auto directory = *minecraft;
    auto &candidate = directory.instances[versions->currentIndex()];
    candidate.selectedJvm = effectiveJavaSelection();
    if (onlineAccounts->currentIndex() >= 0)
        candidate.selectedOnlineAccount = onlineAccounts->currentData().toString();
    candidate.selectedAccountType = candidate.selectedOnlineAccount.isEmpty() ? QString{} : QStringLiteral("online");
    ConfigWriteBatch batch;
    if (auto saved = candidate.saveConfig(&batch); !saved)
        return fail(tr("无法保存实例设置，%1").arg(saved.error()));
    const bool known = std::any_of(context.minecraftDirs.cbegin(), context.minecraftDirs.cend(), [this](const DotMinecraft &saved) {
        return saved.dotMinecraftDirectory.canonicalPath() == minecraft->dotMinecraftDirectory.canonicalPath();
    });
    directory.launchMode = backend->currentData().toString();
    if (auto saved = context.rememberGameDirectory(directory, &batch); !saved)
        return fail(tr("无法保存启动设置，%1").arg(saved.error()));
    minecraft->instances = directory.instances;
    minecraft->launchMode = directory.launchMode;
    if (!known) emit gameDirectorySaved(minecraft->dotMinecraftDirectory.absolutePath());
    return true;
}

GameInstaller &HomePage::homeInstaller() {
    if (installer) return *installer;
    installer = new GameInstaller(downloads, this, false);
    connect(installer, &GameInstaller::installationTaskAdded, downloadList,
            [this](const QString &, const DownloadTaskPtr &task) { downloadList->addTask(task); });
    connect(installer, &GameInstaller::installationFinished, this, [this](const QString &name) {
        if (!repairTarget || repairTarget->directory.dirName() != name) return;
        repairTarget.reset();
        error->hide();
        status->setText(tr("已修复版本依赖，可以重新启动游戏。"));
        updateActions();
    });
    connect(installer, &GameInstaller::installationFailed, this, [this](const QString &name, const QString &reason) {
        if (!repairTarget || repairTarget->directory.dirName() != name) return;
        repairTarget.reset();
        error->setText(reason);
        error->show();
        status->setText(tr("依赖修复失败。"));
        updateActions();
    });
    return *installer;
}

void HomePage::openDiagnostics() {
    const auto index = versions->currentIndex();
    const auto *instance = minecraft && index >= 0 ? &minecraft->instances.at(index) : nullptr;
    LaunchDiagnosticsDialog::Input input;
    input.javaHome = effectiveJavaSelection();
    input.mode = backend->currentData().toString();
    input.modeLabel = backend->currentText();
    input.busy = isBusy() || (installer && installer->isInstalling());
    const int account = onlineAccounts->currentIndex();
    if (loadingAccounts) input.accountState = tr("正在读取或系统钥匙串不可用。");
    else if (account < 0) input.accountState = tr("请在启动设置中登录并选择账号。");
    else input.accountState = context.OnlineProfiles.at(account).launchAccount()
            ? tr("已验证游戏权益和玩家资料。") : tr("启动前需要刷新登录并重新验证。");
    if (instance && lastLaunchDirectory == instance->directory.absolutePath()) {
        input.recentLog = logs->recentText();
        input.exitCode = lastExit;
    }
    auto *dialog = new LaunchDiagnosticsDialog(context, instance, input, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    if (instance && instance->usingVersion && !input.busy) {
        connect(dialog, &QDialog::accepted, this, [this, snapshot = instance->usingVersion] {
            if (isBusy() || !minecraft || versions->currentIndex() < 0 || homeInstaller().isInstalling()) return;
            const auto &target = minecraft->instances.at(versions->currentIndex());
            auto version = std::make_shared<Version>(*snapshot);
            if (target.usingVersion != snapshot || !version->loadJson() || version->spec != snapshot->spec ||
                version->resolvedJson() != snapshot->resolvedJson()) {
                showError(tr("版本已改变，请重新加载游戏目录后再检查。"));
                return;
            }
            repairTarget = std::move(version);
            error->hide();
            status->setText(tr("正在修复版本依赖，请在下载管理中查看进度。"));
            updateActions();
            installer->installJson(*minecraft, *repairTarget, repairTarget->spec.managed);
        });
    }
    dialog->open();
}

void HomePage::openServers() {
    QString reason, target;
    if (isBusy()) reason = tr("启动器正忙。你仍可编辑收藏或复制地址。");
    else if (!minecraft || versions->currentIndex() < 0) reason = tr("请先在首页选择实例。");
    else {
        const auto &instance = minecraft->instances.at(versions->currentIndex());
        target = instance.name();
        if (instance.usingVersion && !instance.usingVersion->supportsQuickPlayMultiplayer())
            reason = tr("「%1」不支持快速加入。请复制地址，在游戏内手动加入。").arg(target);
        else if (!launch->isEnabled())
            reason = tr("请先在启动设置中确认当前实例、微软账号和 Java。");
    }
    auto *dialog = new ServerDialog(context.launcherProfileDir, target, reason, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    connect(dialog, &QDialog::accepted, this, [this, dialog] {
        if (!dialog->selectedAddress().isEmpty() && launch->isEnabled()) launchGame(dialog->selectedAddress());
    });
    dialog->open();
}

void HomePage::launchGame(const QString &server) {
    if (isBusy() || loadingAccounts || !minecraft || versions->currentIndex() < 0) return;
    if (QFileInfo(gameRoot->text().trimmed()).canonicalFilePath() != minecraft->dotMinecraftDirectory.canonicalPath()) {
        showError(tr("游戏目录已更改，请先加载版本。"));
        return;
    }
    const QString id = onlineAccounts->currentData().toString();
    const auto found = std::find_if(context.OnlineProfiles.cbegin(), context.OnlineProfiles.cend(),
        [&](const MicrosoftOnlineProfile &entry) {
            return entry.uuid.toString(QUuid::Id128) == id;
        });
    if (found == context.OnlineProfiles.cend()) {
        showError(tr("请先登录微软正版账号。"));
        return;
    }
    if (!saveLaunchSettings()) return;
    if (!found->launchAccount()) {
        error->hide();
        pendingOnlineLaunch = server;
        status->setText(tr("正在刷新微软登录并验证游戏所有权…"));
        authSession->refresh(*found);
        updateActions();
        return;
    }
    launchWithOnlineProfile(*found, server);
}

void HomePage::launchWithOnlineProfile(const MicrosoftOnlineProfile &profile, const QString &server) {
    if (controller->isBusy() || !minecraft || versions->currentIndex() < 0) return;
    auto instance = minecraft->instances.at(versions->currentIndex());
    instance.quickPlayMultiplayer = server;
    lastLaunchDirectory = instance.directory.absolutePath();
    lastExit.reset();
    error->hide();
    logs->clear();
    minecraft->launchInstance(instance, profile, *controller, homeInstaller());
}
