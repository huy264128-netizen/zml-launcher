#include "LauncherSpacing_p.hpp"
#include "Gui/InstanceTreeWidget.hpp"
#include "Gui/ThemeColors.hpp"
#include "GameInstance/dotMinecraft.hpp"
#include <QAction>
#include <QCollator>
#include <QComboBox>
#include <QDateTime>
#include <QSignalBlocker>
#include <QVersionNumber>
#include <QDrag>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QMimeData>
#include <QJsonDocument>
#include <QJsonObject>
#include <QUuid>
#include <QPointer>
#include <QInputDialog>
#include <QLabel>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMenu>
#include <QPainter>
#include <QSet>
#include <QStyle>
#include "LauncherIcon_p.hpp"
#include <QTextDocument>
#include <QTreeWidget>
#include <QVariantAnimation>
#include <QVBoxLayout>
#include <algorithm>
#include <utility>

namespace {
constexpr int nameRole = Qt::UserRole;
constexpr int folderRole = Qt::UserRole + 1;
enum Sort { Recent, Name, NameDescending, Newest, Oldest, Loader, Type };
enum Filter { All, Independent, Bound, Vanilla, Modded, Opened, Unopened, SpecificLoader };

QString loaderName(const VersionSpec &spec) {
    if (!spec.fabricVersion.isEmpty()) return "Fabric";
    if (!spec.quiltVersion.isEmpty()) return "Quilt";
    if (!spec.neoforgeVersion.isEmpty()) return "NeoForge";
    if (!spec.cleanroomLoaderVersion.isEmpty()) return "CleanroomLoader";
    if (!spec.forgeVersion.isEmpty()) return "Forge";
    if (!spec.optifineVersion.isEmpty()) return "OptiFine";
    if (!spec.liteloaderVersion.isEmpty()) return "LiteLoader";
    if (!spec.riftVersion.isEmpty()) return "Rift";
    return {};
}

constexpr auto nodeMime = "application/x-zml-instance-node";

LauncherIcon::Shape instanceShape(const Instance &instance) {
    const auto &spec = instance.usingVersion ? instance.usingVersion->spec : instance.requiredVersion;
    // 派生加载器优先于兼容的基础加载器，组合安装时优先展示主加载器。
    if (!spec.cleanroomLoaderVersion.isEmpty()) return LauncherIcon::CleanroomLoader;
    if (!spec.neoforgeVersion.isEmpty()) return LauncherIcon::NeoForge;
    if (!spec.quiltVersion.isEmpty()) return LauncherIcon::Quilt;
    if (!spec.fabricVersion.isEmpty()) return LauncherIcon::Fabric;
    if (!spec.forgeVersion.isEmpty()) return LauncherIcon::Forge;
    if (!spec.liteloaderVersion.isEmpty()) return LauncherIcon::LiteLoader;
    if (!spec.riftVersion.isEmpty()) return LauncherIcon::Rift;
    if (!spec.optifineVersion.isEmpty()) return LauncherIcon::OptiFine;
    return spec.minecraftVersion.isEmpty() ? LauncherIcon::Instance : LauncherIcon::Vanilla;
}

// 不调用 QTreeWidget 默认的 dropEvent/startDrag：默认实现会先移动或删除模型行，
// 无法满足校验及保存成功后才更新树的要求。
class InstanceTreeView final : public QTreeWidget {
public:
    explicit InstanceTreeView(QWidget *parent) : QTreeWidget(parent) {
        setDragEnabled(true);
        setAcceptDrops(true);
        setDragDropMode(QAbstractItemView::DragDrop);
        setDefaultDropAction(Qt::MoveAction);
        setDropIndicatorShown(false);
        highlight.setDuration(140);
        highlight.setStartValue(0.0);
        highlight.setEndValue(1.0);
        highlight.setEasingCurve(QEasingCurve::OutCubic);
        connect(&highlight, &QVariantAnimation::valueChanged, this, [this] {
            if (dropTarget.isValid()) viewport()->update();
        });
    }
    std::function<bool(const QString &, const QString &, bool)> handleMove;
    std::function<void(QTreeWidgetItem *)> activateInstance;

protected:
    void keyPressEvent(QKeyEvent *event) override {
        if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) &&
            event->modifiers() == Qt::NoModifier && currentItem()) {
            if (currentItem()->data(0, folderRole).toBool())
                currentItem()->setExpanded(!currentItem()->isExpanded());
            else if (!event->isAutoRepeat())
                activateInstance(currentItem());
            event->accept();
            return;
        }
        QTreeWidget::keyPressEvent(event);
    }
    QStringList mimeTypes() const override { return {QString::fromLatin1(nodeMime)}; }
    QMimeData *mimeData(const QList<QTreeWidgetItem *> &items) const override {
        if (items.size() != 1 || !items.first()->flags().testFlag(Qt::ItemIsDragEnabled)) return nullptr;
        const auto name = items.first()->data(0, nameRole).toString();
        if (name.isEmpty()) return nullptr;
        auto *mime = new QMimeData;
        mime->setData(nodeMime, QJsonDocument(QJsonObject{{"tree", identity}, {"name", name}}).toJson());
        return mime;
    }
    Qt::DropActions supportedDropActions() const override { return Qt::MoveAction; }
    void startDrag(Qt::DropActions) override {
        const auto items = selectedItems();
        auto *mime = mimeData(items);
        if (!mime) return;
        QPointer<QDrag> drag = new QDrag(this);
        drag->setMimeData(mime);
        drag->setPixmap(dragPreview(items.first()));
        // 预览略偏离指针，避免遮住落点。
        drag->setHotSpot(QPoint(-12, -8));
        drag->exec(Qt::MoveAction, Qt::MoveAction);
        if (drag) drag->deleteLater();
    }
    void dragEnterEvent(QDragEnterEvent *event) override {
        if (sourceName(event->mimeData()).isEmpty() || !(event->possibleActions() & Qt::MoveAction)) {
            event->ignore();
            return;
        }
        event->setDropAction(Qt::MoveAction);
        event->accept();
    }
    void dragMoveEvent(QDragMoveEvent *event) override {
        const auto name = sourceName(event->mimeData());
        const auto parent = targetName(event->position().toPoint());
        if (name.isEmpty() || !parent || !(event->possibleActions() & Qt::MoveAction) ||
            !handleMove || !handleMove(name, *parent, false)) {
            setDropTarget(nullptr);
            event->ignore();
            return;
        }
        auto *target = itemAt(event->position().toPoint());
        setDropTarget(target);
        if (target) target->setExpanded(true);
        event->setDropAction(Qt::MoveAction);
        event->accept();
    }
    void dragLeaveEvent(QDragLeaveEvent *event) override {
        setDropTarget(nullptr);
        QTreeWidget::dragLeaveEvent(event);
    }
    void dropEvent(QDropEvent *event) override {
        setDropTarget(nullptr);
        const auto name = sourceName(event->mimeData());
        const auto parent = targetName(event->position().toPoint());
        if (name.isEmpty() || !parent || !(event->possibleActions() & Qt::MoveAction) ||
            !handleMove || !handleMove(name, *parent, true)) {
            event->ignore();
            return;
        }
        event->setDropAction(Qt::MoveAction);
        event->accept();
    }

    void drawRow(QPainter *painter, const QStyleOptionViewItem &option,
                 const QModelIndex &index) const override {
        QTreeWidget::drawRow(painter, option, index);
        if (index != dropTarget) return;
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        painter->setOpacity(highlight.currentValue().toReal());
        const auto *theme = ThemeColors::current();
        auto accent = theme ? theme->focus : palette().highlight().color();
        painter->setPen(accent);
        accent.setAlpha(42);
        painter->setBrush(accent);
        painter->drawRoundedRect(option.rect.adjusted(1, 1, -1, -1), 5, 5);
        painter->restore();
    }

