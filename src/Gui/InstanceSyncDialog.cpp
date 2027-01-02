#include "Gui/InstanceSyncDialog.hpp"
#include "Gui/Clipboard.hpp"
#include "LauncherSpacing_p.hpp"
#include "CloudStorage/StorageManager.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDir>
#include <QFutureWatcher>
#include <QGridLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QTextDocument>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>

using namespace zml::storage;

namespace {
QLabel *label(QWidget *parent, const QString &text = {}) {
    auto *result = new QLabel(text, parent);
    result->setTextFormat(Qt::PlainText);
    result->setWordWrap(true);
    result->setTextInteractionFlags(Qt::TextSelectableByMouse);
    return result;
}

QString describe(const QJsonObject &version) {
    if (version.isEmpty()) return QStringLiteral("—");
    QStringList text{version.value("minecraft").toString()};
    for (auto it = version.constBegin(); it != version.constEnd(); ++it)
        if (it.key() == "mmcPatchHash") text.append("MMC " + it.value().toString().left(12));
        else if (it.key() != "minecraft") text.append(it.key() + " " + it.value().toString());
    return text.join(" · ");
}

std::optional<VersionSpec> asVersion(const QJsonObject &object) {
    // 仅预填支持的单加载器设置，安装仍走实例管理原有的校验和确认流程。
    if (!object.contains("minecraft") || object.size() - object.contains("mmcPatchHash") > 2) return {};
    VersionSpec spec;
    spec.minecraftVersion = object.value("minecraft").toString();
    spec.fabricVersion = object.value("fabric").toString();
    spec.forgeVersion = object.value("forge").toString();
    spec.neoforgeVersion = object.value("neoforge").toString();
    spec.optifineVersion = object.value("optifine").toString();
    spec.liteloaderVersion = object.value("liteloader").toString();
    spec.mmcPatchHash = object.value("mmcPatchHash").toString();
    spec.cleanroomLoaderVersion = object.value("cleanroom").toString();
    spec.riftVersion = object.value("rift").toString();
    spec.quiltVersion = object.value("quilt").toString();
    return spec;
}

QString sizeText(qint64 bytes) {
    const QLocale locale;
    return bytes == 1 ? locale.toString(bytes) + QStringLiteral(" B") : locale.formattedDataSize(bytes);
}

QString transferSize(const SyncStats &stats) {
    return InstanceSyncDialog::tr("上传 %1 · 下载 %2 · 跳过 %3 个已有数据块")
        .arg(sizeText(stats.uploadBytes), sizeText(stats.downloadBytes), QLocale().toString(stats.reusedBlocks));
}

bool ask(QWidget *parent, const QString &title, const QString &message) {
    QMessageBox question(QMessageBox::Question, title, message, QMessageBox::Yes | QMessageBox::No, parent);
    question.setObjectName("confirmInstanceSync");
    question.setOption(QMessageBox::Option::DontUseNativeDialog);
    question.setTextFormat(Qt::PlainText);
    question.button(QMessageBox::Yes)->setText(title);
    question.button(QMessageBox::No)->setText(InstanceSyncDialog::tr("取消"));
    question.setDefaultButton(QMessageBox::No);
    return question.exec() == QMessageBox::Yes;
}
} // namespace

