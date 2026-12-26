#include "Gui/InstanceSyncDialog.hpp"
#include "CloudStorage/StorageManager.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDesktopServices>
#include <QFutureWatcher>
#include <QGridLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QSignalBlocker>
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
        if (it.key() != "minecraft") text.append(it.key() + " " + it.value().toString());
    return text.join(" · ");
}

std::optional<VersionSpec> asVersion(const QJsonObject &object) {
    // 仅预填支持的单加载器设置，安装仍走实例管理原有的校验和确认流程。
    if (!object.contains("minecraft") || object.size() > 2) return {};
    VersionSpec spec;
    spec.minecraftVersion = object.value("minecraft").toString();
    spec.fabricVersion = object.value("fabric").toString();
    spec.forgeVersion = object.value("forge").toString();
    spec.neoforgeVersion = object.value("neoforge").toString();
    spec.optifineVersion = object.value("optifine").toString();
    spec.liteloaderVersion = object.value("liteloader").toString();
    spec.cleanroomLoaderVersion = object.value("cleanroom").toString();
    spec.riftVersion = object.value("rift").toString();
    spec.quiltVersion = object.value("quilt").toString();
    return spec;
}

QString transferSize(const SyncStats &stats) {
    const QLocale locale;
    return InstanceSyncDialog::tr("上传 %1 · 下载 %2 · 复用 %3 个内容块")
        .arg(locale.formattedDataSize(stats.uploadBytes), locale.formattedDataSize(stats.downloadBytes))
        .arg(stats.reusedBlocks);
}

bool ask(QWidget *parent, const QString &title, const QString &message) {
    QMessageBox question(QMessageBox::Question, title, message, QMessageBox::Yes | QMessageBox::No, parent);
    question.setObjectName("confirmInstanceSync");
    question.setOption(QMessageBox::Option::DontUseNativeDialog);
    question.setTextFormat(Qt::PlainText);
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
    layout->setContentsMargins(18, 16, 18, 16);
    layout->setSpacing(10);
    controls = new QWidget(this);
    auto *grid = new QGridLayout(controls);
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
    accounts = new QComboBox(controls);
    accounts->setAccessibleName(tr("存储账号"));
    accounts->setObjectName("syncAccount");
    accounts->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    grid->addWidget(new QLabel(tr("存储账号"), controls), 0, 0);
    grid->addWidget(accounts, 0, 1, 1, 3);
    destination = label(controls);
    destination->setObjectName("syncDestination");
    grid->addWidget(destination, 1, 1, 1, 3);
    channel = new QLineEdit(controls);
    channel->setAccessibleName(tr("同步编号"));
    channel->setObjectName("syncChannel");
    channel->setMaxLength(38);
    channel->setPlaceholderText(tr("新建编号，或粘贴另一台设备的同步编号"));
    auto *generate = button(controls, tr("新编号"), "newSyncChannel");
    auto *copy = button(controls, tr("复制编号"), "copySyncChannel");
    grid->addWidget(new QLabel(tr("同步编号"), controls), 2, 0);
    grid->addWidget(channel, 2, 1);
    grid->addWidget(generate, 2, 2);
    grid->addWidget(copy, 2, 3);

    auto *scope = new QHBoxLayout;
    worlds = new QCheckBox(tr("存档（含禁用项）"), controls);
    worlds->setObjectName("syncWorlds");
    mods = new QCheckBox(tr("模组（含禁用项）"), controls);
    mods->setObjectName("syncMods");
    manifest = new QCheckBox(tr("实例版本清单"), controls);
    manifest->setObjectName("syncManifest");
    for (auto *box : {worlds, mods, manifest}) scope->addWidget(box);
    scope->addStretch();
    save = button(controls, tr("保存绑定"), "saveSyncBinding");
    unbind = button(controls, tr("解绑"), "unbindSync");
    grid->addWidget(new QLabel(tr("同步内容"), controls), 3, 0);
    grid->addLayout(scope, 3, 1);
    grid->addWidget(unbind, 3, 2);
    grid->addWidget(save, 3, 3);
    grid->addWidget(label(controls, tr("另一台设备需使用同一存储位置和编号。存档可能含玩家资料和数据包。"
                                      "同步不含账号、JVM 参数、日志或启动器凭据。")), 4, 0, 1, 4);

    auto *actions = new QHBoxLayout;
    direction = new QComboBox(controls);
    direction->setAccessibleName(tr("同步方式"));
    direction->setObjectName("syncDirection");
    direction->addItem(tr("双向 · 冲突保留双方"), int(SyncDirection::Both));
    direction->addItem(tr("仅上传 · 本机优先"), int(SyncDirection::Upload));
    direction->addItem(tr("仅下载 · 云端优先"), int(SyncDirection::Download));
    revision = new QComboBox(controls);
    revision->setAccessibleName(tr("同步版本"));
    revision->setObjectName("syncRevision");
    revision->addItem(tr("当前版本"), QString{});
    inspect = button(controls, tr("检测并预览"), "previewInstanceSync");
    actions->addWidget(direction);
    actions->addWidget(revision, 1);
    grid->addWidget(new QLabel(tr("同步方式"), controls), 5, 0);
    grid->addLayout(actions, 5, 1, 1, 2);
    grid->addWidget(inspect, 5, 3);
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
    tree->setColumnWidth(1, 155);
    tree->setColumnWidth(2, 165);
    tree->setColumnWidth(3, 165);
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
    openFolder = button(this, tr("打开保留目录"), "openSyncCopies");
    fill = button(this, tr("将清单填入基本设置"), "useSyncManifest");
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
        QApplication::clipboard()->setText(channel->text());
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
            status->setText(tr("无法打开目录，请手动查看 %1").arg(preserved));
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
        revision->addItem(tr("当前版本"), QString{});
    }
    const auto id = accounts->currentData().toUuid();
    if (manager.state() == StorageManager::State::LoadError) status->setText(manager.loadError());
    else if (manager.busy()) status->setText(tr("正在读取云存储账号…"));
    else if (id.isNull()) status->setText(bound ? tr("原绑定账号不可用，请重新选择并保存绑定。")
                                                : tr("请在“管理账号”里添加本地文件夹、WebDAV 或网盘账号。"));
    else if (bound && id == bound->accountId && selection().destination != bound->destination)
        status->setText(tr("原账号的存储目标已改变。请核对新位置并重新保存绑定。"));
    else if (!bound || selection() != *bound) status->setText(tr("请先保存绑定。保存时不会传输游戏文件。"));
    else if (revision->currentData(Qt::UserRole + 1).toBool() &&
             direction->currentData().toInt() == int(SyncDirection::Upload))
        status->setText(tr("此版本只能另存副本。请选择可上传的当前版本，或改为仅下载。"));
    else if (needsS3Write())
        status->setText(tr("上传前需单独确认创建并读回一个 S3 测试对象。仅下载只读取已有清单。"));
    else status->setText(tr("退出游戏后点击“检测并预览”，确认前不会写入云端或替换本机内容。"));
    updateControls();
}