private:
    QPersistentModelIndex dropTarget;
    QVariantAnimation highlight;
    void setDropTarget(QTreeWidgetItem *item) {
        const auto index = indexFromItem(item);
        if (dropTarget == index) return;
        highlight.stop();
        if (dropTarget.isValid()) viewport()->update();
        dropTarget = index;
        if (index.isValid()) highlight.start();
    }
    QPixmap dragPreview(const QTreeWidgetItem *item) const {
        const auto labelFont = item->font(0).resolve(font());
        const QFontMetrics metrics(labelFont);
        const int icon = style()->pixelMetric(QStyle::PM_SmallIconSize, nullptr, this);
        const auto label = metrics.elidedText(item->text(0), Qt::ElideRight, 240);
        const QSize size(10 + icon + 6 + metrics.horizontalAdvance(label) + 10,
                         std::max(icon, metrics.height()) + 12);
        QPixmap preview(size * devicePixelRatioF());
        preview.setDevicePixelRatio(devicePixelRatioF());
        preview.fill(Qt::transparent);
        QPainter painter(&preview);
        painter.setRenderHint(QPainter::Antialiasing);
        const auto *theme = ThemeColors::current();
        painter.setPen(theme ? theme->focus : palette().highlight().color());
        painter.setBrush(palette().base());
        painter.drawRoundedRect(QRectF(QPointF(), size).adjusted(1, 1, -1, -1), 7, 7);
        item->icon(0).paint(&painter, 10, (size.height() - icon) / 2, icon, icon);
        painter.setFont(labelFont);
        painter.setPen(palette().text().color());
        painter.drawText(QRect(QPoint(), size).adjusted(16 + icon, 0, -8, 0),
                         Qt::AlignVCenter | Qt::AlignLeft | Qt::TextSingleLine, label);
        return preview;
    }
    const QString identity = QUuid::createUuid().toString();
    QString sourceName(const QMimeData *mime) const {
        const auto object = QJsonDocument::fromJson(mime->data(nodeMime)).object();
        if (object.value("tree").toString() != identity) return {};
        return object.value("name").toString();
    }
    std::optional<QString> targetName(const QPoint &position) const {
        const auto *item = itemAt(position);
        if (!item) return QString{}; // 空白区域表示根目录。
        if (!item->data(0, folderRole).toBool()) return std::nullopt;
        return item->data(0, nameRole).toString();
    }
};

}

