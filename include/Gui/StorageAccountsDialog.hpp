#pragma once

#include <QDialog>
#include <QUuid>

namespace zml::storage { class StorageManager; }
class QLabel;
class QListWidget;
class QPushButton;
class QTreeWidget;
class QTimer;

// 存储账号按操作单独保存，取消外层启动器设置不会撤销。
class StorageAccountsDialog final : public QDialog {
public:
    explicit StorageAccountsDialog(zml::storage::StorageManager &manager, QWidget *parent = nullptr);

private:
    QUuid selection() const;
    void reloadList(const QUuid &preferred);
    void showAccount();
    zml::storage::StorageManager &manager;
    QListWidget *list;
    QTreeWidget *features;
    QTimer *expiryTimer;
    QLabel *title;
    QLabel *summary;
    QLabel *note;
    QLabel *status;
    QPushButton *add;
    QPushButton *edit;
    QPushButton *remove;
    QPushButton *check;
};
