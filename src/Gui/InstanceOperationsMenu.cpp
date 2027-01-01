#include "Gui/InstanceTreeWidget.hpp"
#include "GameInstance/InstanceOperations.hpp"
#include "GameInstance/dotMinecraft.hpp"
#include <QCoreApplication>
#include <QAction>
#include <QCloseEvent>
#include <QDialog>
#include <QFutureWatcher>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPointer>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QTextDocument>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QtConcurrentRun>

namespace {
using namespace zml::instances;

QLabel *plain(const QString &text = {}) {
    auto *label = new QLabel(text);
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    return label;
}

QString caption(Operation mode) {
    switch (mode) {
    case Operation::Rename: return QObject::tr("重命名实例");
    case Operation::Restore: return QObject::tr("恢复实例");
    case Operation::Delete:
    case Operation::Purge: return QObject::tr("永久删除");
    case Operation::Trash: break;
    }
    return {};
}

QString summary(const Change &item) {
    const auto folder = item.versionAsInstance ? QStringLiteral("versions/") : QStringLiteral("instances/");
    const auto path = QDir::toNativeSeparators(QDir(item.root).filePath(folder + item.name));
    const auto next = QDir::toNativeSeparators(QDir(item.root).filePath(folder + item.newName));
    QStringList lines;
    if (item.deleted.isValid()) {
        lines << QObject::tr("%1 · %2 · 条目 %3")
                     .arg(item.versionAsInstance ? QObject::tr("版本绑定实例") : QObject::tr("独立实例"),
                          item.deleted.toLocalTime().toString("yyyy-MM-dd HH:mm:ss"), item.trashId.left(8));
    }
    switch (item.operation) {
    case Operation::Rename:
        lines << QObject::tr("将「%1」改名为「%2」").arg(item.name, item.newName) << path + "\n→ " + next;
        if (item.versionAsInstance)
            lines << QObject::tr("同步调整版本文件名和本地版本引用，保留客户端 JAR 的内容。");
        if (!item.references.isEmpty())
            lines << QObject::tr("同时更新 %1 个关联入口").arg(item.references.size())
                     + "\n" + item.references.join(", ");
        break;
    case Operation::Delete:
        lines << QObject::tr("永久删除实例「%1」？").arg(item.name)
              << QObject::tr("实例目录、存档、模组、设置和本地快照都将删除，无法恢复。")
              << path;
        return lines.join("\n\n");
    case Operation::Trash: return {};
    case Operation::Restore:
        lines << QObject::tr("将「%1」恢复到").arg(item.name) << next
              << (item.parent.isEmpty() ? QObject::tr("放回「所有实例」顶层") : QObject::tr("放回分组「%1」").arg(item.parent));
        break;
    case Operation::Purge: {
        const QLocale locale;
        const auto size = item.bytes < 1024 ? locale.toString(item.bytes) + QStringLiteral(" B")
                                            : locale.formattedDataSize(item.bytes);
        lines << QObject::tr("永久删除回收站中的「%1」").arg(item.name)
              << QDir::toNativeSeparators(QDir(item.root).filePath("zml/instance-trash/" + item.trashId))
              << QObject::tr("包括存档、模组、配置和历史记录，共 %1 个文件（%2）。")
                     .arg(QString::number(item.files), size)
              << QObject::tr("删除后无法恢复。共享文件和游戏版本会保留。");
        return lines.join("\n\n");
    }
    }
    if (item.hadHistory) lines << QObject::tr("配置修订版和快照会保留。");
    lines << (item.selectedInstance.isEmpty() ? QObject::tr("操作后没有选中的实例。")
                                               : QObject::tr("操作后选中「%1」。").arg(item.selectedInstance));
    return lines.join("\n\n");
}

// 同一弹窗完成预览、修正重名、返回及确认。后台只接收路径和预览值，不捕获页面引用。
class OperationsDialog final : public QDialog {
  Q_DECLARE_TR_FUNCTIONS(OperationsDialog)
public:
    OperationsDialog(Operation mode, QDir root, QDir game, std::optional<FileIdentity> source, QWidget *parent)
        : QDialog(parent), mode(mode), root(std::move(root)), game(std::move(game)), source(source) {
        setObjectName("instanceOperationsDialog");
        setAttribute(Qt::WA_DeleteOnClose);
        setWindowTitle(bin() ? tr("实例回收站") : caption(mode));
        if (mode == Operation::Delete) resize(460, 190);
        else resize(bin() ? 790 : 560, bin() ? 470 : 360);
        auto *layout = new QVBoxLayout(this);
        if (mode == Operation::Delete) layout->setContentsMargins(20, 16, 20, 16);
        layout->setSpacing(12);
        details = plain();
        details->setObjectName("instanceOperationSummary");
        layout->addWidget(details);
        reviewText = new QPlainTextEdit;
        reviewText->setObjectName("instanceOperationReview");
        reviewText->setAccessibleName(tr("操作预览"));
        reviewText->setReadOnly(true);
        reviewText->setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
        layout->addWidget(reviewText, 1);
        list = new QTreeWidget;
        list->setObjectName("instanceTrashEntries");
        list->setAccessibleName(tr("已移入回收站的实例"));
        list->setRootIsDecorated(false);
        list->setAlternatingRowColors(true);
        list->setHeaderLabels({tr("名称"), tr("类型"), tr("原分组"), tr("移入时间"), tr("编号"), tr("状态")});
        list->header()->setStretchLastSection(false);
        list->header()->setSectionResizeMode(QHeaderView::Interactive);
        list->header()->setSectionResizeMode(0, QHeaderView::Stretch);
        list->header()->setMinimumSectionSize(64);
        layout->addWidget(list, 1);
        prompt = plain(bin() ? tr("恢复名称（有重名时可修改）") : tr("新名称"));
        name = new QLineEdit;
        name->setObjectName("instanceOperationName");
        name->setAccessibleName(prompt->text());
        prompt->setBuddy(name);
        layout->addWidget(prompt);
        layout->addWidget(name);
        purgePrompt = plain();
        layout->addWidget(purgePrompt);
        typed = new QLineEdit;
        typed->setObjectName("instancePurgeName");
        typed->setAccessibleName(tr("输入原名确认永久删除"));
        purgePrompt->setBuddy(typed);
        layout->addWidget(typed);
        status = plain();
        status->setObjectName("instanceOperationStatus");
        layout->addWidget(status);
        progress = new QProgressBar;
        progress->setRange(0, 0);
        layout->addWidget(progress);
        auto *buttons = new QHBoxLayout;
        layout->addLayout(buttons);
        auto button = [&](const QString &text, const QString &id, auto slot) {
            auto *item = new QPushButton(text);
            item->setObjectName(id);
            item->setAutoDefault(false);
            buttons->addWidget(item);
            connect(item, &QPushButton::clicked, this, slot);
            return item;
        };
        purge = button(tr("预览永久删除…"), "previewInstancePurge", [this] { prepare(Operation::Purge); });
        back = button(tr("返回"), "instanceOperationBack", [this] {
            preview.reset();
            status->clear();
            typed->clear();
            updateControls();
        });
        buttons->addStretch();
        cancel = button(tr("取消"), "cancelInstanceOperation", &OperationsDialog::reject);
        review = button(mode == Operation::Delete ? tr("重新检查") : bin() ? tr("预览恢复…") : tr("预览…"),
                        "previewInstanceOperation", [this] { prepare(this->mode); });
        confirm = button({}, "confirmInstanceOperation", &OperationsDialog::commit);
        if (mode == Operation::Delete) confirm->setProperty("danger", true);
        connect(name, &QLineEdit::textChanged, this, [this] { updateControls(); });
        connect(typed, &QLineEdit::textChanged, this, [this] { updateControls(); });
        connect(list, &QTreeWidget::currentItemChanged, this, [this] {
            const auto *item = current();
            name->setText(item ? item->name : QString{});
            status->setText(item ? item->error : QString{});
            updateControls();
        });
        if (mode == Operation::Rename) name->setText(this->game.dirName());
        updateControls();
    }

