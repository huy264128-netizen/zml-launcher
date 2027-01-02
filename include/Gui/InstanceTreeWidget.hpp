#pragma once

#include <QHash>
#include <QWidget>
#include <functional>
#include <expected>

class DotMinecraft;
class QTreeWidget;
class QTreeWidgetItem;
class QAction;
class QLabel;
class QLineEdit;
class QComboBox;

// 独立的实例分组编辑器；minecraft 必须比组件存活更久，在所属 Qt 线程使用。
class InstanceTreeWidget final : public QWidget {
    Q_OBJECT
public:
    explicit InstanceTreeWidget(DotMinecraft &minecraft, QWidget *parent = nullptr);
    // 校验、原子保存、提交内存后刷新；失败只更新错误提示并发出 operationFailed。
    bool createFolder(const QString &name, const QString &parent = {});
    bool renameFolder(const QString &name, const QString &newName);
    bool removeEmptyFolder(const QString &name);
    bool moveNode(const QString &name, const QString &parent = {});
    QAction *createFolderAction() const { return create; }
    QAction *renameFolderAction() const { return rename; }
    QAction *removeEmptyFolderAction() const { return removeEmpty; }
    QAction *moveNodeAction() const { return move; }
    // 由能在 instancesChanged 后重载完整实例列表的宿主页启用。纯分组预览保持只编辑分组。
    using MoveGuard = std::function<std::expected<void, QString>(const QString &)>;
    void enableInstanceOperations(MoveGuard guard = {});

public slots:
    void refresh();

signals:
    void treeChanged();
    void operationFailed(const QString &message);
    void instanceSelected(const QString &name);
    void instancesChanged(const QString &root);
    void instanceAboutToMove(const QString &game);
    void instanceMoveAborted(const QString &game);

private:
    bool apply(const std::function<std::expected<void, QString>(DotMinecraft &)> &edit,
               const QString &selection);
    void showError(const QString &message);
    void updateActions();
    void updateSelectedInstance();
    void promptCreate();
    void promptRename();
    void promptMove();
    QString currentNode() const;
    DotMinecraft &minecraft;
    QTreeWidget *tree;
    QLineEdit *search;
    QComboBox *filter;
    QComboBox *sortOrder;
    void filterTree();
    QLabel *error;
    QLabel *selection;
    QAction *create;
    QAction *rename;
    QAction *removeEmpty;
    QAction *move;
    QAction *renameInstance = nullptr;
    QAction *deleteInstance = nullptr;
    QAction *legacyInstances = nullptr;
    QHash<QString, QTreeWidgetItem *> items;
    bool validTree = false;
};
