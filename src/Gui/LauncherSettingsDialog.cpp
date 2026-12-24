#include "Gui/LauncherSettingsDialog.hpp"
#include "Gui/AssistantSettingsDialog.hpp"
#include "Gui/StorageAccountsDialog.hpp"
#include "Gui/LaunchModeSelector.hpp"
#include "AppContext/JvmScanner.hpp"
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>
#include <algorithm>
#include <stdexcept>

namespace {
QLabel *hint(const QString &text, QWidget *parent) {
    auto *label = new QLabel(text, parent);
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    return label;
}
}

LauncherSettingsDialog::LauncherSettingsDialog(AppContext &context, QWidget *parent)
    : QDialog(parent), context(context), candidates(context.jvmList) {
    setObjectName("launcherSettingsDialog");
    setWindowTitle(context.requireInit ? tr("欢迎使用 ZML Launcher") : tr("全局设置"));
    resize(680, 490);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(22, 18, 22, 18);
    layout->setSpacing(14);
    auto *title = hint(context.requireInit ? tr("完成首次设置") : tr("启动器默认设置"), this);
    auto font = title->font();
    font.setBold(true);
    font.setPointSize(font.pointSize() + 4);
    title->setFont(font);
    layout->addWidget(title);
    layout->addWidget(hint(tr("已有实例会保留自己的 Java 和账号选择。可以稍后登录，启动游戏前需要验证微软账号和 Java 版游戏权益。"), this));

    auto *form = new QFormLayout;
    form->setVerticalSpacing(10);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    layout->addLayout(form);
    directory = new QComboBox(this);
    directory->setObjectName("defaultGameDirectory");
    directory->setEditable(true);
    directory->setInsertPolicy(QComboBox::NoInsert);
    directory->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    for (const auto &root : std::as_const(context.minecraftDirs))
        directory->addItem(QDir::toNativeSeparators(root.dotMinecraftDirectory.absolutePath()));
    directory->setEditText(QDir::toNativeSeparators(context.initialGameDirectory()));
    auto *pathRow = new QHBoxLayout;
    pathRow->addWidget(directory, 1);
    auto *browse = new QPushButton(tr("浏览…"), this);
    pathRow->addWidget(browse);
    form->addRow(tr("默认游戏目录"), pathRow);
    form->addRow(QString{}, hint(tr("可输入新目录的完整路径，保存时会创建游戏目录。"), this));
    connect(browse, &QPushButton::clicked, this, [this] {
        const auto path = QFileDialog::getExistingDirectory(this, tr("选择游戏目录"), directory->currentText());
        if (!path.isEmpty()) directory->setEditText(QDir::toNativeSeparators(path));
    });

    preferredJava = new QComboBox(this);
    preferredJava->setObjectName("defaultJavaSelector");
    preferredJava->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    auto *runtimeRow = new QHBoxLayout;
    runtimeRow->addWidget(preferredJava, 1);
    auto *scan = new QPushButton(tr("扫描"), this);
    scan->setObjectName("rescanRuntimes");
    auto *add = new QPushButton(tr("添加…"), this);
    add->setObjectName("addRuntime");
    removeJava = new QPushButton(tr("移出列表"), this);
    removeJava->setObjectName("removeRuntime");
    removeJava->setToolTip(tr("只移出 Java 列表，磁盘上的文件不受影响。重新扫描可以再次找到它。"));
    for (auto *button : {scan, add, removeJava}) runtimeRow->addWidget(button);
    form->addRow(tr("首选 Java"), runtimeRow);
    javaDetails = hint({}, this);
    javaDetails->setObjectName("runtimeDetails");
    form->addRow(QString{}, javaDetails);
    scanOnStartup = new QCheckBox(tr("启动时扫描常用 Java 安装目录"), this);
    scanOnStartup->setObjectName("scanJavaOnStartup");
    scanOnStartup->setChecked(context.settings.scanJavaOnStartup);
    form->addRow(QString{}, scanOnStartup);
    connect(preferredJava, &QComboBox::currentIndexChanged, this, [this](int index) {
        removeJava->setEnabled(index > 0);
        if (index <= 0) {
            javaDetails->setText(tr("共 %1 个运行时。按架构和所需主版本自动匹配，同主版本优先较新的补丁版。").arg(candidates.size()));
            return;
        }
        const QDir path(preferredJava->currentData().toString());
        const auto arch = JvmScanner::readOsArch(path);
        javaDetails->setText(tr("%1 · %2\n%3").arg(arch.isEmpty() ? tr("未知架构") : arch,
            QDir::toNativeSeparators(path.absolutePath()), JvmScanner::inspect(path)
                ? tr("不满足实例要求时会自动匹配其他 Java。") : tr("此运行时已不可用，可移出列表。")));
    });
    refreshJava(context.settings.preferredJava);
    connect(scan, &QPushButton::clicked, this, [this] {
        JvmScanner::merge(candidates, JvmScanner::scan());
        refreshJava(preferredJava->currentData().toString());
        message->setText(tr("扫描完成，共 %1 个运行时。").arg(candidates.size()));
    });
    connect(add, &QPushButton::clicked, this, [this] {
        const auto path = QFileDialog::getExistingDirectory(this, tr("选择含 bin 和 release 的 Java 目录"));
        if (path.isEmpty()) return;
        const auto runtime = JvmScanner::inspect(QDir(path));
        if (!runtime) {
            message->setText(tr("没有找到 Java 可执行文件或有效的 release 版本信息。"));
            return;
        }
        JvmScanner::merge(candidates, {*runtime});
        refreshJava(runtime->path.absolutePath());
        message->clear();
    });
    connect(removeJava, &QPushButton::clicked, this, [this] {
        const int row = preferredJava->currentIndex() - 1;
        if (row < 0 || row >= candidates.size()) return;
        candidates.removeAt(row);
        refreshJava({});
        message->setText(tr("已从候选列表移除。保存后生效，磁盘上的 Java 保持不变。"));
    });

    mode = new QComboBox(this);
    mode->setObjectName("defaultLaunchMode");
    populateLaunchModes(mode);
    mode->setCurrentIndex(mode->findData(context.settings.defaultLaunchMode));
    form->addRow(tr("新目录运行方式"), mode);

    auto *accountRow = new QHBoxLayout;
    account = new QComboBox(this);
    account->setObjectName("defaultAccountSelector");
    signIn = new QPushButton(tr("登录微软账号"), this);
    signIn->setObjectName("setupSignIn");
    connect(signIn, &QPushButton::clicked, this, &LauncherSettingsDialog::loginRequested);
    accountRow->addWidget(account, 1);
    accountRow->addWidget(signIn);
    form->addRow(tr("默认账号"), accountRow);
    loginStatus = hint({}, this);
    form->addRow(QString{}, loginStatus);

    auto *assistantRow = new QHBoxLayout;
    auto *model = hint({}, this);
    model->setObjectName("assistantSummary");
    auto *configure = new QPushButton(tr("配置模型…"), this);
    configure->setObjectName("openAssistantSettings");
    assistantRow->addWidget(model, 1);
    assistantRow->addWidget(configure);
    form->addRow(tr("AI 助手"), assistantRow);
    auto &assistant = context.assistantSettings();
    const auto updateModel = [model, &assistant] {
        if (assistant.configured()) {
            const auto &config = assistant.current();
            const auto name = model->fontMetrics().elidedText(config.model.name, Qt::ElideRight, 220);
            model->setText(assistant.temporary() ? tr("%1 · 仅本次使用").arg(name) : tr("%1 · 已保存").arg(name));
        } else {
            model->setText(assistant.loadError().isEmpty() ? tr("可选，模型与密钥单独保存。") : tr("请检查模型设置。"));
        }
    };
    updateModel();
    connect(&assistant, &zml::agent::AssistantSettings::stateChanged, this, updateModel);
    connect(configure, &QPushButton::clicked, this, [this, &assistant] {
        auto *dialog = new AssistantSettingsDialog(assistant, this);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->open();
    });
    layout->addStretch();
    message = hint({}, this);
    message->setObjectName("launcherSettingsStatus");
    connect(directory, &QComboBox::currentTextChanged, message, &QLabel::clear);
    layout->addWidget(message);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, this);
    auto *storage = buttons->addButton(tr("云存储账号…"), QDialogButtonBox::ActionRole);
    storage->setObjectName("manageStorageAccounts");
    connect(storage, &QPushButton::clicked, this, [this] {
        auto *dialog = new StorageAccountsDialog(this->context.storageAccounts(), this);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->open();
    });
    apply = buttons->button(QDialogButtonBox::Save);
    apply->setText(context.requireInit ? tr("完成设置") : tr("保存"));
    apply->setObjectName("saveLauncherSettings");
    buttons->button(QDialogButtonBox::Cancel)->setText(context.requireInit ? tr("稍后设置") : tr("取消"));
    connect(buttons, &QDialogButtonBox::accepted, this, &LauncherSettingsDialog::save);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
    setLoginState(true, false, tr("正在读取微软账号…"));
}