    std::function<void(const Change &)> completed;
    std::function<void(const QString &)> failed;
    InstanceTreeWidget::MoveGuard moving;
    std::function<void(const QString &)> aborted;

    void start() {
        open();
        if (bin()) loadTrash();
        else if (mode == Operation::Delete) prepare(mode);
        else {
            name->setFocus();
            name->selectAll();
        }
    }

    void reject() override {
        if (!busy) {
            QDialog::reject();
            return;
        }
        if (permanent) return;
        stopped->store(true);
        cancel->setEnabled(false);
        status->setText(tr("正在取消，等待当前步骤结束…"));
    }

protected:
    void closeEvent(QCloseEvent *event) override {
        if (busy) {
            event->ignore();
            reject();
        } else {
            QDialog::closeEvent(event);
        }
    }

private:
    bool bin() const { return mode == Operation::Restore; }
    const TrashEntry *current() const {
        const auto index = list->indexOfTopLevelItem(list->currentItem());
        return index >= 0 && index < entries.size() ? &entries.at(index) : nullptr;
    }

    void updateControls() {
        const bool viewing = preview.has_value();
        const bool direct = mode == Operation::Delete;
        const bool needsName = viewing && preview->change().operation == Operation::Purge;
        const auto *item = current();
        const bool usable = !bin() || (item && item->error.isEmpty());
        list->setVisible(bin() && !viewing);
        list->setEnabled(!busy);
        const bool editing = !viewing && !direct && (!bin() || (usable && !item->purging));
        name->setVisible(editing);
        name->setEnabled(!busy);
        prompt->setVisible(editing);
        purgePrompt->setVisible(needsName);
        typed->setVisible(needsName);
        typed->setEnabled(!busy);
        purge->setVisible(bin() && !viewing);
        purge->setEnabled(usable && !busy);
        review->setVisible(!viewing && (!direct || !busy));
        review->setEnabled(!busy && usable && (direct ||
                           (editing && !name->text().trimmed().isEmpty())));
        back->setVisible(viewing && !direct);
        back->setEnabled(!busy);
        confirm->setVisible(viewing);
        confirm->setEnabled(!busy && viewing && (!needsName || typed->text() == preview->change().name));
        cancel->setEnabled(!permanent && (!busy || !stopped->load()));
        cancel->setText(!busy && bin() && !viewing ? tr("关闭") : tr("取消"));
        progress->setVisible(busy);
        status->setVisible(!status->text().isEmpty());
        if (viewing) {
            confirm->setText(caption(preview->change().operation));
        } else if (bin()) {
            details->setText(entries.isEmpty() && !busy ? tr("此游戏目录的回收站为空。")
                : tr("选择要恢复的实例，或预览永久删除会移除的文件。"));
        } else {
            details->setText(QDir::toNativeSeparators(game.absolutePath()));
        }
        // 标签不能折断很长的连续文件名，此时复用可换行、可复制的预览框。
        const auto margins = layout()->contentsMargins();
        const auto available = width() - margins.left() - margins.right();
        const bool showSummary = !viewing || direct;
        const auto maxHeight = 16 * details->fontMetrics().height();
        const bool longPath = showSummary && !bin() &&
            (details->minimumSizeHint().width() > available || details->heightForWidth(available) > maxHeight);
        if (longPath && reviewText->toPlainText() != details->text())
            reviewText->setPlainText(details->text());
        details->setVisible(showSummary && !longPath);
        reviewText->setVisible(!showSummary || longPath);
        if (direct && viewing && !busy) {
            const auto textHeight = longPath ? maxHeight : details->heightForWidth(available);
            const auto needed = textHeight + margins.top() + margins.bottom() +
                                layout()->spacing() + confirm->sizeHint().height();
            if (needed > height()) resize(width(), needed);
        }
    }

