#include "Gui/HomePage.hpp"
#include "CardGlass_p.hpp"
#include "AppContext/JvmScanner.hpp"
#include "Gui/Clipboard.hpp"
#include "LauncherSpacing_p.hpp"
#include "GettingStartedStep_p.hpp"
#include "../Download/InstanceTaskObserver_p.hpp"
#include "Download/DownloadManager.hpp"
#include "InstallVersion/GameInstaller.hpp"
#include "Gui/InstanceTreeWidget.hpp"
#include "LauncherIcon_p.hpp"
#include "Gui/InstanceManagementPage.hpp"
#include "Gui/RunSessionsWidget.hpp"
#include "Account/SkinService.hpp"
#include <QMessageBox>
#include <QShowEvent>
#include "Update/LauncherUpdater.hpp"
#include <QTimer>
#include <QProgressDialog>
#include "Gui/LaunchModeSelector.hpp"
#include "Gui/JvmArgumentsPage.hpp"
#include "Gui/ServerDialog.hpp"
#include "Gui/LaunchDiagnosticsDialog.hpp"
#include <QDialog>
#include <QFrame>
#include <QScrollArea>
#include <QStackedWidget>
#include <QTabBar>
#include <QTabWidget>
#include <QTextDocument>
#include <QTextOption>
#include <QToolButton>

#include <QApplication>
#include <QCheckBox>
#include <QChildEvent>
#include <QComboBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QSaveFile>
#include <QImageReader>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScreen>
#include <QSignalBlocker>
#include <QStyle>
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

// 目录名可能没有断词点。只改变排版，让原生选择、复制和路径值始终使用原文。
class WorkingDirectoryLabel final : public QLabel {
public:
    explicit WorkingDirectoryLabel(QWidget *parent) : QLabel(parent) {
        setObjectName("gameWorkingDirectory");
        setTextFormat(Qt::PlainText);
        setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        setWordWrap(true);
    }

    int heightForWidth(int width) const override { return wrappedHeight(this, width); }

protected:
    bool event(QEvent *event) override {
        const bool handled = QLabel::event(event);
        if (event->type() == QEvent::Resize) {
            wrappedHeight(this, width());
        } else if (event->type() == QEvent::ChildPolished) {
            auto *tip = qobject_cast<QLabel *>(static_cast<QChildEvent *>(event)->child());
            if (tip && tip->windowType() == Qt::ToolTip)
                tip->installEventFilter(this);
        } else if (event->type() == QEvent::ToolTip) {
            // 从其他控件移入时，Qt 可能复用已显示的提示，不再触发 Show。
            for (auto *window : QApplication::topLevelWidgets())
                if (window->windowType() == Qt::ToolTip && window->isVisible())
                    fitToolTip(qobject_cast<QLabel *>(window));
        }
        return handled;
    }

    bool eventFilter(QObject *object, QEvent *event) override {
        if (event->type() == QEvent::Show)
            fitToolTip(qobject_cast<QLabel *>(object));
        return QLabel::eventFilter(object, event);
    }

private:
    void fitToolTip(QLabel *tip) const {
        if (!tip || tip->text() != toolTip()) return;
        const QRect available = tip->screen()->availableGeometry();
        if (tip->frameGeometry().width() <= available.width()) return;
        const int width = available.width() * 2 / 3;
        tip->resize(width, wrappedHeight(tip, width));
        wrappedHeight(tip, width);
        const QRect frame = tip->frameGeometry();
        const QSize room = (available.size() - frame.size()).expandedTo({0, 0});
        tip->move(qBound(available.left(), frame.left(), available.left() + room.width()),
                  qBound(available.top(), frame.top(), available.top() + room.height()));
    }

    static int wrappedHeight(const QLabel *label, int width) {
        // QLabel 重新布局时会重置换行方式，先让它准备好当前文本和可用宽度。
        const int original = label->QLabel::heightForWidth(width);
        auto *document = label->findChild<QTextDocument *>();
        if (!document) return original;
        auto option = document->defaultTextOption();
        if (option.wrapMode() == QTextOption::WrapAtWordBoundaryOrAnywhere) return original;
        option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
        document->setDefaultTextOption(option);
        return label->QLabel::heightForWidth(width);
    }
};

void updateSelectorHint(QComboBox *selector) {
    const bool selected = selector->currentIndex() >= 0;
    const auto text = selected ? selector->currentText() : selector->placeholderText();
    selector->setToolTip(selected ? selector->currentData(Qt::ToolTipRole).toString() : text);
    selector->setAccessibleDescription(text);
}

QString shellArgument(QString value) {
#ifdef Q_OS_WIN
    // PowerShell 也将弯引号识别为单引号，逐个加倍以保留原字符。
    for (const auto c : {QChar('\''), QChar(0x2018), QChar(0x2019), QChar(0x201a), QChar(0x201b)})
        value.replace(c, QString(2, c));
#else
    value.replace('\'', "'\\''");
#endif
    return '\'' + value + '\'';
}
}