InstanceTreeWidget::InstanceTreeWidget(DotMinecraft &minecraft, QWidget *parent)
    : QWidget(parent), minecraft(minecraft) {
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(LauncherSpacing::gap);
    create = new QAction(tr("新建分组…"), this);
    rename = new QAction(tr("重命名分组…"), this);
    removeEmpty = new QAction(tr("删除空分组"), this);
    removeEmpty->setObjectName("removeEmptyFolderAction");
    move = new QAction(tr("移至分组…"), this);
    search = new QLineEdit(this);
    search->setObjectName("instanceSearch");
    search->setPlaceholderText(tr("搜索实例或分组"));
    search->setAccessibleName(search->placeholderText());
    search->setClearButtonEnabled(true);
    layout->addWidget(search);
    connect(search, &QLineEdit::textChanged, this, &InstanceTreeWidget::filterTree);
    auto *controls = new QHBoxLayout;
    controls->setSpacing(LauncherSpacing::gap);
    layout->addLayout(controls);
    auto combo = [&](const QString &name, const QString &label) {
        auto *box = new QComboBox(this);
        box->setObjectName(name);
        box->setAccessibleName(label);
        box->setToolTip(label);
        box->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        controls->addWidget(box, 1);
        return box;
    };
    filter = combo("instanceFilter", tr("筛选实例"));
    filter->addItem(tr("全部实例"), All);
    filter->addItem(tr("独立实例"), Independent);
    filter->addItem(tr("版本实例"), Bound);
    filter->addItem(tr("原版"), Vanilla);
    filter->addItem(tr("有加载器"), Modded);
    filter->addItem(tr("已打开"), Opened);
    filter->addItem(tr("从未打开"), Unopened);
    sortOrder = combo("instanceSort", tr("排序方式"));
    sortOrder->addItem(tr("最近打开"), Recent);
    sortOrder->addItem(tr("名称升序"), Name);
    sortOrder->addItem(tr("名称降序"), NameDescending);
    sortOrder->addItem(tr("版本从新到旧"), Newest);
    sortOrder->addItem(tr("版本从旧到新"), Oldest);
    sortOrder->addItem(tr("加载器"), Loader);
    sortOrder->addItem(tr("实例类型"), Type);
    connect(filter, &QComboBox::currentIndexChanged, this, &InstanceTreeWidget::filterTree);
    connect(sortOrder, &QComboBox::currentIndexChanged, this, &InstanceTreeWidget::refresh);
    selection = new QLabel(this);
    selection->setObjectName("selectedInstanceLabel");
    selection->setTextFormat(Qt::PlainText);
    selection->setWordWrap(true);
    layout->addWidget(selection);
    auto *view = new InstanceTreeView(this);
    tree = view;
    view->handleMove = [this](const QString &name, const QString &parent, bool commit) {
        if (!validTree) return false;
        if (commit) return moveNode(name, parent);
        auto candidate = this->minecraft;
        return candidate.moveInstanceNode(name, parent).has_value();
    };
    tree->setObjectName("instanceTree");
    tree->setAccessibleName(tr("游戏实例"));
    tree->setAccessibleDescription(tr("双击或按回车选择实例。右键管理分组，调整分组不会移动游戏文件。"));
    tree->setHeaderHidden(true);
    tree->setUniformRowHeights(true);
    tree->setSelectionMode(QAbstractItemView::SingleSelection);
    tree->setEditTriggers(QAbstractItemView::NoEditTriggers);
    tree->setContextMenuPolicy(Qt::CustomContextMenu);
    layout->addWidget(tree, 1);
    error = new QLabel(this);
    error->setObjectName("instanceTreeError");
    error->setTextFormat(Qt::PlainText);
    error->setWordWrap(true);
    error->hide();
    layout->addWidget(error);
    connect(create, &QAction::triggered, this, &InstanceTreeWidget::promptCreate);
    connect(rename, &QAction::triggered, this, &InstanceTreeWidget::promptRename);
    connect(removeEmpty, &QAction::triggered, this, [this] { removeEmptyFolder(currentNode()); });
    connect(move, &QAction::triggered, this, &InstanceTreeWidget::promptMove);
    connect(tree, &QTreeWidget::itemSelectionChanged, this, &InstanceTreeWidget::updateActions);
    view->activateInstance = [this](QTreeWidgetItem *item) {
        if (!validTree || item->data(0, folderRole).toBool()) return;
        const auto name = item->data(0, nameRole).toString();
        if (const auto result = this->minecraft.selectInstance(name); !result) {
            showError(result.error());
            return;
        }
        error->hide();
        updateSelectedInstance();
        emit instanceSelected(name);
    };
    connect(tree, &QTreeWidget::itemDoubleClicked, this, view->activateInstance);
    connect(tree, &QTreeWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
        tree->setCurrentItem(tree->itemAt(pos));
        QMenu menu(this);
        menu.addAction(create);
        if (!renameInstance || !renameInstance->isEnabled()) menu.addAction(rename);
        menu.addAction(move);
        if (rename->isEnabled()) menu.addAction(removeEmpty);
        if (renameInstance && renameInstance->isEnabled()) {
            menu.addSeparator();
            menu.addActions({renameInstance, deleteInstance});
        }
        if (legacyInstances && currentNode().isEmpty() &&
            !QDir(this->minecraft.dotMinecraftDirectory.filePath("zml/instance-trash")).isEmpty()) {
            menu.addSeparator();
            menu.addAction(legacyInstances);
        }
        menu.exec(tree->viewport()->mapToGlobal(pos));
    });
    refresh();
}