InstanceSyncDialog::InstanceSyncDialog(StorageManager &manager, SyncTarget target, QWidget *parent)
    : QDialog(parent), manager(manager), target(std::move(target)) {
    setWindowTitle(tr("云同步 · %1").arg(this->target.game.dirName()));
    setObjectName("instanceSyncDialog");
    resize(790, 550);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(LauncherSpacing::dialog);
    layout->setSpacing(8);
    controls = new QWidget(this);
    // 矮窗口中仅让账号和范围设置滚动，始终保留预览入口、差异和确认操作。
    auto *settings = new QVBoxLayout(controls);
    settings->setContentsMargins(0, 0, 0, 0);
    settings->setSpacing(8);
    auto *scroll = new QScrollArea(controls);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setSizeAdjustPolicy(QAbstractScrollArea::AdjustToContents);
    auto *options = new QWidget(scroll);
    auto *grid = new QGridLayout(options);
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setHorizontalSpacing(10);
    grid->setVerticalSpacing(8);
    grid->setColumnStretch(1, 1);
    auto button = [](QWidget *parent, const QString &text, const QString &name) {
        auto *result = new QPushButton(text, parent);
        result->setObjectName(name);
        result->setAutoDefault(false);
        return result;
    };
    accounts = new QComboBox(options);
    accounts->setAccessibleName(tr("存储账号"));
    accounts->setObjectName("syncAccount");
    accounts->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    grid->addWidget(new QLabel(tr("存储账号"), options), 0, 0);
    grid->addWidget(accounts, 0, 1, 1, 3);
    destination = label(options);
    destination->setObjectName("syncDestination");
    destination->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    grid->addWidget(destination, 1, 1, 1, 3);
    channel = new QLineEdit(options);
    channel->setAccessibleName(tr("同步编号"));
    channel->setObjectName("syncChannel");
    channel->setMaxLength(38);
    channel->setPlaceholderText(tr("新建编号，或粘贴另一台设备的同步编号"));
    auto *generate = button(options, tr("生成编号"), "newSyncChannel");
    auto *copy = button(options, tr("复制编号"), "copySyncChannel");
    grid->addWidget(new QLabel(tr("同步编号"), options), 2, 0);
    grid->addWidget(channel, 2, 1);
    grid->addWidget(generate, 2, 2);
    grid->addWidget(copy, 2, 3);

    auto *scope = new QHBoxLayout;
    scope->setSpacing(8);
    worlds = new QCheckBox(tr("存档（含已禁用）"), options);
    worlds->setObjectName("syncWorlds");
    mods = new QCheckBox(tr("模组（含已禁用）"), options);
    mods->setObjectName("syncMods");
    manifest = new QCheckBox(tr("游戏版本和加载器"), options);
    manifest->setObjectName("syncManifest");
    for (auto *box : {worlds, mods, manifest}) scope->addWidget(box);
    scope->addStretch();
    save = button(options, tr("保存绑定"), "saveSyncBinding");
    unbind = button(options, tr("解除绑定…"), "unbindSync");
    grid->addWidget(new QLabel(tr("同步内容"), options), 3, 0);
    grid->addLayout(scope, 3, 1, 1, 3);
    grid->addWidget(label(options, tr("跨设备同步需使用相同的存储位置和同步编号。存档可能含玩家资料和数据包。"
                                      "同步不含账号、JVM 参数、日志或启动器凭据。")), 4, 0, 1, 2);
    grid->addWidget(unbind, 4, 2);
    grid->addWidget(save, 4, 3);
    scroll->setWidget(options);
    settings->addWidget(scroll);

    auto *actions = new QHBoxLayout;
    actions->setSpacing(6);
    direction = new QComboBox(controls);
    direction->setAccessibleName(tr("同步方式"));
    direction->setObjectName("syncDirection");
    direction->addItem(tr("双向同步 · 冲突时保留两份"), int(SyncDirection::Both));
    direction->addItem(tr("仅上传 · 本机优先"), int(SyncDirection::Upload));
    direction->addItem(tr("仅下载 · 云端优先"), int(SyncDirection::Download));
    revision = new QComboBox(controls);
    revision->setAccessibleName(tr("云端版本"));
    revision->setObjectName("syncRevision");
    revision->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    revision->addItem(tr("云端当前版本"), QString{});
    revision->setLabelDrawingMode(QComboBox::LabelDrawingMode::UseDelegate);
    inspect = button(controls, tr("比较并预览"), "previewInstanceSync");
    actions->addWidget(new QLabel(tr("同步方式"), controls));
    actions->addWidget(direction);
    actions->addWidget(revision, 1);
    actions->addWidget(inspect);
    settings->addLayout(actions);
    layout->addWidget(controls);

    tree = new QTreeWidget(this);
    tree->setAccessibleName(tr("同步变更预览"));
    tree->setObjectName("syncPlan");
    tree->setHeaderLabels({tr("变更项目"), tr("操作"), tr("本机"), tr("云端")});
    tree->setUniformRowHeights(true);
    tree->setAlternatingRowColors(true);
    tree->setTextElideMode(Qt::ElideMiddle);
    tree->header()->setStretchLastSection(false);
    tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    // 为表头、内边距和两行差异留出空间。
    tree->setMinimumHeight(tree->header()->sizeHint().height() + qMax(100, 5 * tree->fontMetrics().height()));
    tree->setColumnWidth(1, 220);
    tree->setColumnWidth(2, 145);
    tree->setColumnWidth(3, 145);
    layout->addWidget(tree, 1);
    summary = label(this);
    summary->setObjectName("syncSummary");
    layout->addWidget(summary);
    trust = new QCheckBox(tr("我信任这些模组的来源，了解启动游戏时会执行其中的代码"), this);
    trust->setObjectName("trustSyncMods");
    layout->addWidget(trust);
    bar = new QProgressBar(this);
    bar->setTextVisible(false);
    bar->setFixedHeight(6);
    layout->addWidget(bar);
    status = label(this);
    status->setObjectName("syncStatus");
    layout->addWidget(status);
    auto *bottom = new QHBoxLayout;
    openFolder = button(this, tr("查看保留的副本"), "openSyncCopies");
    fill = button(this, tr("将版本填入基本设置"), "useSyncManifest");
    apply = button(this, tr("确认同步…"), "applyInstanceSync");
    closeButton = button(this, tr("关闭"), "closeInstanceSync");
    bottom->addWidget(openFolder);
    bottom->addWidget(fill);
    bottom->addStretch();
    bottom->addWidget(apply);
    bottom->addWidget(closeButton);
    layout->addLayout(bottom);
    timer = new QTimer(this);
    timer->setInterval(120);

    const auto prior = InstanceSync::binding(this->target.game);
    if (prior) bound = *prior;
    const auto choice = bound.value_or(SyncBinding{});
    channel->setText((bound ? choice.channel : QUuid::createUuid()).toString(QUuid::WithoutBraces));
    worlds->setChecked(choice.worlds);
    mods->setChecked(choice.mods);
    manifest->setChecked(choice.manifest);
    reloadAccounts();
    if (!prior) status->setText(prior.error());
    connect(copy, &QPushButton::clicked, this, [this] {
        zml::copyTextToClipboard(channel->text());
        status->setText(tr("已复制同步编号。"));
    });
    connect(generate, &QPushButton::clicked, this, [this] {
        channel->setText(QUuid::createUuid().toString(QUuid::WithoutBraces));
    });
    connect(save, &QPushButton::clicked, this, &InstanceSyncDialog::saveBinding);
    connect(unbind, &QPushButton::clicked, this, &InstanceSyncDialog::removeBinding);
    connect(inspect, &QPushButton::clicked, this, &InstanceSyncDialog::check);
    connect(apply, &QPushButton::clicked, this, &InstanceSyncDialog::confirm);
    connect(closeButton, &QPushButton::clicked, this, &InstanceSyncDialog::reject);
    connect(fill, &QPushButton::clicked, this, [this] {
        if (incoming) { requested = incoming; accept(); }
    });
    connect(openFolder, &QPushButton::clicked, this, [this] {
        if (!preserved.isEmpty() && !QDesktopServices::openUrl(QUrl::fromLocalFile(preserved)))
            status->setText(tr("无法打开目录，请手动查看 %1").arg(QDir::toNativeSeparators(preserved)));
    });
    connect(timer, &QTimer::timeout, this, &InstanceSyncDialog::updateProgress);
    connect(accounts, &QComboBox::currentIndexChanged, this, [this] { invalidate(true); });
    connect(channel, &QLineEdit::textChanged, this, [this] { invalidate(true); });
    for (auto *box : {worlds, mods, manifest})
        connect(box, &QCheckBox::toggled, this, [this] { invalidate(); });
    connect(direction, &QComboBox::currentIndexChanged, this, [this] { invalidate(); });
    connect(revision, &QComboBox::currentIndexChanged, this, [this] { invalidate(); });
    connect(trust, &QCheckBox::toggled, this, &InstanceSyncDialog::updateControls);
    connect(&manager, &StorageManager::finished, this, [this](const QUuid &id, const QString &error) {
        if (mode == Mode::Checking) {
            if (!error.isEmpty()) return finish(error);
            if (progress->cancelled || !bound || id != bound->accountId) return finish(tr("预览已取消。"));
            if (accounts->currentData(Qt::UserRole + 1) == Provider::S3) return verifyS3();
            preview();
        } else if (mode == Mode::Idle) reloadAccounts();
    });
    connect(&manager, &StorageManager::capabilitiesChanged, this, [this] {
        if (mode == Mode::Idle) invalidate();
    });
}