HomePage::HomePage(AppContext &context, DownloadManager &downloads, QWidget *parent, GameInstaller *managementInstaller, TabManager *navigation)
    : QWidget(parent), context(context), downloads(downloads),
      management(new InstanceManagementPage(context, managementInstaller ? *managementInstaller
                                                                        : *new GameInstaller(downloads, this, false), this, navigation)),
      workspace(navigation), minecraft(management->minecraft),
      sessions(new RunSessionManager(context, downloads, this)),
      authSession(new MinecraftAuthSession(this)), updater(new LauncherUpdater(downloads, this)),
      settingsSkins(new SkinService(this)) {
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(LauncherSpacing::page);
    layout->setSpacing(12);
    management->layout()->setContentsMargins(0, 0, 0, 0);
    guide = new GettingStartedStep(this, [this] { updateGettingStarted(); });
    guide->hide();
    if (!workspace) {
        layout->addWidget(guide);
        auto *body = new QScrollArea(this);
        body->setFrameShape(QFrame::NoFrame);
        body->setWidgetResizable(true);
        body->setWidget(management);
        layout->addWidget(body, 1);
    }
    guideButton = new QToolButton(management->navigation);
    guideButton->setObjectName("showGettingStarted");
    guideButton->setText(tr("入门引导"));
    management->sidebarHeading->addWidget(guideButton);
    connect(guideButton, &QToolButton::clicked, this, &HomePage::showGettingStarted);
    auto *collapse = new QToolButton(guide);
    collapse->setObjectName("hideGettingStarted");
    collapse->setText(tr("收起引导"));
    guide->layout()->addWidget(collapse);
    const auto hideGuide = [this] {
        guide->hide();
        guideButton->show();
    };
    connect(collapse, &QToolButton::clicked, this, hideGuide);
    connect(sessions, &RunSessionManager::gameStarted, this, hideGuide);
    connect(management->tabs, &QTabWidget::currentChanged, this, &HomePage::updateGettingStarted);
    connect(management, &InstanceManagementPage::selectedInstanceChanged, this, &HomePage::updateGettingStarted);
    auto *launchPanel = new QWidget(this);
    launchPanel->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
    auto *left = new QVBoxLayout(launchPanel);
    left->setContentsMargins(0, 0, 0, 0);
    left->setSpacing(LauncherSpacing::gap);

    auto *right = new QWidget(this);
    auto *rightLayout = new QVBoxLayout(right);
    rightLayout->setContentsMargins(0, 0, 0, 0);
    auto *stack = new QStackedWidget(right);
    stack->setObjectName("homeStack");
    homeStack = stack;
    auto *tabs = new QTabBar(right);
    tabs->setAccessibleName(tr("运行状态与实例设置"));
    tabs->setObjectName("homeTabs");
    tabs->setShape(QTabBar::RoundedNorth);
    tabs->setExpanding(false);
    tabs->setDrawBase(false);
    tabs->setUsesScrollButtons(true);
    homeTabs = tabs;
    sessionViews = new RunSessionsWidget(*sessions, right);
    rightLayout->addWidget(tabs);
    rightLayout->addWidget(sessionViews);
    contentTabs.createTab(tr("游戏日志"), sessionViews->logPage());
    // 监控图表有最小高度，独立滚动，避免隐藏的监控页把左下角的启动按钮推到窗口外。
    auto *monitorScroll = new QScrollArea(right);
    monitorScroll->setFrameShape(QFrame::NoFrame);
    monitorScroll->setWidgetResizable(true);
    monitorScroll->setWidget(sessionViews->monitorPage());
    contentTabs.createTab(tr("运行监控"), monitorScroll);

    launchSettingsScroll = new QScrollArea(management->tabs);
    launchSettingsScroll->setFrameShape(QFrame::NoFrame);
    launchSettingsScroll->setWidgetResizable(true);
    launchSettingsPage = new QWidget(launchSettingsScroll);
    launchSettingsPage->setObjectName("launchSettingsPage");
    auto *settingsLayout = new QVBoxLayout(launchSettingsPage);
    settingsLayout->setContentsMargins(LauncherSpacing::card);
    settings = new QWidget(launchSettingsPage);
    settingsLayout->addWidget(settings);
    auto *form = new QFormLayout(settings);
    form->setSpacing(10);
    form->setContentsMargins(0, 6, 0, 6);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    form->setRowWrapPolicy(QFormLayout::WrapLongRows);
    gameRoot = management->directories->lineEdit();
    versions = new QComboBox(settings);
    versions->setObjectName("versionSelector");
    versions->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    versions->setMinimumContentsLength(10);
    versions->setPlaceholderText(tr("请选择实例"));
    form->addRow(tr("当前实例"), versions);
    workingDirectory = new WorkingDirectoryLabel(settings);
    form->addRow(tr("实例运行目录"), workingDirectory);
    auto *onlineAccountControls = new QWidget(settings);
    auto *onlineLayout = new QVBoxLayout(onlineAccountControls);
    onlineLayout->setContentsMargins(0, 0, 0, 0);
    auto *onlineRow = new QHBoxLayout;
    onlineRow->setContentsMargins(0, 0, 0, 0);
    onlineAccounts = new QComboBox(onlineAccountControls);
    onlineAccounts->setAccessibleName(tr("微软账号"));
    onlineAccounts->setObjectName("onlineAccountSelector");
    onlineAccounts->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    onlineAccounts->setMinimumContentsLength(5);
    auto *manageAccounts = new QPushButton(tr("管理账号…"), onlineAccountControls);
    manageAccounts->setObjectName("manageMicrosoftAccounts");
    manageAccounts->setToolTip(tr("打开「账户中心」，登录或管理微软账号。"));
    connect(manageAccounts, &QPushButton::clicked, this, [this] {
        emit settingsRequested(QStringLiteral("accounts"));
    });
    onlineRow->addWidget(onlineAccounts, 1);
    onlineRow->addWidget(manageAccounts);
    onlineLayout->addLayout(onlineRow);
    authStatus = plainLabel(onlineAccountControls, "microsoftAuthStatus");
    onlineLayout->addWidget(authStatus);
    form->addRow(tr("微软账号"), onlineAccountControls);

    uuid = plainLabel(settings, "playerUuid");
    uuid->setTextInteractionFlags(Qt::TextSelectableByMouse);
    form->addRow(tr("玩家 ID（UUID）"), uuid);
    java = new QComboBox(settings);
    java->setAccessibleName(tr("Java 运行时"));
    java->setObjectName("javaSelector");
    java->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    // 窄窗下让 Java 选择框独占一行，为可编辑区域和下拉箭头预留空间。
    java->setMinimumContentsLength(28);
    java->setEditable(true);
    java->setInsertPolicy(QComboBox::NoInsert);
    java->lineEdit()->setPlaceholderText(tr("输入 Java 安装目录，留空自动选择"));
    auto *browseJava = new QPushButton(tr("浏览…"), settings);
    browseJava->setObjectName("browseJava");
    auto *manageJava = new QPushButton(tr("管理 Java…"), settings);
    manageJava->setObjectName("manageJavaRuntimes");
    connect(manageJava, &QPushButton::clicked, this, [this] {
        emit settingsRequested(QStringLiteral("java"));
    });
    form->addRow(tr("Java"), java);
    auto *javaActions = new QHBoxLayout;
    javaActions->addStretch();
    javaActions->addWidget(browseJava);
    javaActions->addWidget(manageJava);
    form->addRow(javaActions);
    graalVM = new QCheckBox(tr("使用 GraalVM 启动（实验性）"), settings);
    graalVM->setObjectName("useGraalVM");
    form->addRow(QString{}, graalVM);
    sandboxMode = new QCheckBox(tr("使用操作系统沙盒（实验性）"), settings);
    sandboxMode->setObjectName("useSandbox");
    sandboxMode->setToolTip(tr("仅支持外部 Java 和独立 JNI 进程。游戏可联网并修改实例数据，模组 JAR 和共享依赖只读。沙盒不可用时停止启动。"));
    form->addRow(QString{}, sandboxMode);
#ifdef Q_OS_LINUX
    primeRun = new QCheckBox(tr("使用 prime-run 启动游戏"), settings);
    primeRun->setObjectName("usePrimeRun");
    primeRun->setToolTip(tr("适用于配有 NVIDIA 独立显卡的双显卡电脑。下次启动此实例时，游戏将请求使用独显渲染，可能增加耗电量。需要支持 PRIME 的 NVIDIA 驱动。"));
    form->addRow(QString{}, primeRun);
#endif
    javaAutoHint = plainLabel(settings, "javaAutoHint");
    form->addRow(QString{}, javaAutoHint);
    editArguments = new QPushButton(tr("设置内存和 JVM 参数…"), settings);
    editArguments->setObjectName("editJvmArguments");
    form->addRow(tr("Java 高级设置"), editArguments);
    connect(editArguments, &QPushButton::clicked, this, &HomePage::editJvmArguments);
    backend = new QComboBox(settings);
    backend->setObjectName("backendSelector");
    populateLaunchModes(backend);
    backend->setToolTip(tr("保存后，这个游戏目录下的所有实例都会使用所选运行方式。"));
    form->addRow(tr("运行方式（整个目录）"), backend);
    backendNote = plainLabel(settings, "backendNote");
    form->addRow(QString{}, backendNote);
    exportCommand = new QPushButton(tr("导出启动命令"), settings);
    exportCommand->setObjectName("exportLaunchCommand");
    exportCommand->setToolTip(tr("复制当前实例的完整启动命令。"));
    form->addRow(tr("CLI"), exportCommand);
    auto *cliHint = plainLabel(settings);
    cliHint->setText(tr("--launch 在当前进程中启动一次游戏，使用已保存的账号和 Java 设置。")
                     + tr("要求沙盒的实例仅支持图形界面启动。"));
    form->addRow(QString{}, cliHint);
    connect(exportCommand, &QPushButton::clicked, this, &HomePage::copyLaunchCommand);
    settingsStatus = plainLabel(launchSettingsPage, "launchSettingsStatus");
    auto *settingsButtons = new QHBoxLayout;
    settingsButtons->addWidget(settingsStatus, 1);
    saveSettings = new QPushButton(tr("保存启动设置"), launchSettingsPage);
    saveSettings->setObjectName("saveLaunchSettings");
    settingsButtons->addWidget(saveSettings);
    settingsLayout->addLayout(settingsButtons);
    settingsLayout->addStretch();
    launchSettingsScroll->setObjectName("launchSettingsScroll");
    launchSettingsScroll->setWidget(launchSettingsPage);
    launchSettingsPage->setAutoFillBackground(false);
    launchSettingsScroll->viewport()->setAutoFillBackground(false);
    new zml::render::CardGlass(launchSettingsScroll->viewport(), 10);
    connect(saveSettings, &QPushButton::clicked, this, [this] {
        if (saveLaunchSettings()) settingsStatus->setText(tr("已保存当前实例的设置和本游戏目录的运行方式。"));
    });

    serverPage = new ServerDialog(context.launcherProfileDir, right);
    connect(serverPage, &ServerDialog::joinRequested, this, &HomePage::joinServer);

    diagnosticsPage = new LaunchDiagnosticsDialog(context, right);
    connect(diagnosticsPage, &LaunchDiagnosticsDialog::refreshRequested, this, &HomePage::refreshDiagnosticsPage);
    connect(diagnosticsPage, &LaunchDiagnosticsDialog::repairRequested, this, &HomePage::repairDiagnosticsVersion);
    connect(this, &HomePage::selectedInstanceChanged, this, [this] {
        if (homeStack->currentWidget() == diagnosticsPage) refreshDiagnosticsPage();
    });

    management->tabs->insertTab(1, launchSettingsScroll, tr("启动设置"));
    jvmPage = new JvmArgumentsPage(management->tabs);
    jvmPage->javaSelection = [this] { return effectiveJavaSelection(); };
    management->tabs->insertTab(2, jvmPage, tr("JVM 参数"));
    jvmPage->commit = [this](Instance &edited, QList<JvmArgConfig> entries) -> std::expected<void, QString> {
        const auto index = versions->currentIndex();
        if (!minecraft || index < 0 || index >= minecraft->instances.size() ||
            minecraft->instances.at(index).config != edited.config || !editArguments->isEnabled())
            return std::unexpected(tr("当前实例不可编辑，请重新选择实例。"));
        auto held = RunSessionManager::reserve(minecraft->dotMinecraftDirectory, edited.directory);
        if (!held) return std::unexpected(held.error());
        if (auto saved = edited.saveJvmArguments(std::move(entries)); !saved) return saved;
        const auto update = [&](DotMinecraft &root) {
            for (auto &instance : root.instances)
                if (instance.config == edited.config) instance.jvmArguments = edited.jvmArguments;
        };
        if (minecraft) update(*minecraft);
        for (auto &root : this->context.minecraftDirs)
            if (root.dotMinecraftDirectory == edited.minecraftDirectory) update(root);
        return {};
    };
    connect(management->tabs, &QTabWidget::currentChanged, this, [this] {
        if (management->tabs->currentWidget() == launchSettingsScroll) settingsStatus->clear();
    });
    contentTabs.createTab(tr("服务器"), serverPage);
    contentTabs.createTab(tr("启动诊断"), diagnosticsPage);
    contentTabs.setupTabView(tabs, stack);
    connect(tabs, &QTabBar::currentChanged, this, [this](int index) {
        auto *current = homeStack->widget(index);
        if (current == serverPage) {
            refreshServersPage(true);
        } else if (current == diagnosticsPage) {
            refreshDiagnosticsPage();
        }
    });
    rightLayout->addWidget(stack, 1);

    management->setupHome(right, workspace ? nullptr : launchPanel);

    launch = new QPushButton(tr("启动游戏"), launchPanel);
    launch->setObjectName("launchGame");
    launch->setMinimumHeight(50);
    launch->setDefault(true);
    launchHint = plainLabel(launchPanel, "launchHint");
    left->addWidget(launchHint);
    connect(updater, &LauncherUpdater::stateChanged, this, [this] {
        if (updater->state() == LauncherUpdater::State::Installed)
            setLaunchStatus(tr("启动器已更新，请退出并重新打开。"));
    });
    if (!context.requireInit && context.settings.checkLauncherUpdates)
        QTimer::singleShot(0, updater, &LauncherUpdater::check);
    status = plainLabel(launchPanel, "launchStatus");
    left->addWidget(status);
    error = plainLabel(launchPanel, "launchError");
    error->setTextInteractionFlags(Qt::TextSelectableByMouse);
    error->hide();
    left->addWidget(error);
    if (!workspace) left->addWidget(launch);

    connect(management, &InstanceManagementPage::directoryLoaded, this, &HomePage::directoryLoaded);
    connect(management, &InstanceManagementPage::instancesChanged, this, [this] {
        rebuildVersionList();
        selectVersion();
    });
    connect(management, &InstanceManagementPage::treeInstanceSelected, this, [this](const QString &name) {
        const int index = versions->findData(name);
        if (versions->currentIndex() == index) selectVersion();
        else versions->setCurrentIndex(index);
    });
    connect(management, &InstanceManagementPage::busyChanged, this, &HomePage::updateActions);
    connect(management, &InstanceManagementPage::rootsRefreshed, this, [this] {
        rebuildVersionList();
        updateActions();
    });
    connect(gameRoot, &QLineEdit::textChanged, this, &HomePage::updateActions);
    connect(versions, &QComboBox::currentIndexChanged, this, &HomePage::selectVersion);
    connect(onlineAccounts, &QComboBox::currentIndexChanged, this, &HomePage::updatePlayer);
    connect(onlineAccounts, &QComboBox::currentIndexChanged, settingsStatus, &QLabel::clear);
    connect(java, &QComboBox::currentTextChanged, settingsStatus, &QLabel::clear);
    connect(sandboxMode, &QCheckBox::clicked, this, &HomePage::updateActions);
    connect(sandboxMode, &QCheckBox::toggled, settingsStatus, &QLabel::clear);
    connect(graalVM, &QCheckBox::toggled, settingsStatus, &QLabel::clear);
#ifdef Q_OS_LINUX
    connect(primeRun, &QCheckBox::toggled, settingsStatus, &QLabel::clear);
#endif
    connect(graalVM, &QCheckBox::toggled, this, &HomePage::updateJavaHint);
    connect(backend, &QComboBox::currentIndexChanged, settingsStatus, &QLabel::clear);
    connect(java, &QComboBox::currentTextChanged, this, &HomePage::refreshLaunchOptions);
    connect(browseJava, &QPushButton::clicked, this, [this] {
        const auto path = QFileDialog::getExistingDirectory(this, tr("选择 Java 安装目录"), effectiveJavaSelection());
        if (!path.isEmpty()) java->setEditText(path);
    });
    connect(sessions, &RunSessionManager::javaRequired, this, [this](const QUuid &id, int major, bool updating) {
        javaQueue.append({id, major, updating});
        nextJavaRequest();
    });

    connectAuthentication();
    const auto updateBackendNote = [this] {
        const auto mode = LaunchModes::parse(backend->currentData().toString());
        if (!mode)
            backendNote->setText(tr("未知运行方式，请重新选择。"));
        else if (sandboxMode->isChecked())
#ifdef ZML_SANDBOX
            backendNote->setText(graalVM->isChecked() ? tr("沙盒不支持 GraalVM 原生镜像。") : tr("沙盒已选中。隔离失败时将停止启动。"));
#else
            backendNote->setText(tr("此构建不含沙盒，无法启动此实例。"));
#endif
        else if (graalVM->isChecked())
            backendNote->setText(tr("使用 GraalVM 时，运行监控只显示 CPU 和内存占用。"));
        else
            backendNote->setText(*mode == LaunchModes::Backend::Jni
                ? tr("ZML Host 在独立进程中运行游戏，可查看 Java 堆内存和垃圾回收情况。")
                : tr("日常游玩推荐，可查看 CPU 和内存占用。"));
        updateActions();
    };
    connect(backend, &QComboBox::currentIndexChanged, this, updateBackendNote);
    connect(sandboxMode, &QCheckBox::toggled, this, updateBackendNote);
    connect(graalVM, &QCheckBox::toggled, this, updateBackendNote);
    updateBackendNote();
    connect(launch, &QPushButton::clicked, this, [this] {
        if (authSession->isBusy() && refreshing.runId.isNull()) cancelAuthentication();
        else if (auto *entry = selectedRun(); entry && entry->active()) sessionViews->confirmStop(entry);
        else launchGame();
    });
    connect(sessions, &RunSessionManager::refreshRequired, this, [this](const QUuid &id, const QUuid &account) {
        refreshQueue.append({id, account});
        nextRefresh();
    });
    connect(sessions, &RunSessionManager::gameStarted, this, [this](const QString &path) {
        const QDir game(path);
        auto *session = sessions->find(game);
        if (!session) return;
        const auto update = [&](DotMinecraft &root) {
            for (auto &instance : root.instances) {
                if (instance.directory != game) continue;
                instance.lastOpenedMs = session->controller().lastProcessStartedMs();
                return true;
            }
            return false;
        };
        for (auto &root : this->context.minecraftDirs) update(root);
        if (minecraft && update(*minecraft) && management->tree) management->tree->refresh();
    });
    connect(sessions, &RunSessionManager::instanceResolved, this, [this](const Instance &resolved) {
        if (!resolved.usingVersion) return;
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
        if (minecraft && minecraft->dotMinecraftDirectory == resolved.minecraftDirectory) update(*minecraft);
        for (auto &root : this->context.minecraftDirs)
            if (root.dotMinecraftDirectory == resolved.minecraftDirectory) update(root);
        refreshJava(false);
    });
    connect(sessions, &RunSessionManager::installationStateChanged, this, &HomePage::updateActions);
    connect(sessions, &RunSessionManager::sessionPrepared, this, &HomePage::refreshSession);
    connect(sessions, &RunSessionManager::sessionChanged, this, &HomePage::refreshSession);
    connect(sessions, &RunSessionManager::sessionRemoved, this, [this](RunSession *entry) {
        if (entry->instancePath() == workingDirectory->text()) {
            error->hide();
            setLaunchStatus(tr("已移除这次运行的记录。"));
        }
    });
    connect(sessions, &RunSessionManager::sessionFinished, this, [this](const QUuid &id) {
        refreshQueue.removeIf([&](const auto &request) { return request.runId == id; });
        javaQueue.removeIf([&](const auto &request) { return request.runId == id; });
        if (refreshing.runId == id && authSession->isBusy()) cancelAuthentication();
        if (closing) continueClosing();
        updateActions();
    });
    refreshJava(context.settings.scanJavaOnStartup);
    QPointer<HomePage> guard(this);
    context.whenOnlineProfilesReady([guard](bool ok, const QString &err) {
        if (guard) guard->handleOnlineProfilesReady(ok, err);
    });
    updatePlayer();
    directoryLoaded();
    if (workspace) registerWorkspace(*workspace, launchPanel);
    updateActions();
}