QString InstanceTreeWidget::currentNode() const {
    const auto *item = tree->currentItem();
    return item ? item->data(0, nameRole).toString() : QString{};
}

void InstanceTreeWidget::showError(const QString &message) {
    error->setText(message);
    error->show();
    emit operationFailed(message);
}

void InstanceTreeWidget::refresh() {
    const auto selected = tree->currentItem() ? currentNode() : minecraft.selectedInstance;
    QSet<QString> expanded;
    for (auto it = items.cbegin(); it != items.cend(); ++it)
        if (it.value()->isExpanded()) expanded.insert(it.key());
    validTree = false;
    items.clear();
    tree->clear();
    if (auto valid = minecraft.validateInstanceNodes(); !valid) {
        updateActions();
        showError(valid.error());
        return;
    }
    const auto folderIcon = LauncherIcon::make(LauncherIcon::Folder);
    QHash<QString, QIcon> instanceIcons;
    QHash<LauncherIcon::Shape, QIcon> icons;
    for (const auto &instance : std::as_const(minecraft.instances)) {
        const auto shape = instanceShape(instance);
        auto &icon = icons[shape];
        if (icon.isNull()) icon = LauncherIcon::make(shape);
        instanceIcons.insert(instance.name(), icon);
    }
    const auto folderNames = minecraft.instanceFolderNames();
    const QSet<QString> folders(folderNames.cbegin(), folderNames.cend());
    QHash<QString, QStringList> children;
    children.insert(QString{}, minecraft.instanceChildren());
    for (const auto &node : minecraft.instanceNodes)
        if (!node.parent.isEmpty()) children[node.parent].append(node.child);
    struct Details {
        qint64 opened;
        bool bound;
        QString version;
        QVersionNumber number;
        QString loader;
    };
    QHash<QString, Details> details;
    QStringList loaders;
    for (const auto &instance : std::as_const(minecraft.instances)) {
        const auto &version = instance.requiredVersion.minecraftVersion;
        const auto loader = loaderName(instance.requiredVersion);
        if (!loader.isEmpty() && !loaders.contains(loader)) loaders.append(loader);
        details.insert(instance.name(), Details{instance.lastOpenedMs, instance.versionAsInstance,
                                               version, QVersionNumber::fromString(version), loader});
    }
    {
        const QSignalBlocker blocked(filter);
        const auto previous = filter->currentText();
        while (filter->count() > SpecificLoader) filter->removeItem(SpecificLoader);
        loaders.sort();
        for (const auto &loader : loaders) filter->addItem(loader, SpecificLoader);
        filter->setCurrentIndex(qMax(0, filter->findText(previous)));
    }
    const auto order = sortOrder->currentData().toInt();
    QCollator collator;
    collator.setCaseSensitivity(Qt::CaseInsensitive);
    collator.setNumericMode(true);
    const auto before = [&](const QString &a, const QString &b) {
        const auto left = details.constFind(a), right = details.constFind(b);
        if ((left == details.cend()) != (right == details.cend())) return left == details.cend();
        if (left != details.cend()) {
            if (order == Recent && left->opened != right->opened) return left->opened > right->opened;
            if (order == Type && left->bound != right->bound) return !left->bound;
            if (order == Loader && left->loader != right->loader) return left->loader < right->loader;
            if ((order == Newest || order == Oldest) && left->version != right->version) {
                if (left->version.isEmpty() || right->version.isEmpty()) return right->version.isEmpty();
                int cmp = QVersionNumber::compare(left->number, right->number);
                if (!cmp) cmp = collator.compare(left->version, right->version);
                if (cmp) return order == Newest ? cmp > 0 : cmp < 0;
            }
        }
        const int cmp = collator.compare(a, b);
        if (!cmp) return a < b;
        return order == NameDescending ? cmp > 0 : cmp < 0;
    };
    for (auto &siblings : children) std::sort(siblings.begin(), siblings.end(), before);
    // 迭代构树，深层分组不依赖 C++ 递归调用栈。
    QStringList pending{QString{}};
    for (qsizetype i = 0; i < pending.size(); ++i) {
        const auto parentName = pending.at(i);
        auto *parent = parentName.isEmpty() ? tree->invisibleRootItem() : items.value(parentName);
        for (const auto &name : children.value(parentName)) {
            const bool folder = folders.contains(name);
            auto *item = new QTreeWidgetItem(parent, {name});
            item->setData(0, nameRole, name);
            QStringList tip{name};
            if (const auto info = details.constFind(name); info != details.cend()) {
                if (!info->version.isEmpty()) tip << "Minecraft " + info->version;
                if (!info->loader.isEmpty()) tip << info->loader;
                tip << (info->opened ? tr("最近打开：%1").arg(locale().toString(
                    QDateTime::fromMSecsSinceEpoch(info->opened), QLocale::ShortFormat)) : tr("从未打开"));
            }
            item->setToolTip(0, Qt::convertFromPlainText(tip.join('\n')));
            item->setData(0, folderRole, folder);
            item->setFlags((item->flags() | Qt::ItemIsDragEnabled) & ~Qt::ItemIsDropEnabled);
            if (folder) item->setFlags(item->flags() | Qt::ItemIsDropEnabled);
            item->setIcon(0, folder ? folderIcon : instanceIcons.value(name));
            items.insert(name, item);
            if (folder) pending.append(name);
        }
    }
    for (const auto &name : expanded)
        if (auto *item = items.value(name)) item->setExpanded(true);
    tree->setCurrentItem(items.value(selected));
    if (auto *item = items.value(selected))
        for (auto *parent = item->parent(); parent; parent = parent->parent()) parent->setExpanded(true);
    validTree = true;
    filterTree();
    updateSelectedInstance();
    error->hide();
    updateActions();
}