InstanceSyncDialog::~InstanceSyncDialog() {
    if (progress) progress->cancelled = true;
}

SyncBinding InstanceSyncDialog::selection() const {
    return {accounts->currentData().toUuid(), QUuid(channel->text().trimmed()),
            worlds->isChecked(), mods->isChecked(), manifest->isChecked(), accounts->currentData(Qt::UserRole + 3).toString()};
}

void InstanceSyncDialog::reloadAccounts() {
    const auto preferred = bound ? bound->accountId : manager.defaultAccountId();
    const QSignalBlocker guard(accounts);
    accounts->clear();
    for (const auto &account : manager.accounts()) {
        const auto provider = account.provider == Provider::Local ? tr("本地文件夹") :
            account.provider == Provider::WebDav ? QStringLiteral("WebDAV") :
            account.provider == Provider::GoogleDrive ? QStringLiteral("Google Drive") :
            account.provider == Provider::OneDrive ? QStringLiteral("OneDrive") :
            account.provider == Provider::Dropbox ? QStringLiteral("Dropbox") : QStringLiteral("S3");
        accounts->addItem(account.name + " · " + provider, account.uuid);
        const auto row = accounts->count() - 1;
        accounts->setItemData(row, Qt::convertFromPlainText(accounts->itemText(row)), Qt::ToolTipRole);
        accounts->setItemData(row, account.provider, Qt::UserRole + 1);
        const auto path = account.provider == Provider::Local ? account.rootDirectory : account.endpoint;
        accounts->setItemData(row, path, Qt::UserRole + 2);
        accounts->setItemData(row, InstanceSync::destinationId(account), Qt::UserRole + 3);
    }
    const auto selected = accounts->findData(preferred);
    if (selected >= 0 || bound) accounts->setCurrentIndex(selected);
    invalidate(true);
}