void HomePage::registerWorkspace(TabManager &tabs, QWidget *panel) {
    setObjectName("launchHome");
    setProperty("standaloneCards", true);
    tabs.createTab(tr("首页"), this, TabManager::Entry::Tab, LauncherIcon::make(LauncherIcon::Home));
    // 将原有面板交给主窗口，保持目录、实例树和运行会话各自只有一份。
    auto *runtime = management->runtimePage;
    management->sidebarLayout->parentWidget()->hide();
    tabs.banner = guide;
    tabs.sidebar = management->navigation;
    tabs.sidebarPages = {this, management, runtime, management->resourceTabs};
    tabs.createTab(tr("实例管理"), management, TabManager::Entry::Tab, LauncherIcon::make(LauncherIcon::Instance));
    tabs.createTab(tr("运行管理"), runtime, TabManager::Entry::Tab, LauncherIcon::make(LauncherIcon::Activity));
    tabs.createTab(tr("资源管理"), management->resourceTabs, TabManager::Entry::Tab, LauncherIcon::make(LauncherIcon::Folder));
    connect(management->newButton, &QPushButton::clicked, this, [this] {
        workspace->selectTab(management);
        updateGettingStarted();
    });
    connect(management->importButton, &QPushButton::clicked, this, [this] { workspace->selectTab(management); });
    connect(guideButton, &QToolButton::clicked, this, [this] { workspace->selectTab(this); });

    auto *column = static_cast<QVBoxLayout *>(layout());
    column->setContentsMargins(22, 10, 10, 46);
    column->addStretch();
    auto *eyebrow = new QLabel("MINECRAFT   /   JAVA EDITION", this);
    eyebrow->setStyleSheet("color:#cffaf1; font-size:12px; font-weight:700; letter-spacing:2px;");
    column->addWidget(eyebrow);
    heroTitle = new QLabel(this);
    heroTitle->setTextFormat(Qt::PlainText);
    heroTitle->setWordWrap(true);
    heroTitle->setStyleSheet("color:white; font-size:42px; font-weight:800;");
    column->addWidget(heroTitle);
    heroDetails = new QLabel(this);
    heroDetails->setTextFormat(Qt::PlainText);
    heroDetails->setWordWrap(true);
    heroDetails->setStyleSheet("color:#e4f2f6; font-size:16px;");
    column->addWidget(heroDetails);
    panel->setObjectName("launchControls");
    panel->setAttribute(Qt::WA_StyledBackground);
    panel->layout()->setContentsMargins(12, 10, 12, 12);
    panel->setStyleSheet("QWidget#launchControls {background:rgba(5,16,29,85);border-radius:18px;}"
                         "QLabel {color:white;} QLabel#launchError {color:#ffbaba;}"
                         "QPushButton#launchGame {font-size:18px;font-weight:bold;border-radius:16px;}"
                         "QPushButton#launchGame:disabled {background:rgba(233,246,255,185);color:#354258;}"
                         "QToolButton {background:rgba(20,31,45,175);color:white;border-radius:16px;}"
                         "QToolButton:hover {background:rgba(78,109,130,225);}");
    auto *row = new QHBoxLayout;
    row->setSpacing(12);
    launch->setMinimumSize(210, 56);
    row->addWidget(launch);
    auto *options = new QToolButton(panel);
    options->setIcon(LauncherIcon::make(LauncherIcon::General, options));
    options->setObjectName("openLaunchSettings");
    options->setToolTip(tr("启动设置"));
    options->setAccessibleName(options->toolTip());
    options->setIconSize({24,24});
    options->setFixedSize(56,56);
    options->setCursor(Qt::PointingHandCursor);
    row->addWidget(options);
    row->addStretch();
    connect(options, &QToolButton::clicked, this, &HomePage::showLaunchSettings);
    static_cast<QVBoxLayout *>(panel->layout())->addLayout(row);
    column->addWidget(panel);
}

HomePage::~HomePage() {
    // 安装器先销毁，让下载管理器继续持有尚未结束的下载及其暂存目录。
    if (closeWindow) closeWindow->removeEventFilter(this);
    delete sessions;
    delete installer;
    if (!workspace) delete management;
}

void HomePage::reloadDirectory(const QString &path) {
    if (navigationBusy()) {
        pendingReload = path;
        return;
    }
    pendingReload.clear();
    management->selectDirectory(path);
}

void HomePage::handleOnlineProfilesReady(bool ok, const QString &err) {
    reloadingAccounts = false;
    loadingAccounts = !ok;
    onlineLoadFailed = !ok;
    refreshOnlineAccounts();
    authStatus->setText(ok ? QString{} : accountHint() + (err.isEmpty() ? QString{} : '\n' + err));
    selectVersion();
    emit accountsStateChanged();
}

void HomePage::openLauncherSettings() {
    emit settingsRequested(QStringLiteral("general"));
}

void HomePage::showGettingStarted() {
    guideButton->hide();
    guide->resetSelection();
    guide->show();
    updateGettingStarted();
}

void HomePage::showLaunchSettings() {
    management->tabs->setCurrentWidget(launchSettingsScroll);
    if (workspace) workspace->selectTab(management);
}

void HomePage::updateGettingStarted() {
    if (guide->isHidden()) return;
    const bool instanceBusy = management->busy || repairTarget;
    const bool accountBusy = savingAccounts || authSession->isBusy() || reloadingAccounts ||
                             (loadingAccounts && !onlineLoadFailed);
    const bool directoryReady = directoryMatchesInput();
    const bool creating = management->creating && management->tabs->currentWidget() == management->settings &&
                          (!workspace || management->isVisible());
    const bool instanceReady = directoryReady && versions->currentIndex() >= 0;
    const bool accountReady = !onlineLoadFailed && onlineAccounts->currentIndex() >= 0;
    int suggested = 4;
    if (instanceBusy) suggested = 2;
    else if (accountBusy) suggested = 3;
    else if (!directoryReady) suggested = 1;
    else if (creating || !instanceReady) suggested = 2;
    else if (!accountReady) suggested = 3;

    const int step = guide->selectStep(suggested);
    if (step == 1) {
        guide->setContent(tr("选择游戏目录"),
                          tr("输入路径后点「加载目录」，或在常规设置中选择存放游戏的文件夹。"),
                          tr("设置目录"), [this] { openLauncherSettings(); });
    } else if (step == 2) {
        if (instanceBusy) {
            guide->setContent(tr("正在处理实例"), tr("请等待当前操作完成。下载进度可以在「下载中心」查看。"));
        } else if (!directoryReady) {
            guide->setContent(tr("选择游戏实例"), tr("加载游戏目录后，可以新建实例、导入整合包或选择已有实例。"));
        } else if (creating) {
            guide->setContent(tr("创建游戏实例"),
                              tr("填好名称，选择 Minecraft 版本，再点「创建并安装」。玩原版时，模组加载器全部保留为「无」。"));
        } else if (!versions->count()) {
            guide->setContent(tr("创建第一个游戏实例"),
                              tr("每个实例都有独立的存档和模组。可以从原版开始，也可以在右侧导入整合包。"),
                              tr("新建实例"), [this] {
                // 返回填写中的表单时保留名称和版本选择。
                if (management->creating) management->tabs->setCurrentWidget(management->settings);
                else management->newButton->click();
                if (workspace) workspace->selectTab(management);
                updateGettingStarted();
                management->instanceName->setFocus();
            });
        } else {
            guide->setContent(tr("选择游戏实例"),
                              tr("双击右侧的实例名称，或在「启动设置」中选择要玩的实例。"),
                              tr("选择实例"), [this] {
                showLaunchSettings();
                versions->setFocus();
            });
        }
    } else if (step == 3) {
        if (accountBusy) {
            guide->setContent(tr("正在处理微软账号"), tr("请等待账号读取或登录完成。"));
        } else if (onlineLoadFailed || !onlineAccounts->count()) {
            guide->setContent(onlineLoadFailed ? tr("重新读取微软账号") : tr("登录微软账号"),
                              onlineLoadFailed ? accountHint()
                                  : tr("请登录拥有 Minecraft Java 版的微软账号。登录成功后，点左侧「首页」继续。"),
                              tr("游戏账号"), [this] { emit settingsRequested(QStringLiteral("accounts")); });
        } else {
            guide->setContent(tr("选择微软账号"), tr("请在「启动设置」中选择微软账号。"), tr("选择账号"), [this] {
                showLaunchSettings();
                onlineAccounts->setFocus();
            });
        }
    } else if (!instanceReady || !accountReady) {
        guide->setContent(tr("启动游戏"), tr("选择游戏实例和微软账号后，点击左下角「启动游戏」。Java 默认按游戏版本自动匹配。"));
    } else if (const auto *entry = selectedRun(); entry && entry->active()) {
        guide->setContent(tr("查看运行状态"), tr("在「运行管理」中查看游戏日志和运行监控。"));
    } else if (!launch->isEnabled()) {
        guide->setContent(tr("检查启动条件"), tr("在「启动诊断」中检查实例的游戏版本、Java 和账号。"),
                          tr("启动诊断"), [this] {
            if (!workspace) management->tabs->setCurrentWidget(management->runtimePage);
            openDiagnostics();
        });
    } else {
        guide->setContent(tr("启动游戏"),
                          tr("点击左下角「启动游戏」。Java 默认按游戏版本自动匹配，也可以在「启动设置」中指定。"),
                          tr("启动设置"), [this] { showLaunchSettings(); });
    }
}

