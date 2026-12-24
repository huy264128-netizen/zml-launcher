#pragma once

#include "AppContext/ServerBookmarks.hpp"
#include <QDialog>

class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class ServerStatusQuery;

class ServerDialog final : public QDialog {
public:
    ServerDialog(const QDir &config, const QString &target, const QString &blockedReason, QWidget *parent);
    QString selectedAddress() const { return selected; }

private:
    void refresh(int row);
    void select(int row);
    void commit(bool remove);
    void queryStatus();
    void stopQuery();
    ServerBookmarks bookmarks;
    QListWidget *list;
    QLineEdit *name;
    QLineEdit *address;
    QLabel *message;
    QLabel *status;
    QPushButton *check;
    ServerStatusQuery *query = nullptr;
    QPushButton *remove;
    QPushButton *save;
    QString selected;
};