    template <typename Job, typename Done>
    void background(const QString &message, Job job, Done done, bool irreversible = false) {
        if (busy) return;
        busy = true;
        permanent = irreversible;
        stopped = std::make_shared<std::atomic_bool>(false);
        status->setText(message);
        updateControls();
        using T = decltype(job(stopped));
        auto *watch = new QFutureWatcher<T>(this);
        connect(watch, &QFutureWatcher<T>::finished, this, [this, watch, done = std::move(done)] {
            auto result = watch->result();
            watch->deleteLater();
            busy = permanent = false;
            status->clear();
            done(std::move(result));
        });
        watch->setFuture(QtConcurrent::run(std::move(job), stopped));
    }

    void failure(const QString &message) {
        preview.reset();
        typed->clear();
        status->setText(message);
        updateControls();
        failed(message);
    }

    void loadTrash(const QString &error = {}, const QString &selected = {}) {
        background(tr("正在读取回收站…"), [root = root](Cancel stop) { return trashEntries(root, stop); },
                   [this, error, selected](Result<QList<TrashEntry>> result) {
            if (stopped->load()) return reject();
            list->clear();
            entries.clear();
            if (!result) return failure(error.isEmpty() ? result.error() : error + '\n' + result.error());
            entries = std::move(*result);
            QTreeWidgetItem *chosen = nullptr;
            for (const auto &item : std::as_const(entries)) {
                auto *row = new QTreeWidgetItem(list, {
                    item.error.isEmpty() ? item.name : item.id,
                    !item.error.isEmpty() ? QString{} : item.versionAsInstance ? tr("版本绑定实例") : tr("独立实例"),
                    !item.error.isEmpty() ? QString{} : item.parent.isEmpty() ? tr("未分组") : item.parent,
                    item.deleted.toLocalTime().toString("yyyy-MM-dd HH:mm:ss"),
                    item.id.left(8),
                    !item.error.isEmpty() ? tr("无法确认能否恢复") : item.purging ? tr("删除中断") : tr("可恢复")});
                row->setToolTip(0, item.id);
                if (!item.parent.isEmpty()) row->setToolTip(2, Qt::convertFromPlainText(item.parent));
                row->setToolTip(4, item.id);
                if (item.id == selected) chosen = row;
            }
            const auto spacing = list->fontMetrics().height();
            for (int column = 1; column < list->columnCount(); ++column) {
                list->resizeColumnToContents(column);
                const auto width = qMin(list->columnWidth(column) + spacing, spacing * 14);
                list->setColumnWidth(column, width);
            }
            list->setCurrentItem(chosen ? chosen : list->topLevelItem(0));
            if (!error.isEmpty()) return failure(error);
            updateControls();
        });
    }