bool HomePage::canModifyGlobalSettings() const {
    return !isBusy() && !management->hasActiveWork() && !(installer && installer->isInstalling()) &&
           !javaPrompt && !exitPrompt && !(backgroundActive && backgroundActive());
}

QString HomePage::currentMinecraftDirectory() const {
    return minecraft ? minecraft->dotMinecraftDirectory.path() : QString{};
}

QString HomePage::selectedInstanceDirectory() const {
    const auto index = versions->currentIndex();
    if (!minecraft || index < 0 || index >= minecraft->instances.size()) return {};
    return minecraft->instances.at(index).directory.path();
}

bool HomePage::openInstanceSettingsFor(const QString &root, const QString &game, const FileIdentity &identity) {
    // 切换选择须由用户先确认，不能把同名实例或相同版本当作目标。
    const auto stillPresent = [&] {
        const auto id = directoryIdentity(QFileInfo(game).filesystemFilePath());
        if (!id || *id != identity || navigationBusy() || management->hasActiveWork()) return false;
        for (const auto &mc : std::as_const(context.minecraftDirs)) {
            if (mc.dotMinecraftDirectory.absolutePath() != root) continue;
            for (const auto &instance : mc.instances)
                if (instance.directory.absolutePath() == game) return true;
        }
        return false;
    };
    if (!stillPresent()) return false;
    if (currentMinecraftDirectory() != root) reloadDirectory(root);
    if (!minecraft || currentMinecraftDirectory() != root || !stillPresent()) return false;
    const auto index = versions->findData(QDir(game).dirName());
    if (index < 0 || index >= minecraft->instances.size() ||
        minecraft->instances.at(index).directory.absolutePath() != game) return false;
    versions->setCurrentIndex(index);
    if (selectedInstanceDirectory() != game) return false;
    // 进入启动设置，不触发版本安装页的在线清单刷新。
    showLaunchSettings();
    return true;
}

AccountsSettingsSection::Access HomePage::accountsSettingsAccess() const {
    AccountsSettingsSection::Access access;
    access.writable = !loadingAccounts && !reloadingAccounts && canModifyGlobalSettings();
    access.canRetryLoad = onlineLoadFailed && !reloadingAccounts && canModifyGlobalSettings();
    access.savingProfiles = savingAccounts;
    if (!settingsAuthRequest.isNull() && authSession->isBusy() && !savingAccounts && refreshing.runId.isNull())
        access.cancellableRequest = settingsAuthRequest;
    return access;
}

bool HomePage::startSettingsAuth(QUuid request, QUuid target, AccountsSettingsSection::AuthDone done) {
    if (request.isNull() || !done || loadingAccounts || reloadingAccounts || savingAccounts ||
        !canModifyGlobalSettings() || authSession->isBusy() || !settingsAuthRequest.isNull() ||
        !refreshing.runId.isNull())
        return false;
    if (!target.isNull()) {
        int matchIndex = -1;
        for (int i = 0; i < context.OnlineProfiles.size(); ++i) {
            if (context.OnlineProfiles.at(i).uuid != target) continue;
            if (matchIndex >= 0) return false;
            matchIndex = i;
        }
        if (matchIndex < 0 || context.OnlineProfiles.at(matchIndex).refreshToken.isEmpty())
            return false;
        settingsAuthRequest = request;
        settingsAuthTarget = target;
        settingsAuthDone = std::move(done);
        auto &profile = context.OnlineProfiles[matchIndex];
        profile.invalidateSession();
        refreshOnlineAccounts();
        authSession->refresh(profile);
        updateActions();
        emit accountsStateChanged();
        return true;
    }
    settingsAuthRequest = request;
    settingsAuthTarget = QUuid{};
    settingsAuthDone = std::move(done);
    authSession->signIn();
    updateActions();
    emit accountsStateChanged();
    return true;
}

bool HomePage::cancelSettingsAuth(QUuid request) {
    if (request.isNull() || request != settingsAuthRequest || !authSession->isBusy() ||
        savingAccounts || !refreshing.runId.isNull())
        return false;
    settingsAuthDone = {};
    cancelAuthentication();
    return !authSession->isBusy();
}

bool HomePage::removeSettingsAccount(QUuid target, std::function<void(bool)> done) {
    if (target.isNull() || !done || loadingAccounts || reloadingAccounts || savingAccounts ||
        !canModifyGlobalSettings())
        return false;
    const bool found = std::any_of(context.OnlineProfiles.cbegin(), context.OnlineProfiles.cend(),
        [&](const MicrosoftOnlineProfile &entry) { return entry.uuid == target; });
    if (!found) return false;
    savingAccounts = true;
    const auto previous = context.OnlineProfiles;
    context.OnlineProfiles.removeIf([&](const MicrosoftOnlineProfile &entry) {
        return entry.uuid == target;
    });
    refreshOnlineAccounts();
    emit accountsStateChanged();
    QPointer<HomePage> guard(this);
    context.saveOnlineProfiles([guard, target, previous, done = std::move(done)](bool ok, const QString &err) mutable {
        if (!guard) return;
        guard->savingAccounts = false;
        if (!ok) {
            if (!guard->context.lastOnlineProfilesCommitted())
                guard->context.OnlineProfiles = previous;
            guard->refreshOnlineAccounts();
            guard->authStatus->setText(tr("移除微软账号失败：%1").arg(err));
        } else {
            guard->setPlayerSkin(target, {});
            guard->refreshOnlineAccounts();
            guard->authStatus->setText(tr("已移除所选微软账号。"));
        }
        guard->updateActions();
        emit guard->accountsStateChanged();
        done(ok);
    });
    return true;
}

bool HomePage::retryOnlineProfilesLoad() {
    if (!onlineLoadFailed || reloadingAccounts || !canModifyGlobalSettings())
        return false;
    reloadingAccounts = true;
    if (!context.reloadOnlineProfiles()) {
        reloadingAccounts = false;
        return false;
    }
    authStatus->setText(accountHint());
    updatePlayer();
    QPointer<HomePage> guard(this);
    context.whenOnlineProfilesReady([guard](bool ok, const QString &err) {
        if (guard) guard->handleOnlineProfilesReady(ok, err);
    });
    updateActions();
    emit accountsStateChanged();
    return true;
}

void HomePage::applyGeneralSettingsChange() {
    refreshJava(false);
    reloadDirectory(context.initialGameDirectory());
    emit gameDirectorySaved(context.initialGameDirectory());
    emit launcherSettingsChanged();
}

void HomePage::applyJavaSettingsChange() {
    refreshJava(false);
    emit launcherSettingsChanged();
}

void HomePage::applyDefaultAccountChange() {
    if (minecraft && versions->currentIndex() >= 0 && versions->currentIndex() < minecraft->instances.size()) {
        const auto &instance = minecraft->instances.at(versions->currentIndex());
        if (instance.selectedOnlineAccount.isEmpty()) {
            const auto &account = context.settings.defaultAccount;
            const QSignalBlocker blocker(onlineAccounts);
            onlineAccounts->setCurrentIndex(account.isEmpty() ? (onlineAccounts->count() ? 0 : -1)
                                                              : onlineAccounts->findData(account));
        }
    } else if (!context.settings.defaultAccount.isEmpty()) {
        const QSignalBlocker blocker(onlineAccounts);
        onlineAccounts->setCurrentIndex(onlineAccounts->findData(context.settings.defaultAccount));
    }
    updatePlayer();
    emit launcherSettingsChanged();
}

void HomePage::notifyLauncherSettingsChanged() {
    emit launcherSettingsChanged();
}

void HomePage::notifySettingsAccessChanged() {
    emit settingsAccessChanged();
}

void HomePage::openJavaRuntime(QWidget *parent, int major, JavaRuntimeDialog::Mode mode, const QUuid &runId) {
    if (mode == JavaRuntimeDialog::Mode::Manage && isBusy()) return;
    if (major <= 0) {
        major = 21;
        if (minecraft && versions->currentIndex() >= 0 && versions->currentIndex() < minecraft->instances.size()) {
            const auto &instance = minecraft->instances.at(versions->currentIndex());
            if (instance.usingVersion) {
                const auto target = zml::java::targetFor(context, instance.usingVersion->javaRequirement());
                if (target) major = target->major;
            }
        }
    }
    auto *dialog = new JavaRuntimeDialog(context, downloads, major, mode, parent);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    connect(dialog, &JavaRuntimeDialog::runtimeAdded, this, [this](const QString &home) {
        emit javaRuntimeAdded(home);
        refreshJava(false);
        emit launcherSettingsChanged();
    });
    if (mode != JavaRuntimeDialog::Mode::Manage) {
        javaPrompt = dialog;
        emit settingsAccessChanged();
        if (const auto *entry = sessions->find(runId)) {
            dialog->setWindowTitle(tr("%1 · %2").arg(entry->name(), dialog->windowTitle()));
            if (auto added = zml::downloads::forInstance(downloads, QDir(entry->instancePath())))
                connect(dialog, &JavaRuntimeDialog::taskAdded, dialog, std::move(added));
        }
        connect(dialog, &QDialog::finished, this, [this, runId, dialog, major](int result) {
            if (javaPrompt != dialog) return;
            javaPrompt.clear();
            emit settingsAccessChanged();
            if (result == QDialog::Accepted) {
                const auto message = dialog->updateError();
                sessions->resumeAfterJava(runId, message);
                // 同版本的其他实例复用已经登记的 Java，不重复下载。失败回退仅属于本次请求。
                if (message.isEmpty()) {
                    const auto waiting = javaQueue;
                    javaQueue.removeIf([major](const auto &request) { return request.major == major; });
                    for (const auto &request : waiting)
                        if (request.major == major) sessions->resumeAfterJava(request.runId);
                }
            } else sessions->stop(runId);
            QTimer::singleShot(0, this, &HomePage::nextJavaRequest);
        });
        connect(sessions, &RunSessionManager::sessionFinished, dialog, [dialog, runId](const QUuid &id) {
            if (id == runId && dialog->isVisible()) dialog->reject();
        });
        // 非模态允许选择其他实例，也允许停止其他已经运行的游戏。
        dialog->show();
    } else dialog->open();
    if (mode == JavaRuntimeDialog::Mode::Update ||
        (mode == JavaRuntimeDialog::Mode::Missing && context.settings.autoInstallJava))
        dialog->start();
}