void InstanceSyncDialog::invalidate(bool clearRevisions) {
    plan = {};
    incoming.reset();
    preserved.clear();
    summary->clear();
    tree->clear();
    trust->setChecked(false);
    if (clearRevisions) {
        s3.reset();
        const QSignalBlocker guard(revision);
        revision->clear();
        revision->addItem(tr("云端当前版本"), QString{});
    }
    const auto id = accounts->currentData().toUuid();
    if (manager.state() == StorageManager::State::LoadError) status->setText(manager.loadError());
    else if (manager.busy()) status->setText(tr("正在读取云存储账号…"));
    else if (id.isNull()) status->setText(bound ? tr("原来绑定的存储账号不可用。请选择其他账号，再点击「保存绑定」。")
                                                : tr("请先在「设置 → 云存储」添加存储账号。"));
    else if (bound && id == bound->accountId && selection().destination != bound->destination)
        status->setText(tr("原账号的存储目标已改变。请核对新位置并重新保存绑定。"));
    else if (selection().channel.isNull())
        status->setText(tr("请生成同步编号，或粘贴另一台设备复制的完整编号。"));
    else if (!worlds->isChecked() && !mods->isChecked() && !manifest->isChecked())
        status->setText(tr("请至少勾选一项要同步的内容。"));
    else if (!bound || selection() != *bound) status->setText(tr("点击「保存绑定」关联此账号和同步编号。这一步不会传输游戏文件。"));
    else if (revision->currentData(Qt::UserRole + 1).toBool() &&
             direction->currentData().toInt() == int(SyncDirection::Upload))
        status->setText(tr("所选云端版本只能下载为副本。请改为「仅下载」，或选择可上传的当前版本。"));
    else if (needsS3Write())
        status->setText(tr("上传前需确认在 S3 创建并读取一个测试文件。选择「仅下载」时只读取现有清单。"));
    else status->setText(tr("请确保游戏已退出，再点击「比较并预览」。预览不会更改游戏文件。"));
    updateControls();
}