void InstanceSyncDialog::updateControls() {
    const auto selectionNow = selection();
    const bool idle = mode == Mode::Idle;
    const bool ready = manager.state() == StorageManager::State::Ready && !selectionNow.accountId.isNull();
    const bool same = bound && *bound == selectionNow;
    const auto path = accounts->currentData(Qt::UserRole + 2).toString();
    destination->setVisible(!path.isEmpty());
    destination->setText(destination->fontMetrics().elidedText(path, Qt::ElideMiddle, 590));
    destination->setToolTip(path);
    controls->setEnabled(idle);
    save->setEnabled(ready && !selectionNow.channel.isNull() && (selectionNow.mods || selectionNow.manifest || selectionNow.worlds));
    unbind->setEnabled(bool(bound));
    inspect->setText(needsS3Write() ? tr("验证 S3 读写…") : tr("检测并预览"));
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
            !ask(this, tr("更换同步绑定"), tr("改用当前账号、存储位置和同步编号？原位置与本机副本会保留。"))) return;
        if (current != selection()) return;
        const auto saved = InstanceSync::bind(target.game, account, current);
        if (!saved) return status->setText(saved.error());
        const auto reloaded = InstanceSync::binding(target.game);
        if (!reloaded) return status->setText(reloaded.error());
        bound = *reloaded;
        invalidate(true);
        status->setText(tr("已保存本机绑定。下一步可以检测并预览。"));
        return;
    }
}