void InstanceTreeWidget::filterTree() {
    const auto term = search->text().trimmed();
    if (!validTree) return;
    const int mode = filter->currentData().toInt();
    const auto matches = [&](const Instance &instance) {
        switch (mode) {
        case Independent: return !instance.versionAsInstance;
        case Bound: return instance.versionAsInstance;
        case Vanilla: return loaderName(instance.requiredVersion).isEmpty();
        case Modded: return !loaderName(instance.requiredVersion).isEmpty();
        case Opened: return instance.lastOpenedMs > 0;
        case Unopened: return instance.lastOpenedMs == 0;
        case SpecificLoader: return loaderName(instance.requiredVersion) == filter->currentText();
        default: return true;
        }
    };
    const bool active = mode != All || !term.isEmpty();
    for (auto *item : std::as_const(items)) item->setHidden(active);
    if (!active) return;
    auto reveal = [](QTreeWidgetItem *item) {
        item->setHidden(false);
        for (auto *parent = item->parent(); parent; parent = parent->parent()) {
            parent->setHidden(false);
            parent->setExpanded(true);
        }
    };
    if (mode == All)
        for (auto *item : std::as_const(items))
            if (item->data(0, folderRole).toBool() && item->text(0).contains(term, Qt::CaseInsensitive))
                reveal(item);
    for (const auto &instance : std::as_const(minecraft.instances)) {
        auto *item = items.value(instance.name());
        if (!item || !matches(instance)) continue;
        for (auto *node = item; node; node = node->parent()) {
            if (!node->text(0).contains(term, Qt::CaseInsensitive)) continue;
            reveal(item);
            break;
        }
    }
    if (tree->currentItem() && tree->currentItem()->isHidden()) tree->setCurrentItem(nullptr);
}