void InstanceSyncDialog::updateControls() {
    const auto selectionNow = selection();
    const bool idle = mode == Mode::Idle;
    const bool ready = manager.state() == StorageManager::State::Ready && !selectionNow.accountId.isNull();
    const bool same = bound && *bound == selectionNow;
    // Qt 6.10 在滚动区首次布局时会向空组合框的委托查询尺寸。仅在选中账号后使用委托。
    accounts->setLabelDrawingMode(accounts->currentIndex() >= 0
                                      ? QComboBox::LabelDrawingMode::UseDelegate
                                      : QComboBox::LabelDrawingMode::UseStyle);
    accounts->setToolTip(accounts->currentData(Qt::ToolTipRole).toString());
    const auto revisionId = revision->currentData().toString();
    revision->setToolTip(revisionId.isEmpty() ? revision->currentText() : revisionId);
    auto path = accounts->currentData(Qt::UserRole + 2).toString();
    if (accounts->currentData(Qt::UserRole + 1) == Provider::Local)
        path = QDir::toNativeSeparators(path);
    destination->setVisible(!path.isEmpty());
    destination->setText(destination->fontMetrics().elidedText(path, Qt::ElideMiddle, 590));
    destination->setToolTip(path.isEmpty() ? QString{} : Qt::convertFromPlainText(path));
    destination->setAccessibleDescription(path);
    controls->setEnabled(idle);
    save->setEnabled(ready && !selectionNow.channel.isNull() && (selectionNow.mods || selectionNow.manifest || selectionNow.worlds));
    unbind->setEnabled(bool(bound));
    inspect->setText(needsS3Write() ? tr("验证 S3 读写…") : tr("比较并预览"));
    const bool uploadHistory = revision->currentData(Qt::UserRole + 1).toBool() &&
                               direction->currentData().toInt() == int(SyncDirection::Upload);
    inspect->setEnabled(ready && same && !uploadHistory);
    trust->setVisible(plan.needsModTrust());
    trust->setEnabled(idle);
    apply->setEnabled(idle && same && ready && plan.canApply() && (!plan.needsModTrust() || trust->isChecked()));
    closeButton->setText(idle ? tr("关闭") : tr("取消"));
    closeButton->setEnabled(idle || !progress || (!progress->cancelled && progress->phase != SyncProgress::Publishing));
    openFolder->setVisible(idle && !preserved.isEmpty());
    fill->setVisible(idle && incoming.has_value());
    bar->setVisible(!idle);
    summary->setVisible(!summary->text().isEmpty());
}