void LauncherSettingsDialog::refreshJava(const QString &preferred) {
    preferredJava->clear();
    preferredJava->addItem(tr("自动按版本匹配"), QString{});
    for (const auto &runtime : std::as_const(candidates)) {
        preferredJava->addItem(runtime.name.isEmpty() ? runtime.version : runtime.name, runtime.path.absolutePath());
        preferredJava->setItemData(preferredJava->count() - 1, runtime.path.absolutePath(), Qt::ToolTipRole);
    }
    const int index = preferredJava->findData(preferred);
    preferredJava->setCurrentIndex(index < 0 ? 0 : index);
}

void LauncherSettingsDialog::updateAccounts(const QString &selected) {
    const auto preferred = !selected.isEmpty() ? selected : accountsReady
        ? account->currentData().toString() : context.settings.defaultAccount;
    accountsReady = true;
    account->clear();
    account->addItem(tr("不指定默认账号"), QString{});
    for (const auto &profile : std::as_const(context.OnlineProfiles))
        account->addItem(profile.username, profile.uuid.toString(QUuid::Id128));
    const int index = account->findData(preferred);
    account->setCurrentIndex(index < 0 ? 0 : index);
}

void LauncherSettingsDialog::setLoginState(bool loading, bool busy, const QString &text, bool cancellable) {
    signIn->setText(cancellable ? tr("取消登录") : tr("登录微软账号"));
    signIn->setEnabled(cancellable || (!loading && !busy));
    account->setEnabled(!loading && !busy);
    apply->setEnabled(!busy);
    loginStatus->setText(text);
}