void HomePage::nextJavaRequest() {
    if (javaPrompt || closing) return;
    while (!javaQueue.isEmpty()) {
        const auto request = javaQueue.takeFirst();
        const auto *entry = sessions->find(request.runId);
        if (!entry || entry->phase() != RunSession::Phase::InstallingJava) continue;
        openJavaRuntime(this, request.major,
                        request.updating ? JavaRuntimeDialog::Mode::Update : JavaRuntimeDialog::Mode::Missing,
                        request.runId);
        return;
    }
}

void HomePage::editJvmArguments() {
    if (navigationBusy() || !minecraft || versions->currentIndex() < 0) return;
    management->tabs->setCurrentWidget(jvmPage);
}

void HomePage::directoryLoaded() {
    error->hide();
    rebuildVersionList();
    if (minecraft)
        backend->setCurrentIndex(backend->findData(minecraft->launchMode));
    if (!minecraft && !gameRoot->text().trimmed().isEmpty())
        setLaunchStatus(tr("无法打开游戏目录，请检查路径和读写权限，或选择其他目录。"));
    else if (!minecraft)
        setLaunchStatus(tr("点击「浏览…」选择已有的游戏目录，或点击「新建目录…」。"));
    else if (versions->count() == 0)
        setLaunchStatus(tr("点击「新建实例」选择游戏版本，或导入整合包。"));
    else
        setLaunchStatus({});
    selectVersion();
}

void HomePage::rebuildVersionList() {
    const QSignalBlocker blocker(versions);
    versions->clear();
    if (!minecraft) return;
    for (const auto &instance : std::as_const(minecraft->instances)) {
        auto text = instance.name();
        if (instance.versionError) text = tr("%1（版本读取失败）").arg(text);
        versions->addItem(text, instance.name());
        versions->setItemData(versions->count() - 1, Qt::convertFromPlainText(text), Qt::ToolTipRole);
    }
    versions->setCurrentIndex(versions->findData(minecraft->selectedInstance));
}

void HomePage::refreshInstances(const DotMinecraft &root, const QString &restoredName) {
    if (!minecraft || minecraft->dotMinecraftDirectory != root.dotMinecraftDirectory) return;
    management->refreshInstances(root, restoredName);
    rebuildVersionList();
    if (!restoredName.isEmpty() && minecraft->selectedInstance == restoredName)
        selectVersion();
    else
        updateActions();
}

void HomePage::selectVersion() {
    settingsStatus->clear();
    if (!minecraft || versions->currentIndex() < 0 || versions->currentIndex() >= minecraft->instances.size()) {
        workingDirectory->clear();
        workingDirectory->setToolTip({});
        if (auto *form = qobject_cast<QFormLayout *>(settings->layout()))
            form->setRowVisible(workingDirectory, false);
        sandboxMode->setChecked(false);
        graalVM->setChecked(false);
#ifdef Q_OS_LINUX
        primeRun->setChecked(false);
#endif
        if (!context.settings.defaultAccount.isEmpty())
            onlineAccounts->setCurrentIndex(onlineAccounts->findData(context.settings.defaultAccount));
        updateJavaHint();
        updateActions();
        emit selectedInstanceChanged({});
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
        if (management->tree) management->tree->refresh();
        management->editInstance(name);
    }
    workingDirectory->setText(instance.directory.absolutePath());
    workingDirectory->setToolTip(Qt::convertFromPlainText(workingDirectory->text()));
    if (auto *form = qobject_cast<QFormLayout *>(settings->layout()))
        form->setRowVisible(workingDirectory, true);
    refreshJava(false);
    sandboxMode->setChecked(instance.useSandbox);
    graalVM->setChecked(instance.useGraalVM);
#ifdef Q_OS_LINUX
    primeRun->setChecked(instance.usePrimeRun);
#endif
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
    if (auto *entry = selectedRun()) {
        sessionViews->select(entry);
        refreshSession(entry);
    } else if (instance.versionError) showError(instance.versionError->message, instance.versionError->path);
    else {
        error->hide();
        setLaunchStatus({});
    }
    updateActions();
    emit selectedInstanceChanged(instance.directory.path());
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
    const auto text = java->currentText().isEmpty() ? java->lineEdit()->placeholderText() : java->currentText();
    java->setToolTip(Qt::convertFromPlainText(text));
    java->setAccessibleDescription(text);
    javaAutoHint->show();
    const auto index = versions->currentIndex();
    const auto *version = minecraft && index >= 0 && index < minecraft->instances.size()
        ? minecraft->instances.at(index).usingVersion.get() : nullptr;
    const auto requirement = version ? version->javaRequirement() : JavaRequirement{};
    if (graalVM->isChecked()) {
        auto hint = tr("首次运行会收集编译所需的数据，正常退出游戏后开始编译。需要 GraalVM Native Image 和 C 编译工具。");
        if (requirement.exact()) hint += tr("构建所需 Java %1。").arg(requirement.label());
        javaAutoHint->setText(hint);
        return;
    }
    const auto manual = effectiveJavaSelection();
    if (!version || (!manual.isEmpty() && !requirement.exact())) {
        javaAutoHint->clear();
        javaAutoHint->hide();
        return;
    }
    if (!manual.isEmpty()) {
        QDir home(manual);
        if (const QFileInfo info(manual); info.isFile()) {
            home = QFileInfo(info.canonicalFilePath()).dir();
            if (home.dirName().compare("bin", Qt::CaseInsensitive) == 0) home.cdUp();
        }
        const auto compatible = JvmScanner::selectBest({{home, {}, {}}}, requirement, context.cpuArch);
        javaAutoHint->setText((compatible ? tr("指定的 Java 符合要求（%1）。")
                                         : tr("指定的 Java 不可用或不兼容。需要 Java %1。")).arg(requirement.label()));
    } else if (const auto matched = context.findCompatibleJvm(requirement)) {
        javaAutoHint->setText(tr("自动匹配（Java %1）：%2 · %3")
                                  .arg(requirement.label(), matched->name, matched->path.absolutePath()));
    } else if (const auto target = zml::java::targetFor(context, requirement); !target) {
        javaAutoHint->setText(target.error());
    } else {
        javaAutoHint->setText((context.settings.autoInstallJava
            ? tr("需要 Java %1，启动时会自动安装 Java %2。")
            : tr("需要 Java %1，启动时会询问是否安装 Java %2。")).arg(requirement.label()).arg(target->major));
    }
}

void HomePage::refreshJava(bool scan) {
    if (scan && navigationBusy()) return;
    const auto previous = effectiveJavaSelection();
    if (scan) context.scanJvm();
    const QSignalBlocker blocker(java);
    java->clear();
    java->addItem(tr("自动按版本匹配"), QString{});
    const auto index = versions->currentIndex();
    const auto *version = minecraft && index >= 0 && index < minecraft->instances.size()
        ? minecraft->instances.at(index).usingVersion.get() : nullptr;
    const auto requirement = version ? version->javaRequirement() : JavaRequirement{};
    for (const auto &runtime : context.jvmList) {
        if (requirement.exact() && !JvmScanner::selectBest({runtime}, requirement, context.cpuArch)) continue;
        java->addItem(runtime.path.absolutePath(), runtime.path.absolutePath());
        const auto hint = runtime.name + " (" + runtime.version + ")\n" + runtime.path.absolutePath();
        java->setItemData(java->count() - 1, Qt::convertFromPlainText(hint), Qt::ToolTipRole);
    }
    if (!previous.isEmpty()) java->setEditText(previous);
    else java->setCurrentIndex(0);
    updateJavaHint();
    updateActions();
    if (scan) emit launcherSettingsChanged();
}

void HomePage::refreshOnlineAccounts(const QUuid &selectUuid) {
    const QString previous = selectUuid.isNull()
                                 ? onlineAccounts->currentData().toString()
                                 : selectUuid.toString(QUuid::Id128);
    const bool keepEmpty = selectUuid.isNull() && onlineAccounts->count() && onlineAccounts->currentIndex() < 0;
    const QSignalBlocker blocker(onlineAccounts);
    onlineAccounts->clear();
    for (const auto &profile : context.OnlineProfiles) {
        const QString id = profile.uuid.toString(QUuid::Id128);
        const QString state = !profile.launchAccount()
                                  ? tr("需刷新登录")
                                  : tr("已就绪");
        const auto text = tr("%1（%2）").arg(profile.username, state);
        onlineAccounts->addItem(text, id);
        onlineAccounts->setItemData(onlineAccounts->count() - 1, profile.username, Qt::UserRole + 1);
        onlineAccounts->setItemData(onlineAccounts->count() - 1, Qt::convertFromPlainText(text), Qt::ToolTipRole);
    }
    if (keepEmpty) onlineAccounts->setCurrentIndex(-1);
    else if (!previous.isEmpty()) onlineAccounts->setCurrentIndex(onlineAccounts->findData(previous));
    updatePlayer();
    updateActions();
}

bool HomePage::isBusy() const {
    // 全局设置、账号增删和版本修复必须等待所有会话结束。
    return closing || sessions->activeCount() || sessions->isInstalling() ||
           authSession->isBusy() || savingAccounts || repairTarget;
}

bool HomePage::navigationBusy() const {
    // 会话自己的登录、下载和准备都只引用启动快照，不锁住其他实例的选择。
    return closing || repairTarget || management->busy || (refreshing.runId.isNull() && (authSession->isBusy() || savingAccounts));
}

bool HomePage::directoryMatchesInput() const {
    if (!minecraft) return false;
    const auto path = QFileInfo(gameRoot->text().trimmed()).canonicalFilePath();
    return !path.isEmpty() && path == minecraft->dotMinecraftDirectory.canonicalPath();
}

bool HomePage::canLaunchSelected() const {
    const auto *entry = selectedRun();
    if (navigationBusy() || (entry && entry->active()) || savingAccounts || loadingAccounts)
        return false;
    const auto index = versions->currentIndex();
    if (!directoryMatchesInput() || index < 0 || index >= minecraft->instances.size())
        return false;
    if (onlineAccounts->currentIndex() < 0 || !LaunchModes::parse(backend->currentData().toString()))
        return false;
    const auto &instance = minecraft->instances.at(index);
    return instance.usingVersion ||
           (!instance.versionAsInstance && !instance.requiredVersion.minecraftVersion.isEmpty());
}