void InstanceSyncDialog::saveBinding() {
    const auto current = selection();
    for (const auto &account : manager.accounts()) {
        if (account.uuid != current.accountId) continue;
        if (bound && (bound->destination != current.destination || bound->channel != current.channel) &&
            !ask(this, tr("更换同步绑定"), tr("改用所选存储账号、位置和同步编号？原存储位置和本机的文件都会保留。"))) return;
        if (current != selection()) return;
        const auto saved = InstanceSync::bind(target.game, account, current);
        if (!saved) return status->setText(saved.error());
        const auto reloaded = InstanceSync::binding(target.game);
        if (!reloaded) return status->setText(reloaded.error());
        bound = *reloaded;
        invalidate(true);
        status->setText(tr("已保存绑定，尚未传输游戏文件。"));
        return;
    }
}

void InstanceSyncDialog::removeBinding() {
    if (!ask(this, tr("解除绑定"), tr("解除此实例与存储账号的绑定？本机存档、云端文件和已保存的副本都会保留。"))) return;
    const auto result = InstanceSync::unbind(target.game);
    if (!result) return status->setText(result.error());
    bound.reset();
    invalidate(true);
    status->setText(tr("已解除本机绑定。"));
}

bool InstanceSyncDialog::hasS3Access() const {
    if (!bound || !s3 || accounts->currentData(Qt::UserRole + 1) != Provider::S3) return false;
    const auto caps = manager.capabilities(bound->accountId);
    return caps && caps->checkId == s3Check &&
        (s3Verification == S3Verification::CreateTestObject || revision->currentData(Qt::UserRole + 1).toBool() ||
         direction->currentData().toInt() == int(SyncDirection::Download));
}

bool InstanceSyncDialog::needsS3Write() const {
    return accounts->currentData(Qt::UserRole + 1) == Provider::S3 &&
           !revision->currentData(Qt::UserRole + 1).toBool() &&
           direction->currentData().toInt() != int(SyncDirection::Download) && !hasS3Access();
}

void InstanceSyncDialog::check() {
    if (!bound || selection() != *bound || mode != Mode::Idle) return;
    const auto writeTest = needsS3Write();
    if (writeTest) {
        const auto before = *bound;
        const auto message = tr("在 %1 下的同步编号 %2 内，新建并读回一个 16 字节随机测试对象？"
                                "对象名以 check- 开头，会留在桶内。此次只验证权限，传输实例内容需另行确认。")
            .arg(accounts->currentData(Qt::UserRole + 2).toString(), channel->text());
        if (!ask(this, tr("验证 S3 对象权限"), message) || !bound || before != *bound || selection() != before) return;
    }
    invalidate();
    mode = Mode::Checking;
    progress = std::make_shared<SyncProgress>();
    bar->setRange(0, 0);
    updateControls();
    if (hasS3Access()) return preview();
    s3.reset();
    s3Verification = writeTest ? S3Verification::CreateTestObject : S3Verification::ReadExisting;
    status->setText(tr("正在检查云存储…"));
    if (!manager.check(bound->accountId, true)) finish(tr("存储服务暂时不可用，请稍后重试。"));
}

void InstanceSyncDialog::verifyS3() {
    const auto caps = manager.capabilities(bound->accountId);
    if (!caps) return finish(tr("S3 检测已过期，请重试。"));
    mode = Mode::Verifying;
    s3Check = caps->checkId;
    status->setText(s3Verification == S3Verification::ReadExisting
        ? tr("正在读取现有 S3 清单…") : tr("正在创建并校验随机 S3 测试对象…"));
    auto *watcher = new QFutureWatcher<InstanceSync::Result<S3SyncAccess>>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher] {
        const auto result = watcher->result();
        watcher->deleteLater();
        if (!result) return finish(result.error());
        if (progress->cancelled) return finish(tr("已取消 S3 对象验证。"));
        s3 = *result;
        preview();
    });
    watcher->setFuture(InstanceSync::verifyS3(manager, target.game, *bound, s3Verification, progress));
}