void InstanceSyncDialog::removeBinding() {
    if (!ask(this, tr("解除绑定"), tr("仅移除本机绑定？不会删除云端文件、存档或已保留的副本。"))) return;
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
    status->setText(tr("正在检测服务能力…"));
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
    revision->addItem(plan.heads().size() > 1 ? tr("请选择一个并发版本") : tr("当前版本"), QString{});
    const auto heads = plan.heads();
    int historical = 0;
    for (const auto &id : plan.revisions()) {
        const auto prefix = heads.contains(id) ? tr("当前") : tr("历史副本 %1").arg(++historical);
        revision->addItem(prefix + " · " + id.left(12), id);
        revision->setItemData(revision->count() - 1, id, Qt::ToolTipRole);
        revision->setItemData(revision->count() - 1, !heads.contains(id) || heads.size() > 2, Qt::UserRole + 1);
    }
    revision->setCurrentIndex(qMax(0, revision->findData(selected)));
    if (plan.needsRevisionChoice())
        return finish(tr("有多个并发版本。请选择一个版本重新预览，默认只取回副本，不自动合并。"));
    bool conflict = false;
    tree->setUpdatesEnabled(false);
    for (const auto &item : plan.items()) {
        const bool version = item.group == "instance";
        const auto title = version ? tr("实例版本清单") : item.group == "mods" ? tr("整套模组") : item.group.mid(6);
        const auto action = item.action == Upload ? tr("上传新版本") :
                            item.action == PreserveBoth ? tr("另存云端副本") :
                            version ? tr("接收清单") : item.localFiles ? tr("保留旧版并更新") : tr("下载");
        const auto local = version ? describe(plan.localVersion()) :
            (item.localDisabled ? tr("已禁用 · %1 个文件") : tr("%1 个文件")).arg(item.localFiles);
        const auto remote = version ? describe(plan.remoteVersion()) :
            (item.remoteDisabled ? tr("已禁用 · %1 个文件") : tr("%1 个文件")).arg(item.remoteFiles);
        auto *row = new QTreeWidgetItem(tree, {title, (item.conflict ? tr("冲突 · ") : QString{}) + action, local, remote});
        for (int column = 0; column < 4; ++column) row->setToolTip(column, row->text(column));
        conflict |= item.conflict;
        for (const auto &file : item.differences) {
            const auto diff = file.localHash.isEmpty() ? tr("仅云端") :
                              file.remoteHash.isEmpty() ? tr("仅本机") :
                              file.localHash != file.remoteHash ? tr("内容不同") :
                              file.sharingChanged ? tr("共享状态变化") : tr("内容相同");
            auto *entry = new QTreeWidgetItem(row, {file.path, diff, file.localHash.left(12), file.remoteHash.left(12)});
            entry->setToolTip(0, file.path);
            entry->setToolTip(2, file.localHash);
            entry->setToolTip(3, file.remoteHash);
        }
    }
    tree->setUpdatesEnabled(true);
    QString info = transferSize(plan.estimate());
    if (!plan.revision().isEmpty()) info += tr(" · 云端版本 %1").arg(plan.revision().left(12));
    if (plan.mergesBranches()) info += tr("\n将以所选版本为基础发布新版本，两个旧分支均保留为历史副本。");
    summary->setText(info);
    if (plan.items().isEmpty() && !plan.mergesBranches())
        return finish(plan.canApply() ? tr("两端内容相同。确认后仅记录本次比对结果。") : tr("当前范围内没有需要同步的变更。"));
    finish(conflict ? tr("有冲突。双向模式仅另存云端副本，单向模式按所选方向更新。请展开条目核对差异。")
                    : tr("展开条目可查看文件和 SHA-256 摘要。更新时保留旧版。请仅同步自己信任的内容。"));
}

void InstanceSyncDialog::confirm() {
    if (mode != Mode::Idle || !bound || selection() != *bound || !apply->isEnabled()) return;
    const auto id = plan.id();
    const auto message = tr("确认按当前预览同步实例“%1”和存储账号“%2”？\n%3\n%4\n\n"
                            "存档按整个世界更新，模组按整套更新。本机旧版和冲突副本会保留在实例的 zml/cloud-sync 下。"
                            "云端采用追加版本，不会删除历史。").arg(target.game.dirName(), accounts->currentText(),
                                direction->currentText(), summary->text());
    if (!ask(this, tr("确认同步计划"), message) || id != plan.id()) return;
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
        if (!preserved.isEmpty()) message += tr(" 另存的副本可在保留目录查看。");
        if (!result->receivedManifest.isEmpty()) {
            if (QFileInfo(target.game.absolutePath()).dir().dirName() == "instances") incoming = asVersion(version);
            message += incoming ? tr(" 可将清单填入基本设置，核对并点击“保存并安装”后生效。")
                                : tr(" 已另存版本清单，未改动当前版本。");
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
        status->setText(tr("正在发布已校验的文件，请稍候…"));
    } else if (progress->cancelled) {
        status->setText(tr("正在取消，已校验的内容块将保留…"));
    } else if (progress->phase == SyncProgress::Scanning) {
        status->setText(tr("正在比对云端清单和本地文件，已检查 %1 个文件…").arg(progress->files.load()));
        bar->setRange(0, 0);
    } else {
        const auto done = progress->bytes.load();
        const auto total = progress->total.load();
        status->setText(tr("正在校验和传输 · %1 / %2").arg(QLocale().formattedDataSize(done), QLocale().formattedDataSize(total)));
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