void InstanceTreeWidget::updateSelectedInstance() {
    const auto name = minecraft.selectedInstance;
    const auto pattern = tr("当前实例 · %1");
    const auto full = name.isEmpty() ? tr("双击或按回车选择实例") : pattern.arg(name);
    const auto metrics = selection->fontMetrics();
    const auto shortName = metrics.elidedText(name, Qt::ElideMiddle, 32 * metrics.averageCharWidth());
    selection->setText(name.isEmpty() ? full : pattern.arg(shortName));
    selection->setToolTip(name.isEmpty() ? QString{} : Qt::convertFromPlainText(full));
    selection->setAccessibleName(full);
    selection->setVisible(!minecraft.instances.isEmpty());
    for (auto it = items.cbegin(); it != items.cend(); ++it) {
        auto font = it.value()->font(0);
        font.setBold(!name.isEmpty() && it.key() == name);
        it.value()->setFont(0, font);
    }
}

void InstanceTreeWidget::updateActions() {
    const auto *item = tree->currentItem();
    const bool selected = validTree && item;
    const bool folder = selected && item->data(0, folderRole).toBool();
    create->setEnabled(validTree);
    rename->setEnabled(folder && !currentNode().isEmpty());
    removeEmpty->setEnabled(folder && !currentNode().isEmpty() && item->childCount() == 0);
    move->setEnabled(selected && !currentNode().isEmpty());
    if (renameInstance) {
        const bool instance = selected && !folder && !currentNode().isEmpty();
        renameInstance->setEnabled(instance);
        deleteInstance->setEnabled(instance);
        legacyInstances->setEnabled(validTree);
    }
}