    void prepare(Operation action) {
        if (busy || preview) return;
        const auto id = current() ? current()->id : QString{};
        background(tr("正在检查实例、分组和相关版本文件…"),
                   [action, game = game, root = root, id, value = name->text()](Cancel stop) {
            if (action == Operation::Rename) return previewRename(game, value, stop);
            if (action == Operation::Delete) return previewDelete(game, stop);
            if (action == Operation::Purge) return previewPurge(root, id, stop);
            return previewRestore(root, id, value, stop);
        }, [this](Result<Preview> result) {
            if (stopped->load()) return reject();
            if (!result) return failure(result.error());
            if (source && result->change().sourceIdentity != *source)
                return failure(tr("实例目录已更换，请重新选择。"));
            if (bin() && (!current() || current()->instanceId != result->change().instanceId ||
                          current()->deleted != result->change().deleted || current()->name != result->change().name))
                return failure(tr("回收站条目已更换，请重新打开。"));
            preview = std::move(*result);
            if (mode == Operation::Delete) details->setText(summary(preview->change()));
            else reviewText->setPlainText(summary(preview->change()));
            if (preview->change().operation == Operation::Purge) {
                const auto prompt = tr("请输入原名「%1」确认永久删除。");
                const auto &original = preview->change().name;
                const auto metrics = purgePrompt->fontMetrics();
                auto shortName = metrics.elidedText(original, Qt::ElideMiddle, 30 * metrics.averageCharWidth());
                // 有 buddy 的 QLabel 会把单个 & 当成快捷键标记。
                purgePrompt->setText(prompt.arg(shortName.replace('&', "&&")));
                purgePrompt->setToolTip(Qt::convertFromPlainText(prompt.arg(original)));
                purgePrompt->setAccessibleName(prompt.arg(original));
            }
            updateControls();
            if (typed->isVisible()) typed->setFocus();
            else cancel->setFocus();
        });
    }