void InstanceSyncDialog::preview() {
    mode = Mode::Preview;
    timer->start();
    updateProgress();
    const SyncOptions options{SyncDirection(direction->currentData().toInt()), revision->currentData().toString(), s3};
    auto *watcher = new QFutureWatcher<InstanceSync::Result<SyncPlan>>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher] {
        const auto result = watcher->result();
        watcher->deleteLater();
        if (!result) return finish(result.error());
        if (progress->cancelled) return finish(tr("预览已取消。"));
        plan = *result;
        showPlan();
    });
    watcher->setFuture(InstanceSync::preview(manager, target, options, progress));
}

void InstanceSyncDialog::showPlan() {
    using enum SyncAction;
    const auto selected = revision->currentData().toString();
    const QSignalBlocker guard(revision);
    revision->clear();
    revision->addItem(plan.heads().size() > 1 ? tr("请选择要同步的云端版本") : tr("云端当前版本"), QString{});
    const auto heads = plan.heads();
    const QLocale locale;
    qsizetype historical = 0;
    for (const auto &id : plan.revisions()) {
        const auto prefix = heads.contains(id) ? tr("最新版本") : tr("历史副本 %1").arg(locale.toString(++historical));
        revision->addItem(prefix + " · " + id.left(12), id);
        revision->setItemData(revision->count() - 1, id, Qt::ToolTipRole);
        revision->setItemData(revision->count() - 1, !heads.contains(id) || heads.size() > 2, Qt::UserRole + 1);
    }
    revision->setCurrentIndex(qMax(0, revision->findData(selected)));
    if (plan.needsRevisionChoice())
        return finish(tr("云端有多个版本。请在「同步方式」旁选择要使用的版本，再次预览。默认只下载副本，不会自动合并。"));
    bool conflict = false;
    tree->setUpdatesEnabled(false);
    for (const auto &item : plan.items()) {
        const bool version = item.group == "instance";
        const auto title = version ? tr("游戏版本和加载器") : item.group == "mods" ? tr("整套模组") : item.group.mid(6);
        const auto action = item.action == Upload ? tr("上传到云端") :
                            item.action == PreserveBoth ? tr("下载为本机副本") :
                            version ? tr("下载版本信息") : item.localFiles ? tr("备份后更新本机") : tr("下载到本机");
        const auto local = version ? describe(plan.localVersion()) :
            (item.localDisabled ? tr("已禁用 · %1 个文件") : tr("%1 个文件")).arg(locale.toString(item.localFiles));
        const auto remote = version ? describe(plan.remoteVersion()) :
            (item.remoteDisabled ? tr("已禁用 · %1 个文件") : tr("%1 个文件")).arg(locale.toString(item.remoteFiles));
        auto *row = new QTreeWidgetItem(tree, {title, (item.conflict ? tr("冲突 · ") : QString{}) + action, local, remote});
        for (int column = 0; column < 4; ++column)
            row->setToolTip(column, Qt::convertFromPlainText(row->text(column)));
        conflict |= item.conflict;
        for (const auto &file : item.differences) {
            const auto diff = file.localHash.isEmpty() ? tr("仅云端") :
                              file.remoteHash.isEmpty() ? tr("仅本机") :
                              file.localHash != file.remoteHash ? tr("内容不同") :
                              file.sharingChanged ? tr("共享方式已更改") : tr("内容相同");
            auto *entry = new QTreeWidgetItem(row, {file.path, diff, file.localHash.left(12), file.remoteHash.left(12)});
            entry->setToolTip(0, Qt::convertFromPlainText(file.path));
            entry->setToolTip(1, diff);
            entry->setToolTip(2, file.localHash);
            entry->setToolTip(3, file.remoteHash);
        }
    }
    tree->setUpdatesEnabled(true);
    QString info = transferSize(plan.estimate());
    if (!plan.revision().isEmpty()) info += tr(" · 云端版本 %1").arg(plan.revision().left(12));
    if (plan.mergesBranches()) info += tr("\n将根据所选版本同步，两个旧版本都会保留在历史记录中。");
    summary->setText(info);
    if (plan.items().isEmpty() && !plan.mergesBranches())
        return finish(plan.canApply() ? tr("本机和云端内容相同。确认后只记录比对结果，无需传输文件。") : tr("当前范围内没有需要同步的变更。"));
    finish(conflict ? tr("发现冲突。双向同步会把冲突的云端内容另存为本机副本。仅上传或仅下载会按所选方向更新。请展开各项核对差异。")
                    : tr("展开各项可查看文件和 SHA-256 校验值。更新会保留旧版本。请只同步来源可信的内容。"));
}