RunSession *HomePage::selectedRun() const {
    const auto index = versions->currentIndex();
    if (!minecraft || index < 0 || index >= minecraft->instances.size()) return nullptr;
    return sessions->find(minecraft->instances.at(index).directory);
}

void HomePage::refreshSession(RunSession *entry) {
    if (entry == selectedRun()) {
        if (entry->error().isEmpty()) {
            error->hide();
            setLaunchStatus(entry->status());
        } else showError(entry->error(), entry->errorPath());
    }
    updateActions();
}

void HomePage::showEvent(QShowEvent *event) {
    updateAvatar();
    QWidget::showEvent(event);
    updateGettingStarted();
    if (closeWindow == window()) return;
    if (closeWindow) closeWindow->removeEventFilter(this);
    closeWindow = window();
    closeWindow->installEventFilter(this);
}

bool HomePage::pendingWork() const {
    return sessions->activeCount() || sessions->isInstalling() || repairTarget || savingAccounts || management->hasActiveWork() ||
           (backgroundActive && backgroundActive());
}

void HomePage::continueClosing() {
    if (!closing || !closeWindow || closeScheduled) return;
    // 先让 gameExited 的所有接收方登记退出快照或同步，再判断是否可以关闭。
    closeScheduled = true;
    QTimer::singleShot(closeProgress ? 120 : 0, this, [this] {
        closeScheduled = false;
        if (!closing || !closeWindow) return;
        if (!pendingWork()) {
            if (closeProgress) {
                closeProgress->hide();
                closeProgress->deleteLater();
                closeProgress.clear();
            }
            closeWindow->close();
            return;
        }
        if (!closeProgress) {
            auto *progress = new QProgressDialog(tr("正在等待游戏、安装或自动任务安全结束…"),
                                                  tr("取消退出"), 0, 0, closeWindow);
            progress->setWindowTitle(tr("正在退出"));
            progress->setObjectName("waitingForLauncherTasks");
            progress->setWindowModality(Qt::NonModal);
            progress->setMinimumDuration(0);
            closeProgress = progress;
            connect(progress, &QProgressDialog::canceled, this, [this, progress] {
                closing = false;
                closeProgress.clear();
                progress->deleteLater();
                updateActions();
            });
            progress->show();
        }
        continueClosing();
    });
}

bool HomePage::eventFilter(QObject *watched, QEvent *event) {
    if (watched != closeWindow || event->type() != QEvent::Close || (!pendingWork() && !exitPrompt))
        return QWidget::eventFilter(watched, event);
    event->ignore();
    if (closing || exitPrompt) return true;
    if (!sessions->activeCount()) {
        closing = true;
        updateActions();
        continueClosing();
        return true;
    }
    auto *question = new QMessageBox(QMessageBox::Warning, tr("退出并停止所有游戏？"),
        tr("有 %1 个实例正在启动或运行。退出启动器会取消启动并停止所有游戏，未保存的进度可能丢失。")
            .arg(locale().toString(sessions->activeCount())), QMessageBox::Yes | QMessageBox::Cancel, closeWindow);
    exitPrompt = question;
    question->setObjectName("confirmCloseSessions");
    question->button(QMessageBox::Yes)->setText(tr("停止游戏并退出"));
    question->button(QMessageBox::Cancel)->setText(tr("取消退出"));
    question->setAttribute(Qt::WA_DeleteOnClose);
    question->setDefaultButton(QMessageBox::Cancel);
    connect(question, &QDialog::finished, this, [this](int result) {
        exitPrompt.clear();
        if (result != QMessageBox::Yes || !closeWindow) {
            emit settingsAccessChanged();
            return;
        }
        closing = true;
        updateActions();
        sessions->stopAll();
        continueClosing();
    });
    question->open();
    emit settingsAccessChanged();
    return true;
}

QString HomePage::accountHint() const {
    if (onlineLoadFailed && !reloadingAccounts)
        return tr("无法读取微软账号。请检查系统钥匙串，再到「账户中心」点击「重新读取账号」。");
    if (loadingAccounts) return tr("正在读取微软账号…");
    if (onlineAccounts->count() == 0) return tr("请先在「账户中心」登录拥有 Minecraft Java 版的微软账号。");
    if (onlineAccounts->currentIndex() < 0) return tr("请在「启动设置」中选择微软账号。");
    return {};
}

static QString avatarPath(const AppContext &context, QUuid player) {
    return context.launcherProfileDir.filePath("avatars/" + player.toString(QUuid::Id128) + ".png");
}

static QIcon avatarIcon(const QPixmap &face) {
    return QIcon(face.scaled(32, 32, Qt::KeepAspectRatio, Qt::FastTransformation));
}

void HomePage::fetchAvatar(QUuid player, const QJsonValue &skins) {
    if (!workspace || !skins.isArray()) return;
    if (auto *old = avatarRequests.take(player)) {
        old->cancel();
        old->deleteLater();
    }
    auto *request = new SkinService(this);
    avatarRequests.insert(player, request);
    connect(request, &SkinService::loaded, this, [this, player](const QImage &image) {
        setPlayerSkin(player, image);
    });
    connect(request, &SkinService::failed, this, [this, player, request] {
        if (avatarRequests.value(player) == request) avatarRequests.remove(player);
        request->deleteLater();
    });
    request->loadTexture(skins);
}

void HomePage::setPlayerSkin(QUuid player, const QImage &skin) {
    if (player.isNull()) return;
    // 手动换肤优先于登录时发起的头像下载。
    if (auto *request = avatarRequests.take(player)) {
        request->cancel();
        request->deleteLater();
    }
    const auto path = avatarPath(context, player);
    if (skin.isNull()) {
        avatars.remove(player);
        QFile::remove(path);
    } else {
        QPixmap face = QPixmap::fromImage(skin.copy(8, 8, 8, 8));
        QPainter painter(&face);
        painter.drawImage(0, 0, skin.copy(40, 8, 8, 8));
        painter.end();
        avatars.insert(player, avatarIcon(face));
        QSaveFile file(path);
        if (context.launcherProfileDir.mkpath("avatars") && file.open(QIODevice::WriteOnly)
            && face.save(&file, "PNG")) file.commit();
    }
    updateAvatar();
}

void HomePage::updateAvatar() {
    if (!workspace) return;
    const auto player = QUuid::fromRfc4122(QByteArray::fromHex(onlineAccounts->currentData().toString().toLatin1()));
    if (!player.isNull() && !avatars.contains(player)) {
        QImageReader reader(avatarPath(context, player), "PNG");
        QPixmap face;
        if (reader.size() == QSize(8, 8)) face = QPixmap::fromImage(reader.read());
        avatars.insert(player, face.isNull() ? QIcon{} : avatarIcon(face));
    }
    static const auto fallback = [] {
        QPixmap face(8, 8);
        face.fill(QColor("#dfa077"));
        QPainter p(&face);
        p.fillRect(0, 0, 8, 2, QColor("#402f29"));
        for (int x : {0, 7}) p.fillRect(x, 2, 1, 2, QColor("#402f29"));
        for (int x : {1, 5}) p.fillRect(x, 4, 2, 1, Qt::white);
        for (int x : {2, 5}) p.fillRect(x, 4, 1, 1, QColor("#294a66"));
        p.fillRect(3, 6, 2, 1, QColor("#8b4a3d"));
        p.end();
        return avatarIcon(face);
    }();
    const auto index = onlineAccounts->currentIndex();
    const auto icon = avatars.value(player);
    workspace->setAvatar(icon.isNull() ? fallback : icon,
                         index < 0 ? QString{} : onlineAccounts->itemData(index, Qt::UserRole + 1).toString());
}

void HomePage::updatePlayer() {
    updateAvatar();
    const auto index = onlineAccounts->currentIndex();
    onlineAccounts->setPlaceholderText(loadingAccounts
        ? (onlineLoadFailed && !reloadingAccounts ? tr("账号读取失败") : tr("正在读取微软账号…"))
        : (onlineAccounts->count() ? tr("请选择账号") : tr("请先登录")));
    updateSelectorHint(onlineAccounts);
    uuid->setText(index < 0 ? QString{} : context.OnlineProfiles.at(index).uuid.toString(QUuid::WithoutBraces));
    if (auto *form = qobject_cast<QFormLayout *>(settings->layout()))
        form->setRowVisible(uuid, index >= 0);
    updateActions();
}

void HomePage::nextRefresh() {
    if (closing || authSession->isBusy() || savingAccounts || !refreshing.runId.isNull()) return;
    while (!refreshQueue.isEmpty()) {
        const auto request = refreshQueue.takeFirst();
        const auto *entry = sessions->find(request.runId);
        if (!entry || entry->phase() != RunSession::Phase::Refreshing) continue;
        const auto &profiles = std::as_const(context.OnlineProfiles);
        const auto found = std::find_if(profiles.cbegin(), profiles.cend(), [&](const auto &item) {
            return item.uuid == request.account;
        });
        if (loadingAccounts || found == profiles.cend()) {
            sessions->failRefresh(request.runId, tr("原启动账号不可用，请重新登录。"));
            continue;
        }
        if (found->launchAccount()) {
            // 同一账号在另一个会话中已刷新且已写入钥匙串。
            sessions->resumeAfterRefresh(request.runId, *found);
            continue;
        }
        const auto index = found - profiles.cbegin();
        refreshing = request;
        context.OnlineProfiles[index].invalidateSession();
        refreshOnlineAccounts();
        authSession->refresh(context.OnlineProfiles.at(index));
        updateActions();
        return;
    }
}