void LauncherSettingsDialog::save() {
    const auto path = QDir::fromNativeSeparators(directory->currentText().trimmed());
    if (path.isEmpty() || !QDir::isAbsolutePath(path)) {
        message->setText(tr("请填写游戏目录的完整路径。"));
        return;
    }
    auto candidate = context.settings;
    candidate.defaultDirectory = QDir(path).absolutePath();
    candidate.preferredJava = preferredJava->currentData().toString();
    candidate.defaultLaunchMode = mode->currentData().toString();
    candidate.scanJavaOnStartup = scanOnStartup->isChecked();
    if (accountsReady) candidate.defaultAccount = account->currentData().toString();
    try {
        auto root = DotMinecraft::create(QDir(path), context);
        const bool known = std::any_of(context.minecraftDirs.cbegin(), context.minecraftDirs.cend(),
            [&](const DotMinecraft &entry) { return entry.dotMinecraftDirectory.canonicalPath() == root.dotMinecraftDirectory.canonicalPath(); });
        if (!known) root.launchMode = candidate.defaultLaunchMode;
        if (auto saved = context.saveLauncherSetup(candidate, candidates, root); !saved) {
            message->setText(tr("启动器设置保存失败，%1").arg(saved.error()));
            return;
        }
    } catch (const std::exception &) {
        message->setText(tr("无法创建游戏目录，请检查路径和写入权限。"));
        return;
    }
    accept();
}