void InstanceSyncDialog::confirm() {
    if (mode != Mode::Idle || !bound || selection() != *bound || !apply->isEnabled()) return;
    const auto id = plan.id();
    const auto message = tr("确认按预览内容同步实例「%1」和存储账号「%2」吗？"
                            "\n%3\n%4\n\n存档按整个世界更新，模组按整套更新。"
                            "旧文件和冲突副本会保存在实例的 zml/cloud-sync 文件夹中，"
                            "云端历史版本也会保留。").arg(target.game.dirName(), accounts->currentText(),
                                direction->currentText(), summary->text());
    if (!ask(this, tr("开始同步"), message) || id != plan.id()) return;
    mode = Mode::Applying;
    progress = std::make_shared<SyncProgress>();
    timer->start();
    updateControls();
    updateProgress();
    auto *watcher = new QFutureWatcher<InstanceSync::Result<SyncStats>>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher] {
        const auto result = watcher->result();
        watcher->deleteLater();
        const auto version = plan.remoteVersion();
        plan = {};
        trust->setChecked(false);
        if (!result) {
            summary->clear();
            tree->clear();
            return finish(result.error());
        }
        const QSignalBlocker guard(revision);
        revision->setCurrentIndex(0);
        preserved = result->preservedDirectory;
        summary->setText(transferSize(*result));
        auto message = tr("同步完成。");
        if (!preserved.isEmpty()) message += tr(" 点击「查看保留的副本」可打开副本所在文件夹。");
        if (!result->receivedManifest.isEmpty()) {
            if (QFileInfo(target.game.absolutePath()).dir().dirName() == "instances") incoming = asVersion(version);
            message += incoming ? tr(" 可将游戏版本和加载器填入「基本设置」，核对后点击「保存并安装」才会生效。")
                                : tr(" 已另存云端的版本信息，当前游戏版本未更改。");
            if (preserved.isEmpty()) preserved = QFileInfo(result->receivedManifest).absolutePath();
        }
        finish(message);
    });
    watcher->setFuture(InstanceSync::apply(manager, plan, {id, true, trust->isChecked()}, progress));
}

void InstanceSyncDialog::updateProgress() {
    if (!progress) return;
    if (progress->phase == SyncProgress::Publishing) {
        closeButton->setEnabled(false);
        status->setText(tr("正在保存已验证的文件…"));
    } else if (progress->cancelled) {
        status->setText(tr("正在取消同步…"));
    } else if (progress->phase == SyncProgress::Scanning) {
        status->setText(tr("正在比较本机和云端文件，已检查 %1 个…").arg(QLocale().toString(progress->files.load())));
        bar->setRange(0, 0);
    } else {
        const auto done = progress->bytes.load();
        const auto total = progress->total.load();
        status->setText(tr("正在校验和传输 · %1 / %2").arg(sizeText(done), sizeText(total)));
        if (total > 0) {
            bar->setRange(0, 1000);
            bar->setValue(int(qMin<qint64>(1000, done * 1000 / total)));
        }
    }
}

void InstanceSyncDialog::finish(const QString &message) {
    timer->stop();
    progress.reset();
    mode = Mode::Idle;
    status->setText(message);
    updateControls();
}

void InstanceSyncDialog::reject() {
    if (mode == Mode::Idle) return QDialog::reject();
    if (progress && progress->phase != SyncProgress::Publishing) progress->cancelled = true;
    updateControls();
    if (mode == Mode::Checking) manager.cancel();
}
