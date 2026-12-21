#include "Gui/InstanceTreeWidget.hpp"
#include "GameInstance/dotMinecraft.hpp"
#include <QAction>
#include <QDrag>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QMimeData>
#include <QJsonDocument>
#include <QJsonObject>
#include <QUuid>
#include <QPointer>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QSet>
#include <QStyle>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <algorithm>

namespace {
constexpr int nameRole = Qt::UserRole;
constexpr int folderRole = Qt::UserRole + 1;
constexpr auto nodeMime = "application/x-zml-instance-node";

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
    }
    std::function<bool(const QString &, const QString &, bool)> handleMove;

protected:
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
        auto *mime = mimeData(selectedItems());
        if (!mime) return;
        QPointer<QDrag> drag = new QDrag(this);
        drag->setMimeData(mime);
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
            event->ignore();
            return;
        }
        if (auto *target = itemAt(event->position().toPoint())) {
            setCurrentItem(target);
            target->setExpanded(true);
        }
        event->setDropAction(Qt::MoveAction);
        event->accept();
    }
    void dropEvent(QDropEvent *event) override {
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

private:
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
    create = new QAction(tr("创建目录"), this);
    rename = new QAction(tr("目录重命名"), this);
    move = new QAction(tr("移动节点"), this);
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
    tree->setHeaderHidden(true);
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
    connect(move, &QAction::triggered, this, &InstanceTreeWidget::promptMove);
    connect(tree, &QTreeWidget::itemSelectionChanged, this, &InstanceTreeWidget::updateActions);
    connect(tree, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem *item, int) {
        if (!validTree || item->data(0, folderRole).toBool()) return;
        const auto name = item->data(0, nameRole).toString();
        if (const auto result = this->minecraft.selectInstance(name); !result) {
            showError(result.error());
            return;
        }
        error->hide();
        updateSelectedInstance();
        emit instanceSelected(name);
    });
    connect(tree, &QTreeWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
        tree->setCurrentItem(tree->itemAt(pos) ? tree->itemAt(pos) : items.value(QString{}));
        QMenu menu(this);
        menu.addActions({create, rename, move});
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
    auto *root = new QTreeWidgetItem(tree, {tr("根目录")});
    root->setData(0, nameRole, QString{});
    root->setData(0, folderRole, true);
    root->setIcon(0, style()->standardIcon(QStyle::SP_DirIcon));
    root->setFlags((root->flags() & ~Qt::ItemIsDragEnabled) | Qt::ItemIsDropEnabled);
    items.insert(QString{}, root);
    const auto folderNames = minecraft.instanceFolderNames();
    const QSet<QString> folders(folderNames.cbegin(), folderNames.cend());
    QHash<QString, QStringList> children;
    children.insert(QString{}, minecraft.instanceChildren());
    for (const auto &node : minecraft.instanceNodes)
        if (!node.parent.isEmpty()) children[node.parent].append(node.child);
    for (auto it = children.begin(); it != children.end(); ++it)
        std::sort(it.value().begin(), it.value().end());
    // 迭代构树，深层分组不依赖 C++ 递归调用栈。
    QStringList pending{QString{}};
    for (qsizetype i = 0; i < pending.size(); ++i) {
        const auto parentName = pending.at(i);
        for (const auto &name : children.value(parentName)) {
            const bool folder = folders.contains(name);
            auto *item = new QTreeWidgetItem(items.value(parentName), {name});
            item->setData(0, nameRole, name);
            item->setData(0, folderRole, folder);
            item->setFlags((item->flags() | Qt::ItemIsDragEnabled) & ~Qt::ItemIsDropEnabled);
            if (folder) item->setFlags(item->flags() | Qt::ItemIsDropEnabled);
            item->setIcon(0, style()->standardIcon(folder ? QStyle::SP_DirIcon : QStyle::SP_FileIcon));
            items.insert(name, item);
            if (folder) pending.append(name);
        }
    }
    root->setExpanded(true);
    for (const auto &name : expanded)
        if (auto *item = items.value(name)) item->setExpanded(true);
    tree->setCurrentItem(items.value(selected, root));
    if (auto *item = items.value(selected))
        for (auto *parent = item->parent(); parent; parent = parent->parent()) parent->setExpanded(true);
    validTree = true;
    updateSelectedInstance();
    error->hide();
    updateActions();
}

void InstanceTreeWidget::updateSelectedInstance() {
    const auto name = minecraft.selectedInstance;
    selection->setText(name.isEmpty() ? tr("当前版本：未选择（双击实例选择）") : tr("当前版本：%1").arg(name));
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
    move->setEnabled(selected && !currentNode().isEmpty());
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
bool InstanceTreeWidget::moveNode(const QString &name, const QString &parent) {
    return apply([&](DotMinecraft &candidate) { return candidate.moveInstanceNode(name, parent); }, name);
}

void InstanceTreeWidget::promptCreate() {
    auto *selected = tree->currentItem();
    const auto parent = selected && selected->data(0, folderRole).toBool() ? currentNode()
        : selected && selected->parent() ? selected->parent()->data(0, nameRole).toString() : QString{};
    bool accepted = false;
    const auto name = QInputDialog::getText(this, tr("创建目录"), tr("目录名称"), QLineEdit::Normal, {}, &accepted);
    if (accepted) createFolder(name, parent);
}
void InstanceTreeWidget::promptRename() {
    const auto name = currentNode();
    if (name.isEmpty()) return;
    bool accepted = false;
    const auto newName = QInputDialog::getText(this, tr("目录重命名"), tr("新目录名称"), QLineEdit::Normal, name, &accepted);
    if (accepted) renameFolder(name, newName);
}
void InstanceTreeWidget::promptMove() {
    const auto name = currentNode();
    if (name.isEmpty()) return;
    QStringList targets{QString{}};
    targets.append(minecraft.instanceFolderNames());
    QStringList labels{QStringLiteral("/")};
    for (qsizetype i = 1; i < targets.size(); ++i) labels.append('/' + targets.at(i));
    bool accepted = false;
    const auto chosen = QInputDialog::getItem(this, tr("移动节点"), tr("目标目录（/ 表示根目录）"), labels, 0, false, &accepted);
    const auto index = labels.indexOf(chosen);
    if (accepted && index >= 0) moveNode(name, targets.at(index));
}