bool InstanceTreeWidget::apply(
    const std::function<std::expected<void, QString>(DotMinecraft &)> &edit, const QString &selection) {
    auto candidate = minecraft;
    if (auto result = edit(candidate); !result) { showError(result.error()); return false; }
    if (auto saved = minecraft.setInstanceNodes(std::move(candidate.instanceNodes)); !saved) {
        showError(saved.error());
        return false;
    }
    refresh();
    if (auto *item = items.value(selection)) {
        tree->setCurrentItem(item);
        if (item->data(0, folderRole).toBool()) item->setExpanded(true);
        for (auto *parent = item->parent(); parent; parent = parent->parent()) parent->setExpanded(true);
    }
    emit treeChanged();
    return true;
}

bool InstanceTreeWidget::createFolder(const QString &name, const QString &parent) {
    return apply([&](DotMinecraft &candidate) { return candidate.createInstanceFolder(name, parent); }, name);
}
bool InstanceTreeWidget::renameFolder(const QString &name, const QString &newName) {
    return apply([&](DotMinecraft &candidate) { return candidate.renameInstanceFolder(name, newName); }, newName);
}
bool InstanceTreeWidget::removeEmptyFolder(const QString &name) {
    const auto *item = items.value(name);
    const auto parent = item && item->parent() ? item->parent()->data(0, nameRole).toString() : QString{};
    return apply([&](DotMinecraft &candidate) { return candidate.removeEmptyInstanceFolder(name); }, parent);
}
bool InstanceTreeWidget::moveNode(const QString &name, const QString &parent) {
    return apply([&](DotMinecraft &candidate) { return candidate.moveInstanceNode(name, parent); }, name);
}

void InstanceTreeWidget::promptCreate() {
    auto *selected = tree->currentItem();
    const auto parent = selected && selected->data(0, folderRole).toBool() ? currentNode()
        : selected && selected->parent() ? selected->parent()->data(0, nameRole).toString() : QString{};
    bool accepted = false;
    const auto name = QInputDialog::getText(this, tr("新建分组…"), tr("分组名称"), QLineEdit::Normal, {}, &accepted);
    if (accepted) createFolder(name, parent);
}
void InstanceTreeWidget::promptRename() {
    const auto name = currentNode();
    if (name.isEmpty()) return;
    bool accepted = false;
    const auto newName = QInputDialog::getText(this, tr("重命名分组…"), tr("新分组名称"), QLineEdit::Normal, name, &accepted);
    if (accepted) renameFolder(name, newName);
}
void InstanceTreeWidget::promptMove() {
    const auto name = currentNode();
    const auto *moving = items.value(name);
    if (name.isEmpty() || !moving) return;
    QStringList groups = minecraft.instanceFolderNames();
    QStringList targets, labels;
    if (moving->parent()) {
        targets.append(QString{});
        labels.append(tr("所有实例"));
    }
    // 展示完整层级，略过当前归属、分组自身和子分组。保存前仍由目录模型校验。
    for (const auto &group : std::as_const(groups)) {
        auto *item = items.value(group);
        if (!item || item == moving->parent()) continue;
        QStringList path;
        for (; item && item != moving; item = item->parent())
            path.prepend(item->text(0));
        if (item == moving) continue;
        path.prepend(tr("所有实例"));
        targets.append(group);
        labels.append(path.join(" / "));
    }
    if (targets.isEmpty()) {
        showError(tr("没有其他可移入的分组。请右键点击实例树空白处，选择「新建分组…」。"));
        return;
    }
    bool accepted = false;
    const auto chosen = QInputDialog::getItem(this, tr("移动「%1」").arg(name),
                                              tr("选择目标分组（不会移动游戏文件）"), labels, 0, false, &accepted);
    const auto index = labels.indexOf(chosen);
    if (accepted && index >= 0) moveNode(name, targets.at(index));
}