void HomePage::connectAuthentication() {
    connect(authSession, &MinecraftAuthSession::stageChanged, this, [this](const QString &msg) {
        authStatus->setText(msg);
        if (const auto *entry = selectedRun(); entry && entry->id() == refreshing.runId) setLaunchStatus(msg);
    });
    connect(authSession, &MinecraftAuthSession::authenticated, this, [this](MicrosoftOnlineProfile profile) {
        const auto request = refreshing;
        const bool fromSettings = !settingsAuthRequest.isNull();
        const auto settingsTarget = settingsAuthTarget;
        if (!request.runId.isNull() && (profile.uuid != request.account || !profile.launchAccount())) {
            refreshing = {};
            sessions->failRefresh(request.runId, tr("登录已失效或账号与启动时不同。请用原账号重新登录。"));
            updateActions();
            nextRefresh();
            return;
        }
        if (fromSettings && ((!settingsTarget.isNull() && profile.uuid != settingsTarget) || !profile.launchAccount())) {
            settingsAuthRequest = QUuid{};
            settingsAuthTarget = QUuid{};
            auto done = std::exchange(settingsAuthDone, {});
            authStatus->setText(tr("登录已失效或账号与所选账号不同。请重新登录所选账号。"));
            updateActions();
            emit accountsStateChanged();
            if (done) done(AccountsSettingsSection::AuthResult::Failed, {});
            nextRefresh();
            return;
        }
        savingAccounts = true;
        const auto previous = this->context.OnlineProfiles;
        const auto previousId = QUuid::fromRfc4122(QByteArray::fromHex(onlineAccounts->currentData().toString().toLatin1()));
        auto existing = std::find_if(this->context.OnlineProfiles.begin(), this->context.OnlineProfiles.end(),
            [&](const MicrosoftOnlineProfile &entry) { return entry.uuid == profile.uuid; });
        if (existing == this->context.OnlineProfiles.end())
            this->context.OnlineProfiles.append(profile);
        else
            *existing = profile;
        // 后台刷新和设置页操作不能替换用户刚刚在另一个实例中选择的账号。
        refreshOnlineAccounts(!fromSettings && request.runId.isNull() ? profile.uuid : QUuid{});
        emit accountsStateChanged();
        QPointer<HomePage> guard(this);
        this->context.saveOnlineProfiles([guard, previous, previousId, profile, request, fromSettings](bool ok, const QString &err) {
            if (!guard) return;
            guard->savingAccounts = false;
            guard->refreshing = {};
            guard->settingsAuthRequest = QUuid{};
            guard->settingsAuthTarget = QUuid{};
            auto done = std::exchange(guard->settingsAuthDone, {});
            if (!ok) {
                if (!guard->context.lastOnlineProfilesCommitted())
                    guard->context.OnlineProfiles = previous;
                guard->refreshOnlineAccounts(!fromSettings && request.runId.isNull() ? previousId : QUuid{});
                guard->authStatus->setText(tr("无法将微软账号保存到系统钥匙串：%1").arg(err));
                const auto message = tr("无法将登录信息保存到系统钥匙串。为保护账号，启动器不会以明文保存。%1").arg(err);
                if (!request.runId.isNull()) guard->sessions->failRefresh(request.runId, message);
                else if (!fromSettings) guard->showError(message);
                guard->updatePlayer();
                emit guard->accountsStateChanged();
                if (done) done(AccountsSettingsSection::AuthResult::SaveFailed, {});
            } else {
                guard->refreshOnlineAccounts(!fromSettings && request.runId.isNull() ? profile.uuid : QUuid{});
                guard->fetchAvatar(profile.uuid, profile.skins);
                guard->authStatus->setText(request.runId.isNull()
                    ? tr("已登录并保存：%1").arg(profile.username) : tr("已验证并保存启动账号。"));
                if (!request.runId.isNull()) guard->sessions->resumeAfterRefresh(request.runId, profile);
                guard->updatePlayer();
                emit guard->accountsStateChanged();
                if (done) done(AccountsSettingsSection::AuthResult::Saved, profile.uuid);
            }
            guard->nextRefresh();
        });
    });
    connect(authSession, &MinecraftAuthSession::failed, this, [this](const QString &msg) {
        const auto request = std::exchange(refreshing, RefreshRequest{});
        settingsAuthRequest = QUuid{};
        settingsAuthTarget = QUuid{};
        auto done = std::exchange(settingsAuthDone, {});
        authStatus->setText(msg);
        if (!request.runId.isNull()) sessions->failRefresh(request.runId, msg);
        updateActions();
        emit accountsStateChanged();
        if (done) done(AccountsSettingsSection::AuthResult::Failed, {});
        QTimer::singleShot(0, this, &HomePage::nextRefresh);
    });
}

void HomePage::cancelAuthentication() {
    if (!authSession->isBusy()) return;
    // 丢弃整个认证对象，旧浏览器回调、超时和网络回复不能落入下一次登录。
    disconnect(authSession, nullptr, this, nullptr);
    authSession->deleteLater();
    authSession = new MinecraftAuthSession(this);
    connectAuthentication();
    const auto request = std::exchange(refreshing, RefreshRequest{});
    settingsAuthRequest = QUuid{};
    settingsAuthTarget = QUuid{};
    auto done = std::exchange(settingsAuthDone, {});
    if (!request.runId.isNull()) sessions->stop(request.runId);
    authStatus->setText(tr("已取消微软登录。"));
    updateActions();
    emit accountsStateChanged();
    if (done) done(AccountsSettingsSection::AuthResult::Cancelled, {});
    QTimer::singleShot(0, this, &HomePage::nextRefresh);
}

void HomePage::updateActions() {
    if (!pendingReload.isEmpty() && !navigationBusy()) {
        const auto path = pendingReload;
        QTimer::singleShot(0, this, [this, path] {
            if (pendingReload == path && !navigationBusy()) reloadDirectory(path);
        });
    }
    const auto *entry = selectedRun();
    const bool active = entry && entry->active();
    const bool navigating = navigationBusy();
    const bool blocked = navigating || active || savingAccounts;
    settings->setEnabled(!blocked);
    if (serverPage) refreshServersPage(false);
    // 重建列表、恢复选择时会临时阻塞组合框信号，按最终选择同步提示。
    updateSelectorHint(versions);
    const bool manualAuth = authSession->isBusy() && refreshing.runId.isNull();
    management->navigation->setEnabled(!navigating);
    management->settings->setEnabled(!closing && !repairTarget && (!active || management->creating));
    management->settings->setToolTip(active && !management->creating ? tr("实例运行期间无法更改版本。") : QString{});
    if (!management->busy) {
        for (auto *page : {management->lifecyclePage, management->migrationPage})
            page->setEnabled(!navigating && management->tabs->isTabEnabled(management->tabs->indexOf(page)));
    }
    const auto index = versions->currentIndex();
    const bool selected = directoryMatchesInput() && index >= 0 && index < minecraft->instances.size();
    if (heroTitle) {
        const auto title = selected ? minecraft->instances.at(index).name() : tr("准备出发");
        heroTitle->setText(heroTitle->fontMetrics().elidedText(title, Qt::ElideRight, 550));
        heroTitle->setToolTip(Qt::convertFromPlainText(title));
        if (selected) {
            const auto &instance = minecraft->instances.at(index);
            const auto &spec = instance.usingVersion ? instance.usingVersion->spec : instance.requiredVersion;
            QStringList info;
            if (!spec.minecraftVersion.isEmpty()) info << spec.minecraftVersion;
            if (!spec.fabricVersion.isEmpty()) info << "Fabric";
            if (!spec.forgeVersion.isEmpty()) info << "Forge";
            if (!spec.neoforgeVersion.isEmpty()) info << "NeoForge";
            if (!spec.quiltVersion.isEmpty()) info << "Quilt";
            if (!spec.optifineVersion.isEmpty()) info << "OptiFine";
            if (!spec.cleanroomLoaderVersion.isEmpty()) info << "Cleanroom";
            if (!spec.liteloaderVersion.isEmpty()) info << "LiteLoader";
            if (!spec.riftVersion.isEmpty()) info << "Rift";
            if (instance.versionError) info << tr("版本读取失败");
            heroDetails->setText(info.join("   ·   "));
        } else {
            heroDetails->setText(tr("在右侧选择或新建一个游戏实例"));
        }
        launch->setIcon((manualAuth || active) ? QIcon{} : LauncherIcon::make(LauncherIcon::Play, launch));
    }
    editArguments->setEnabled(!blocked && selected);
    if (jvmPage) {
        jvmPage->setEnabled(!blocked && selected);
        jvmPage->setInstance(selected ? &minecraft->instances.at(index) : nullptr);
    }
    exportCommand->setEnabled(!blocked && selected && !sandboxMode->isChecked()
                              && !minecraft->instances.at(index).useSandbox);
    sandboxMode->setEnabled(!blocked && selected);
    graalVM->setEnabled(!blocked && selected);
    saveSettings->setEnabled(!blocked && !loadingAccounts && selected);
#ifdef Q_OS_LINUX
    primeRun->setEnabled(!blocked && selected);
#endif
    const bool stopMode = manualAuth || active;
    if (launch->property("stopMode").toBool() != stopMode) {
        launch->setProperty("stopMode", stopMode);
        launch->style()->unpolish(launch);
        launch->style()->polish(launch);
    }
    const auto hint = !stopMode && !blocked && selected ? accountHint() : QString{};
    launchHint->setText(hint);
    launchHint->setVisible(!hint.isEmpty() && status->text().isEmpty() && error->isHidden());
    if (stopMode) {
        launch->setEnabled(!closing && (manualAuth || !entry->stopped()));
        launch->setText(manualAuth ? tr("取消登录") : entry->stopped() ? tr("正在停止")
            : entry->phase() == RunSession::Phase::Building ? tr("取消编译")
            : !entry->processId() ? tr("取消启动") : tr("停止游戏"));
        launch->setToolTip(manualAuth ? tr("取消本次微软账号登录。")
            : entry->phase() == RunSession::Phase::Installing ? tr("取消本次启动，已开始的安装任务会继续运行。")
            : Qt::convertFromPlainText(tr("仅停止「%1」，其他游戏不受影响。").arg(entry->name())));
    } else {
        launch->setEnabled(canLaunchSelected());
        launch->setText(hint.isEmpty() ? tr("启动游戏")
            : loadingAccounts ? (onlineLoadFailed && !reloadingAccounts ? tr("启动游戏 · 账号读取失败") : tr("正在读取微软账号…"))
            : onlineAccounts->count() ? tr("启动游戏 · 请先选择账号") : tr("启动游戏 · 请先登录"));
        launch->setToolTip(hint);
    }
    updateGettingStarted();
    emit settingsAccessChanged();
}

void HomePage::setLaunchStatus(const QString &message) {
    status->setText(message);
    status->setVisible(!message.isEmpty());
    if (!message.isEmpty()) launchHint->hide();
}

void HomePage::showError(const QString &message, const QString &path) {
    launchHint->hide();
    setLaunchStatus({});
    error->setText(path.isEmpty() ? message : message + '\n' + path);
    error->show();
}

void HomePage::copyLaunchCommand() {
    const auto index = versions->currentIndex();
    if (!directoryMatchesInput() || index < 0 || index >= minecraft->instances.size()) return;
    const auto &instance = minecraft->instances.at(index);
    const auto name = instance.name();
    const auto &directory = minecraft->dotMinecraftDirectory;
    const auto root = QDir::toNativeSeparators(directory.absolutePath());
    const auto executable = QDir::toNativeSeparators(QCoreApplication::applicationFilePath());
    const auto report = [this](const QString &text) {
        settingsStatus->setText(text);
        QTimer::singleShot(0, this, [this] {
            // The settings panel can itself be clipped by the outer workspace.
            for (auto *parent = settingsStatus->parentWidget(); parent; parent = parent->parentWidget())
                if (auto *scroll = qobject_cast<QScrollArea *>(parent))
                    scroll->ensureWidgetVisible(settingsStatus, 0, 8);
        });
    };
    if (name != versions->currentData().toString() || !instance.directory.exists() ||
        std::none_of(context.minecraftDirs.cbegin(), context.minecraftDirs.cend(), [&](const DotMinecraft &item) {
            return item.dotMinecraftDirectory.canonicalPath() == directory.canonicalPath();
        })) {
        report(tr("请确认实例仍然存在，并保存启动设置以登记游戏目录。"));
        return;
    }
    const auto invalid = [](const QString &value) {
        return value.contains('\n') || value.contains('\r');
    };
    if (name.startsWith("--") || invalid(name) || invalid(root) || executable.isEmpty() || invalid(executable)) {
        report(tr("实例名称或路径无法用于此命令，剪贴板未更改。"));
        return;
    }
    // 仅导出定位实例所需的信息。不要读取账号凭据或复用包含令牌的 LaunchPlan。
    QString command = shellArgument(executable);
#ifdef Q_OS_WIN
    command.prepend("& ");
#endif
    command += " --launch --instance " + shellArgument(name) + " --root " + shellArgument(root);
    zml::copyTextToClipboard(command);
#ifdef Q_OS_WIN
    report(tr("已复制启动命令，可粘贴到 PowerShell 中运行。"));
#else
    report(tr("已复制启动命令，可粘贴到终端中运行。"));
#endif
}

