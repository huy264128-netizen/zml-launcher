#include "Gui/InstanceManagementPage.hpp"
#include "AppContext/AppContext.hpp"
#include "Automation/InstanceAutomation.hpp"
#include "Download/DownloadManager.hpp"
#include "Gui/InstanceAutomationDialog.hpp"
#include "Gui/InstanceLifecycleDialog.hpp"
#include "Gui/InstanceTreeWidget.hpp"
#include "Gui/InstanceResourcesWidget.hpp"
#include "Gui/InstalledModsWidget.hpp"
#include "Gui/PackMigrationDialog.hpp"
#include "InstallVersion/GameInstaller.hpp"
#include <QCheckBox>
#include <QComboBox>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QTabWidget>
#include <QTextDocument>
#include <algorithm>
#include <atomic>
#include <memory>

namespace {
namespace st = zml::storage;
namespace au = zml::automation;

st::SyncTarget targetFor(const DotMinecraft &root, const Instance &item) {
    const auto &spec = item.versionAsInstance && item.usingVersion ? item.usingVersion->spec : item.requiredVersion;
    return {root.dotMinecraftDirectory, item.directory, spec, root.modHashIndex, item.mods};
}

void showAutomationStatus(QLabel *status, const QDir &game, const QString &message) {
    const auto pattern = InstanceManagementPage::tr("%1 · %2");
    const auto full = pattern.arg(game.dirName(), message);
    const auto metrics = status->fontMetrics();
    constexpr int sidebarWidth = 300;
    const auto name = metrics.elidedText(game.dirName(), Qt::ElideMiddle, sidebarWidth * 2 / 3);
    // 优先保留开头的操作提示。连续的长文件名仍可能挤宽侧栏。
    const auto summary = metrics.elidedText(message.simplified(), Qt::ElideRight, 2 * sidebarWidth);
    status->setText(pattern.arg(name, summary));
    if (status->minimumSizeHint().width() > sidebarWidth) {
        const auto compact = metrics.elidedText(message.simplified(), Qt::ElideMiddle, sidebarWidth - metrics.height());
        status->setText(pattern.arg(name, compact));
    }
    status->setToolTip(Qt::convertFromPlainText(full));
    status->setAccessibleName(full);
    status->show();
}
} // namespace

bool InstanceManagementPage::hasActiveWork() const {
    return busy || installer.isInstalling() || policies->hasJobs() || mods->hasActiveWork() ||
           std::ranges::any_of(resourcePages, &InstanceResourcesWidget::hasActiveWork) ||
           (tree && tree->findChild<QDialog *>("instanceOperationsDialog"));
}

QString InstanceManagementPage::currentMinecraftDirectory() const {
    return minecraft ? minecraft->dotMinecraftDirectory.path() : QString{};
}

QString InstanceManagementPage::selectedInstanceDirectory() const {
    if (!minecraft || creating) return {};
    const auto name = instanceName->text();
    for (const auto &item : std::as_const(minecraft->instances))
        if (item.name() == name) return item.directory.path();
    return {};
}

void InstanceManagementPage::rescanRootsForStorage(const QStringList &) {
    rescanRoots();
}