    void commit() {
        if (busy || !preview || !confirm->isEnabled()) return;
        const bool deleting = mode == Operation::Delete || preview->change().operation == Operation::Purge;
        if (!bin()) {
            const auto allowed = moving(game.absolutePath());
            if (!allowed) return failure(allowed.error());
        }
        background(deleting ? tr("正在永久删除，完成前请勿关闭启动器…") : tr("正在保存更改…"),
                   [plan = *preview, deleting, value = typed->text()](Cancel stop) {
            return zml::instances::apply(plan, deleting ? Confirmation::DeletePermanently : Confirmation::Proceed,
                                         value, stop);
        }, [this, deleting](Result<Change> result) {
            if (!result) {
                if (!bin()) aborted(game.absolutePath());
                if (stopped->load() && result.error() == tr("已取消操作。")) return reject();
                if (bin() && deleting) {
                    const auto id = preview->change().trashId;
                    preview.reset();
                    typed->clear();
                    return loadTrash(result.error(), id);
                }
                return failure(result.error());
            }
            const auto notify = completed;
            accept();
            notify(*result);
        }, deleting);
    }

    Operation mode;
    QDir root, game;
    std::optional<FileIdentity> source;
    QList<TrashEntry> entries;
    std::optional<Preview> preview;
    bool busy = false, permanent = false;
    Cancel stopped;
    QLabel *details, *prompt, *purgePrompt, *status;
    QPlainTextEdit *reviewText;
    QTreeWidget *list;
    QLineEdit *name, *typed;
    QProgressBar *progress;
    QPushButton *back, *cancel, *review, *confirm, *purge;
};
} // namespace

void InstanceTreeWidget::enableInstanceOperations(MoveGuard guard) {
    if (renameInstance) return;
    tree->setAccessibleDescription(tr("双击或按回车选择实例。右键管理分组、重命名或永久删除实例。"));
    const auto action = [this, guard](const QString &text, const QString &id, Operation operation) {
        auto *item = new QAction(text, this);
        item->setObjectName(id);
        connect(item, &QAction::triggered, this, [this, operation, guard] {
            if (!validTree || !isEnabled() || findChild<QDialog *>("instanceOperationsDialog")) return;
            QDir game;
            std::optional<FileIdentity> source;
            if (operation != Operation::Restore) {
                const auto selected = currentNode();
                for (const auto &entry : std::as_const(minecraft.instances)) {
                    if (entry.name() != selected) continue;
                    game = entry.directory;
                    const auto path = (entry.versionAsInstance ? "versions/" : "instances/") + selected;
                    const auto identity = directoryIdentity(QFileInfo(game.path()).filesystemFilePath());
                    if (identity && game.absolutePath() == minecraft.dotMinecraftDirectory.absoluteFilePath(path))
                        source = *identity;
                    break;
                }
                if (!source) return showError(tr("实例路径已更改或无法访问，请重新加载游戏目录。"));
            }
            auto *dialog = new OperationsDialog(operation, minecraft.dotMinecraftDirectory, game, source, this);
            dialog->failed = [this](const QString &message) { showError(message); };
            dialog->moving = [this, guard](const QString &path) -> Result<void> {
                if (guard) {
                    if (auto allowed = guard(path); !allowed) return allowed;
                }
                emit instanceAboutToMove(path);
                return {};
            };
            dialog->aborted = [this](const QString &path) { emit instanceMoveAborted(path); };
            dialog->completed = [self = QPointer<InstanceTreeWidget>(this)](const Change &change) {
                if (!self) return;
                self->error->hide();
                if (change.operation == Operation::Purge) return;
                refreshInstances(self->minecraft);
                self->refresh();
                if (auto *target = self->items.value(change.newName.isEmpty() ? change.selectedInstance
                                                                             : change.newName)) {
                    self->tree->setCurrentItem(target);
                    for (auto *parent = target->parent(); parent; parent = parent->parent()) parent->setExpanded(true);
                }
                if (!change.warning.isEmpty()) self->showError(change.warning);
                if (self) emit self->treeChanged();
                if (self) emit self->instancesChanged(change.root);
            };
            dialog->start();
        });
        return item;
    };
    renameInstance = action(tr("重命名实例…"), "renameInstanceAction", Operation::Rename);
    deleteInstance = action(tr("删除实例…"), "deleteInstanceAction", Operation::Delete);
    legacyInstances = action(tr("管理旧版已删除实例…"), "legacyInstancesAction", Operation::Restore);
    updateActions();
}