bool HomePage::saveLaunchSettings(RunSessionManager::Reservation held) {
    if (navigationBusy() || savingAccounts || loadingAccounts || !minecraft || versions->currentIndex() < 0) return false;
    const auto fail = [this](const QString &message) {
        settingsStatus->setText(message);
        showError(message);
        return false;
    };
    const auto mode = LaunchModes::parse(backend->currentData().toString());
    if (!mode) return fail(tr("请先选择运行方式。"));
    if (!held) {
        auto acquired = RunSessionManager::reserve(minecraft->dotMinecraftDirectory,
                                                    minecraft->instances.at(versions->currentIndex()).directory);
        if (!acquired) return fail(acquired.error());
        held = std::move(*acquired);
    }
    auto directory = *minecraft;
    auto &candidate = directory.instances[versions->currentIndex()];
    candidate.selectedJvm = effectiveJavaSelection();
    candidate.useSandbox = sandboxMode->isChecked();
    candidate.useGraalVM = graalVM->isChecked();
#ifdef Q_OS_LINUX
    candidate.usePrimeRun = primeRun->isChecked();
#endif
    if (onlineAccounts->currentIndex() >= 0)
        candidate.selectedOnlineAccount = onlineAccounts->currentData().toString();
    candidate.selectedAccountType = candidate.selectedOnlineAccount.isEmpty() ? QString{} : QStringLiteral("online");
    ConfigWriteBatch batch;
    if (auto saved = candidate.saveConfig(&batch); !saved)
        return fail(tr("未能保存实例设置。%1").arg(saved.error()));
    const bool known = std::any_of(context.minecraftDirs.cbegin(), context.minecraftDirs.cend(), [this](const DotMinecraft &saved) {
        return saved.dotMinecraftDirectory.canonicalPath() == minecraft->dotMinecraftDirectory.canonicalPath();
    });
    directory.launchMode = backend->currentData().toString();
    if (auto saved = context.rememberGameDirectory(directory, &batch); !saved)
        return fail(tr("未能保存启动设置。%1").arg(saved.error()));
    minecraft->instances = directory.instances;
    minecraft->launchMode = directory.launchMode;
    updateActions();
    if (!known) emit gameDirectorySaved(minecraft->dotMinecraftDirectory.absolutePath());
    emit launcherSettingsChanged();
    return true;
}

GameInstaller &HomePage::homeInstaller() {
    if (installer) return *installer;
    installer = new GameInstaller(downloads, this, false);
    connect(installer, &GameInstaller::installationFinished, this, [this](const QString &name) {
        if (!repairTarget || repairTarget->directory.dirName() != name) return;
        repairTarget.reset();
        error->hide();
        setLaunchStatus(tr("已完成依赖修复，请查看最新的启动诊断结果。"));
        updateActions();
        if (homeStack->currentWidget() == diagnosticsPage) refreshDiagnosticsPage();
    });
    connect(installer, &GameInstaller::installationFailed, this, [this](const QString &name, const QString &reason) {
        if (!repairTarget || repairTarget->directory.dirName() != name) return;
        repairTarget.reset();
        error->setText(reason);
        error->show();
        setLaunchStatus(tr("依赖修复失败。"));
        updateActions();
        if (homeStack->currentWidget() == diagnosticsPage) refreshDiagnosticsPage();
    });
    return *installer;
}

void HomePage::openDiagnostics() {
    if (workspace) workspace->selectTab(management->runtimePage);
    refreshDiagnosticsPage();
    homeTabs->setCurrentIndex(homeStack->indexOf(diagnosticsPage));
}

void HomePage::refreshDiagnosticsPage() {
    if (!diagnosticsPage) return;
    const auto index = versions->currentIndex();
    const auto *instance = minecraft && index >= 0 && index < minecraft->instances.size() ? &minecraft->instances.at(index) : nullptr;
    LaunchDiagnosticsDialog::Input input;
    input.javaHome = effectiveJavaSelection();
    input.useGraalVM = graalVM->isChecked();
    input.mode = backend->currentData().toString();
    input.modeLabel = backend->currentText();
    input.busy = isBusy() || (installer && installer->isInstalling());
    const int account = onlineAccounts->currentIndex();
    if (loadingAccounts || account < 0) input.accountState = accountHint();
    else input.accountState = context.OnlineProfiles.at(account).launchAccount()
            ? tr("已验证游戏权益和玩家资料。") : tr("启动时会自动刷新登录并验证游戏所有权。");
    if (auto *entry = selectedRun()) {
        input.recentLog = sessionViews->recentText(entry);
        input.exitCode = entry->exitCode();
    }
    diagnosticsPage->setReport(instance, input);
}

void HomePage::repairDiagnosticsVersion(const std::shared_ptr<const Version> &snapshot) {
    if (!snapshot || isBusy() || management->busy || !minecraft || versions->currentIndex() < 0 || homeInstaller().isInstalling()) return;
    const auto &target = minecraft->instances.at(versions->currentIndex());
    auto version = std::make_shared<Version>(*snapshot);
    if (target.usingVersion != snapshot || !version->loadJson() || version->spec != snapshot->spec ||
        version->resolvedJson() != snapshot->resolvedJson()) {
        showError(tr("版本已改变，请重新加载游戏目录后再检查。"));
        return;
    }
    QObject::disconnect(repairDownloads);
    if (auto added = zml::downloads::forInstance(downloads, target.directory))
        repairDownloads = connect(installer, &GameInstaller::installationTaskAdded, this,
            [this, added](const QString &id, DownloadTaskPtr task) {
                if (repairTarget && repairTarget->directory.dirName() == id)
                    added(std::move(task));
            });
    repairTarget = std::move(version);
    error->hide();
    setLaunchStatus(tr("正在修复游戏文件，可在「下载中心」查看进度。"));
    updateActions();
    installer->installJson(*minecraft, *repairTarget, repairTarget->spec.managed);
}

void HomePage::openServers() {
    refreshServersPage(true);
    homeTabs->setCurrentIndex(homeStack->indexOf(serverPage));
}

void HomePage::refreshServersPage(bool reloadBookmarks) {
    if (!serverPage) return;
    if (reloadBookmarks) {
        serverPage->reloadBookmarks();
        serverTargetCaptured = false;
        if (!navigationBusy() && !savingAccounts && minecraft && versions->currentIndex() >= 0 && versions->currentIndex() < minecraft->instances.size()) {
            const auto &instance = minecraft->instances.at(versions->currentIndex());
            if (directoryIdentity(QFileInfo(instance.directory.canonicalPath()).filesystemFilePath())) {
                serverTargetPath = instance.directory.absolutePath();
                serverAccountId = onlineAccounts ? onlineAccounts->currentData().toString() : QString{};
                serverTargetCaptured = true;
            }
        }
    }
    QString reason, target;
    if (navigationBusy() || savingAccounts) reason = tr("启动器正忙。你仍可编辑收藏或复制地址。");
    else if (!minecraft || versions->currentIndex() < 0 || versions->currentIndex() >= minecraft->instances.size()) reason = tr("请先双击右侧要用来加入服务器的实例。");
    else {
        const auto &instance = minecraft->instances.at(versions->currentIndex());
        target = instance.name();
        const auto identity = directoryIdentity(QFileInfo(instance.directory.canonicalPath()).filesystemFilePath());
        if (!identity) reason = tr("无法确认实例目录，请重新加载后再试。");
        else if (sessions->isActive(instance.directory))
            reason = tr("「%1」正在启动或运行。请在游戏内加入服务器，或停止该实例后重试。").arg(target);
        else if (instance.usingVersion && !instance.usingVersion->supportsQuickPlayMultiplayer())
            reason = tr("「%1」不支持快速加入。请复制地址，在游戏内手动加入。").arg(target);
        else if (loadingAccounts || onlineAccounts->currentIndex() < 0)
            reason = accountHint();
        else if (!canLaunchSelected())
            reason = tr("请在「启动设置」中检查所选实例、微软账号和运行方式。");
    }
    serverPage->setLaunchTarget(target, reason);
}

void HomePage::joinServer(const QString &address) {
    if (address.isEmpty()) return;
    const auto index = versions->currentIndex();
    const auto target = minecraft && index >= 0 && index < minecraft->instances.size()
                            ? minecraft->instances.at(index).directory.absolutePath()
                            : QString{};
    const auto account = onlineAccounts ? onlineAccounts->currentData().toString() : QString{};
    if (!serverTargetCaptured || target.isEmpty() || target != serverTargetPath ||
        account != serverAccountId || !canLaunchSelected() || !minecraft ||
        index < 0 || index >= minecraft->instances.size()) {
        showError(tr("启动目标或账号已更改，请确认实例后重新加入服务器。"));
        return;
    }
    const auto &instance = minecraft->instances.at(index);
    if (sessions->isActive(instance.directory)) {
        showError(tr("「%1」正在启动或运行。请在游戏内加入服务器，或停止该实例后重试。").arg(instance.name()));
        return;
    }
    if (instance.usingVersion && !instance.usingVersion->supportsQuickPlayMultiplayer()) {
        showError(tr("「%1」不支持快速加入。请复制地址，在游戏内手动加入。").arg(instance.name()));
        return;
    }
    launchGame(address);
}

void HomePage::launchGame(const QString &server) {
    const auto index = versions->currentIndex();
    if (!canStartSession() || !minecraft ||
        index < 0 || index >= minecraft->instances.size()) return;
    if (QFileInfo(gameRoot->text().trimmed()).canonicalFilePath() != minecraft->dotMinecraftDirectory.canonicalPath()) {
        showError(tr("游戏目录已更改。请点击「加载目录」后重新选择实例。"));
        return;
    }
    const QString id = onlineAccounts->currentData().toString();
    const auto found = std::find_if(context.OnlineProfiles.cbegin(), context.OnlineProfiles.cend(),
        [&](const MicrosoftOnlineProfile &entry) {
            return entry.uuid.toString(QUuid::Id128) == id;
        });
    if (found == context.OnlineProfiles.cend()) {
        showError(tr("请先在「账户中心」登录拥有 Minecraft Java 版的微软账号。"));
        return;
    }
    const auto profile = *found;
    const auto path = minecraft->instances.at(index).directory;
    if (auto *entry = sessions->find(path); entry && entry->active()) {
        sessionViews->select(entry);
        return;
    }
    auto held = RunSessionManager::reserve(minecraft->dotMinecraftDirectory, path);
    if (!held) { showError(held.error(), path.absolutePath()); return; }
    if (!saveLaunchSettings(*held)) return;
    if (!minecraft || index >= minecraft->instances.size() || minecraft->instances.at(index).directory != path) {
        showError(tr("保存期间实例目录已改变，请重新选择。"));
        return;
    }
    auto instance = minecraft->instances.at(index);
    instance.quickPlayMultiplayer = server;
    error->hide();
    const auto started = sessions->start(*minecraft, instance, profile, std::move(*held));
    if (!started) showError(started.error(), path.absolutePath());
    updateActions();
}