bool InstanceManagementPage::openLifecycleFor(const QString &root, const QString &game,
                                              const FileIdentity &identity, QWidget *parent, bool snapshots) {
    if (busy || hasActiveWork()) return false;
    const auto actual = directoryIdentity(QFileInfo(game).filesystemFilePath());
    if (!actual || *actual != identity || policies->isRunning(QDir(game))) return false;
    bool matched = false;
    for (const auto &mc : std::as_const(context.minecraftDirs)) {
        if (mc.dotMinecraftDirectory.path() != root) continue;
        for (const auto &item : std::as_const(mc.instances))
            if (item.directory.path() == game) { matched = true; break; }
        if (matched) break;
    }
    if (!matched) return false;
    auto *dialog = new InstanceLifecycleDialog(QDir(root), QDir(game), parent ? parent : this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    setBusy(true);
    connect(dialog, &QDialog::finished, this, [this, dialog, root, game](int result) {
        setBusy(false);
        refreshResources(game);
        if (result == QDialog::Accepted) rescanRoots(root);
        emit storageContextChanged();
    });
    if (snapshots) dialog->showSnapshots();
    dialog->open();
    return true;
}

bool InstanceManagementPage::openAutomationFor(const QString &root, const QString &game,
                                               const FileIdentity &identity, QWidget *parent) {
    if (busy || hasActiveWork()) return false;
    const auto actual = directoryIdentity(QFileInfo(game).filesystemFilePath());
    if (!actual || *actual != identity) return false;
    std::optional<st::SyncTarget> target;
    for (const auto &mc : std::as_const(context.minecraftDirs)) {
        if (mc.dotMinecraftDirectory.path() != root) continue;
        for (const auto &item : std::as_const(mc.instances)) {
            if (item.directory.path() == game && item.mods.isFor(QDir(game))) {
                target = targetFor(mc, item);
                break;
            }
        }
        if (target) break;
    }
    if (!target) return false;
    auto *dialog = new InstanceAutomationDialog(*policies, std::move(*target), parent ? parent : this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    setBusy(true);
    connect(dialog, &InstanceAutomationDialog::versionRequested, this,
            [this, dir = QDir(game)](const VersionSpec &spec) { prefillVersion(dir, spec); });
    connect(dialog, &QDialog::finished, this, [this, game] {
        setBusy(false);
        refreshMods(game);
        refreshResources(game);
        emit storageContextChanged();
    });
    dialog->open();
    return true;
}

void InstanceManagementPage::setupAutomation() {
    policies->setTargetResolver([this](const QDir &game) -> std::optional<st::SyncTarget> {
        for (const auto &root : std::as_const(context.minecraftDirs)) {
            for (const auto &item : root.instances) {
                if (item.directory.absolutePath() == game.absolutePath() && item.mods.isFor(game))
                    return targetFor(root, item);
            }
        }
        return {};
    });
    const auto show = [this](const QDir &game, const QString &message) {
        showAutomationStatus(automationStatus, game, message);
    };
    connect(policies, &au::InstanceAutomation::stageChanged, this,
            [this, show](QUuid id, QDir game, au::Stage stage) {
        emit busyChanged();
        if (policies->activeJob(game) != id) return;
        switch (stage) {
        case au::Stage::Queued: show(game, tr("自动任务已排队")); break;
        case au::Stage::Snapshot: show(game, tr("正在生成恢复点…")); break;
        case au::Stage::WaitingForSync: show(game, tr("等待其他同步任务结束…")); break;
        case au::Stage::Checking: show(game, tr("正在核对同步授权…")); break;
        case au::Stage::Previewing: show(game, tr("正在比较本机和云端的文件…")); break;
        case au::Stage::Applying: show(game, tr("正在按已确认的方向同步…")); break;
        }
    });
    connect(policies, &au::InstanceAutomation::previewReady, this,
            [this, show](QUuid id, QDir game, const st::SyncPlan &plan) {
        if (policies->activeJob(game) == id)
            show(game, tr("找到 %1 个同步项，正在检查文件冲突和同步权限。").arg(plan.items().size()));
    });
    connect(policies, &au::InstanceAutomation::finished, this, [this, show](const au::Report &report) {
        if (policies->activeJob(report.game).isNull()) {
            auto message = report.message;
            if (report.outcome == au::Outcome::NeedsReview || report.outcome == au::Outcome::Failed)
                message = tr("请手动查看「基本设置」中的「实例自动化」或「云同步」。%1").arg(message);
            show(report.game, message);
        }
        if (report.outcome == au::Outcome::Synced) {
            refreshMods(report.game.absolutePath());
            refreshResources(report.game.absolutePath());
        }
        emit busyChanged();
        emit storageContextChanged();
    });
    connect(policies, &au::InstanceAutomation::retentionRequested, this,
            [show](const QDir &game, int keep, const QString &snapshot) {
        show(game, tr("实例快照已超过建议保留的 %1 份，所有快照均已保留。可在“设置 → 存储与备份”查看占用。最新恢复点为 %2")
                       .arg(keep).arg(QDir::toNativeSeparators(snapshot)));
    });
}

void InstanceManagementPage::syncWatchers() {
    QSet<QString> paths;
    for (const auto &root : std::as_const(context.minecraftDirs))
        for (const auto &item : root.instances) paths.insert(item.directory.absolutePath());
    if (minecraft)
        for (const auto &item : std::as_const(minecraft->instances)) paths.insert(item.directory.absolutePath());
    paths.remove(movingPath);
    for (const auto &path : watched - paths) {
        if (policies->isRunning(QDir(path)) || !policies->activeJob(QDir(path)).isNull()) paths.insert(path);
        else policies->forget(QDir(path));
    }
    for (const auto &path : std::as_const(paths)) {
        if (const auto result = policies->watch(QDir(path)); !result)
            showAutomationStatus(automationStatus, QDir(path), result.error());
    }
    watched = std::move(paths);
}

void InstanceManagementPage::openAutomation() {
    if (busy || creating || !minecraft) return;
    for (const auto &item : std::as_const(minecraft->instances)) {
        if (item.name() != instanceName->text()) continue;
        auto *dialog = new InstanceAutomationDialog(*policies, targetFor(*minecraft, item), this);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        setBusy(true);
        connect(dialog, &InstanceAutomationDialog::versionRequested, this,
                [this, game = item.directory](const VersionSpec &spec) { prefillVersion(game, spec); });
        connect(dialog, &QDialog::finished, this, [this, game = item.directory.absolutePath()] {
            setBusy(false);
            refreshMods(game);
            refreshResources(game);
            emit storageContextChanged();
        });
        dialog->open();
        return;
    }
}

void InstanceManagementPage::rescanRoots(const QString &onlyRoot, const QString &published,
                                         const QList<ModInfo> &verified) {
    for (auto &root : context.minecraftDirs) {
        if (!onlyRoot.isEmpty() && root.dotMinecraftDirectory.absolutePath() != onlyRoot) continue;
        context.initializeInstances(root);
        if (!published.isEmpty()) {
            for (const auto &item : std::as_const(root.instances)) {
                if (item.name() != published) continue;
                for (const auto &info : verified)
                    for (const auto &release : info.releases) item.mods.rememberRelease(info.project.ref, release);
            }
        }
        refreshInstances(root, {});
    }
    syncWatchers();
    refreshVersions();
    if (minecraft && !creating)
        for (const auto &item : std::as_const(minecraft->instances)) {
            if (item.name() != instanceName->text()) continue;
            refreshMods(item.directory.absolutePath());
            refreshResources(item.directory.absolutePath());
            break;
        }
    emit rootsRefreshed();
}

void InstanceManagementPage::setupMigrationPage() {
    for (const auto &item : std::as_const(minecraft->instances)) {
        if (item.name() != instanceName->text() || item.versionAsInstance) continue;
        auto *panel = new PackMigrationDialog(installer.downloads(), *minecraft, item, migrationPage);
        panel->embedIn(migrationPage);
        connect(panel, &PackMigrationDialog::taskAdded, this, &InstanceManagementPage::taskAdded);
        connect(panel, &PackMigrationDialog::busyChanged, this, [this](bool value) {
            setBusy(value, value ? migrationPage : nullptr);
        });
        // 嵌入页可以随时离开，发布和撤销都要立即刷新目录，不能等用户点「完成」。
        connect(panel, &PackMigrationDialog::instancesChanged, this, [this, panel] {
            rescanRoots(minecraft->dotMinecraftDirectory.absolutePath(), panel->publishedInstance(),
                        panel->verifiedReleases());
            emit storageContextChanged();
        });
        connect(panel, &QDialog::accepted, this, [this, panel] {
            tabs->setCurrentWidget(settings);
            status->setText(panel->completionMessage());
            migrationPage->takeWidget()->deleteLater();
        });
        return;
    }
}
