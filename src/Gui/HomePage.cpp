#include "Gui/HomePage.hpp"
#include "Download/DownloadManager.hpp"
#include "InstallVersion/GameInstaller.hpp"
#include "Gui/InstanceTreeWidget.hpp"
#include "Gui/DownloadListWidget.hpp"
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
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTextCursor>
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
    auto *logPage = new QWidget(right);
    logPage->setObjectName("homeGameLog");
    auto *logLayout = new QVBoxLayout(logPage);
    auto *logNotice = plainLabel(logPage, "gameLogNotice");
    logNotice->setText(tr("日志查看器为临时实现，目前仅提供日志文本显示和清空。"));
    logLayout->addWidget(logNotice);
    auto *clear = new QPushButton(tr("清空日志"), logPage);
    clear->setObjectName("clearGameLog");
    logLayout->addWidget(clear, 0, Qt::AlignRight);
    // 临时日志查看器；后续替换为独立的日志组件。
    logs = new QPlainTextEdit(logPage);
    logs->setObjectName("gameLog");
    logs->setReadOnly(true);
    logs->setMaximumBlockCount(10000);
    logLayout->addWidget(logs, 1);
    contentTabs.createTab(tr("游戏日志"), logPage);
    contentTabs.setupTabView(tabs, stack);
    rightLayout->addWidget(stack, 1);
    rightLayout->addWidget(tabs);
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
    backend = new QComboBox(settings);
    backend->setObjectName("backendSelector");
    backend->addItem(tr("独立 JVM"), int(OfflineLaunchController::Backend::Process));
    backend->addItem(tr("内嵌 JVM"), int(OfflineLaunchController::Backend::Jni));
    form->addRow(tr("运行方式"), backend);
    backendNote = plainLabel(settings);
    form->addRow(QString{}, backendNote);
    auto *settingsClose = new QPushButton(tr("关闭"), settingsDialog);
    settingsLayout->addWidget(settingsClose);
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
    actions->addWidget(stop);
    left->addLayout(actions);
    status = plainLabel(sidebar, "launchStatus");
    status->setText(tr("双击选择实例，在启动设置中登录微软账号并选择 Java。"));
    left->addWidget(status);
    error = plainLabel(sidebar, "launchError");
    error->setTextInteractionFlags(Qt::TextSelectableByMouse);
    error->hide();
    left->addWidget(error);

    connect(configure, &QPushButton::clicked, this, [this] {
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
    connect(signInOnline, &QPushButton::clicked, this, &HomePage::signInMicrosoftAccount);
    connect(refreshOnline, &QPushButton::clicked, this, &HomePage::refreshMicrosoftAccount);
    connect(removeOnline, &QPushButton::clicked, this, &HomePage::removeMicrosoftAccount);
    connect(java, &QComboBox::currentTextChanged, this, [this] {
        updateJavaHint();
        updateActions();
    });
    connect(browseJava, &QPushButton::clicked, this, [this] {
        const auto path = QFileDialog::getExistingDirectory(this, tr("选择 Java 安装目录"), effectiveJavaSelection());
        if (!path.isEmpty()) java->setEditText(path);
    });
    connect(scan, &QPushButton::clicked, this, &HomePage::scanJava);

    connect(authSession, &MinecraftAuthSession::stageChanged, this, [this](const QString &msg) {
        authStatus->setText(msg);
        if (pendingOnlineLaunch)
            status->setText(msg);
    });
    connect(authSession, &MinecraftAuthSession::authenticated, this,
            [this](MicrosoftOnlineProfile profile) {
        savingAccounts = true;
        const auto previous = this->context.OnlineProfiles;
        auto existing = std::find_if(this->context.OnlineProfiles.begin(), this->context.OnlineProfiles.end(),
            [&](const MicrosoftOnlineProfile &entry) { return entry.uuid == profile.uuid; });
        if (existing == this->context.OnlineProfiles.end())
            this->context.OnlineProfiles.append(profile);
        else
            *existing = profile;
        refreshOnlineAccounts(profile.uuid);
        const bool shouldLaunch = pendingOnlineLaunch;
        pendingOnlineLaunch = false;
        QPointer<HomePage> guard(this);
        this->context.saveOnlineProfiles([guard, previous, profile, shouldLaunch](bool ok, const QString &err) {
            if (!guard) return;
            guard->savingAccounts = false;
            if (!ok) {
                guard->context.OnlineProfiles = previous;
                guard->refreshOnlineAccounts();
                guard->authStatus->setText(tr("无法将微软账号保存到系统钥匙串：%1").arg(err));
                guard->showError(tr("无法保存微软账号（钥匙串不可用，不会回退明文）：%1").arg(err));
                guard->updateActions();
                return;
            }
            guard->authStatus->setText(tr("已登录并保存：%1").arg(profile.username));
            guard->updatePlayer();
            guard->updateActions();
            if (shouldLaunch)
                guard->launchWithOnlineProfile(profile);
        });
    });
    connect(authSession, &MinecraftAuthSession::failed, this, [this](const QString &msg) {
        const bool wasLaunch = pendingOnlineLaunch;
        pendingOnlineLaunch = false;
        authStatus->setText(msg);
        if (wasLaunch)
            showError(msg);
        updateActions();
    });
    const auto updateBackendNote = [this] {
        backendNote->setText(backend->currentIndex() == 1
            ? tr("内嵌模式每次打开启动器只能创建一次 JVM；拦截 Java 主动退出，停止需要游戏响应。JVM 或本地库崩溃仍会影响启动器。")
            : tr("游戏在独立进程中运行，退出后可以再次启动。"));
    };
    connect(backend, &QComboBox::currentIndexChanged, this, updateBackendNote);
    updateBackendNote();
    connect(launch, &QPushButton::clicked, this, &HomePage::launchGame);
    connect(stop, &QPushButton::clicked, controller, &OfflineLaunchController::stop);
    connect(clear, &QPushButton::clicked, logs, &QPlainTextEdit::clear);
    connect(controller, &OfflineLaunchController::sendLog, this, &HomePage::appendLog);
    connect(controller, &OfflineLaunchController::statusChanged, status, &QLabel::setText);
    connect(controller, &OfflineLaunchController::failed, this, &HomePage::showError);
    connect(controller, &OfflineLaunchController::phaseChanged, this, [this] { updateActions(); });
    scanJava();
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
    if (!context.minecraftDirs.isEmpty()) {
        gameRoot->setText(context.minecraftDirs.first().dotMinecraftDirectory.absolutePath());
    } else {
#ifdef Q_OS_WIN
        gameRoot->setText(QDir(qEnvironmentVariable("APPDATA", QDir::homePath())).filePath(".minecraft"));
#else
        gameRoot->setText(QDir::home().filePath(".minecraft"));
#endif
    }
    if (QDir(gameRoot->text()).exists()) loadDirectory();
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
        backend->setCurrentIndex(minecraft->launchMode == "jni" ? 1 : 0);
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
        showError(tr("没有找到本地版本。请选择已有 versions、libraries 和 assets 的完整游戏目录。"), path);
    selectVersion();
}

void HomePage::selectVersion() {
    if (!minecraft || versions->currentIndex() < 0) {
        workingDirectory->clear();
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
    }
    updateJavaHint();
    if (!instance.selectedOnlineAccount.isEmpty()) {
        const int onlineIdx = onlineAccounts->findData(instance.selectedOnlineAccount);
        if (onlineIdx >= 0) onlineAccounts->setCurrentIndex(onlineIdx);
    }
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

void HomePage::updateJavaHint() {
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

void HomePage::scanJava() {
    if (controller->isBusy()) return;
    const auto previous = effectiveJavaSelection();
    context.scanJvm();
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
        const int idx = onlineAccounts->findData(previous);
        if (idx >= 0) onlineAccounts->setCurrentIndex(idx);
    }
    updatePlayer();
    updateActions();
}

bool HomePage::isBusy() const {
    return controller->isBusy() || authSession->isBusy() || savingAccounts;
}

void HomePage::updatePlayer() {
    const auto index = onlineAccounts->currentIndex();
    uuid->setText(index < 0 ? tr("请先登录微软账号。")
                            : context.OnlineProfiles.at(index).uuid.toString(QUuid::WithoutBraces));
    updateActions();
}

void HomePage::signInMicrosoftAccount() {
    if (isBusy() || loadingAccounts) return;
    pendingOnlineLaunch = false;
    authSession->signIn();
    updateActions();
}

void HomePage::refreshMicrosoftAccount() {
    if (isBusy() || loadingAccounts) return;
    const auto index = onlineAccounts->currentIndex();
    if (index < 0) return;
    pendingOnlineLaunch = false;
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
    context.saveOnlineProfiles([guard, previous](bool ok, const QString &err) {
        if (!guard) return;
        guard->savingAccounts = false;
        if (!ok) {
            guard->context.OnlineProfiles = previous;
            guard->refreshOnlineAccounts();
            guard->authStatus->setText(tr("移除微软账号失败：%1").arg(err));
            return;
        }
        guard->authStatus->setText(tr("已移除所选微软账号。"));
        guard->updateActions();
    });
}

void HomePage::updateActions() {
    const auto busy = isBusy();
    settings->setEnabled(!busy);
    directoryControls->setEnabled(!busy);
    treeContainer->setEnabled(!busy);
    signInOnline->setEnabled(!loadingAccounts);
    const bool hasOnlineSelection = onlineAccounts->currentIndex() >= 0;
    refreshOnline->setEnabled(!busy && hasOnlineSelection);
    removeOnline->setEnabled(!busy && hasOnlineSelection);
    bool loadedPath = false;
    if (minecraft)
        loadedPath = QFileInfo(gameRoot->text().trimmed()).canonicalFilePath() == minecraft->dotMinecraftDirectory.canonicalPath();
    bool javaReady = !effectiveJavaSelection().isEmpty();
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
        accountReady && javaReady;
    launch->setEnabled(!busy && ready);
    stop->setEnabled(controller->isBusy());
}

void HomePage::showError(const QString &message, const QString &path) {
    error->setText(path.isEmpty() ? message : message + '\n' + path);
    error->show();
    status->setText(tr("无法启动，请检查下方提示。"));
}

void HomePage::appendLog(const QByteArray &bytes) {
    auto cursor = logs->textCursor();
    cursor.movePosition(QTextCursor::End);
    cursor.insertText(logDecoder.decode(bytes));
    logs->setTextCursor(cursor);
    logs->ensureCursorVisible();
}

void HomePage::launchGame() {
    if (isBusy() || loadingAccounts || !minecraft || versions->currentIndex() < 0) return;
    if (QFileInfo(gameRoot->text().trimmed()).canonicalFilePath() != minecraft->dotMinecraftDirectory.canonicalPath()) {
        showError(tr("游戏目录已更改，请先加载版本。"));
        return;
    }
    auto &instance = minecraft->instances[versions->currentIndex()];
    const QString id = onlineAccounts->currentData().toString();
    const auto found = std::find_if(context.OnlineProfiles.cbegin(), context.OnlineProfiles.cend(),
        [&](const MicrosoftOnlineProfile &entry) {
            return entry.uuid.toString(QUuid::Id128) == id;
        });
    if (found == context.OnlineProfiles.cend()) {
        showError(tr("请先登录微软正版账号。"));
        return;
    }
    instance.selectedJvm = effectiveJavaSelection();
    instance.selectedOnlineAccount = id;
    instance.selectedAccountType = QStringLiteral("online");
    instance.writeConfig();
    minecraft->launchMode = backend->currentIndex() == 1 ? "jni" : "process";
    const auto previousDirectories = context.minecraftDirs;
    context.minecraftDirs.removeIf([this](const DotMinecraft &entry) {
        return entry.dotMinecraftDirectory.canonicalPath() == minecraft->dotMinecraftDirectory.canonicalPath();
    });
    context.minecraftDirs.prepend(*minecraft);
    const auto savedDirectory = context.saveGameDirectories();
    if (!savedDirectory) {
        context.minecraftDirs = previousDirectories;
        showError(tr("无法保存游戏目录：%1").arg(savedDirectory.error()));
        return;
    }
    if (!found->launchAccount()) {
        error->hide();
        pendingOnlineLaunch = true;
        status->setText(tr("正在刷新微软登录并验证游戏所有权…"));
        authSession->refresh(*found);
        updateActions();
        return;
    }
    launchWithOnlineProfile(*found);
}

void HomePage::launchWithOnlineProfile(const MicrosoftOnlineProfile &profile) {
    if (controller->isBusy() || !minecraft || versions->currentIndex() < 0) return;
    auto &instance = minecraft->instances[versions->currentIndex()];
    error->hide();
    logs->clear();
    logDecoder.resetState();
    if (!installer) {
        installer = new GameInstaller(downloads, this, false);
        connect(installer, &GameInstaller::installationTaskAdded, downloadList,
            [this](const QString &, const DownloadTaskPtr &task) { downloadList->addTask(task); });
    }
    minecraft->launchInstance(instance, profile, *controller, *installer);
}
