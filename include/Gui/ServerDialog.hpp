#pragma once

#include "AppContext/ServerBookmarks.hpp"
#include "AppContext/ServerStatus.hpp"
#include <QWidget>
#include <optional>

class QHideEvent;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;

class ServerDialog final : public QWidget {
    Q_OBJECT
public:
    explicit ServerDialog(const QDir &config, QWidget *parent = nullptr);
    void setLaunchTarget(const QString &target, const QString &blockedReason);
    void reloadBookmarks();
    QString selectedAddress() const { return selected; }

signals:
    void joinRequested(const QString &address);

protected:
    void hideEvent(QHideEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void refresh(int row);
    void select(int row);
    void commit(bool remove);
    void queryStatus();
    void stopQuery();
    void updateLaunchHint();
    void clearResponse();
    void updateResponse();
    ServerBookmarks bookmarks;
    QLabel *hint;
    QString targetName;
    QString launchMessage;
    QLabel *emptyBookmarks;
    QListWidget *list;
    QLineEdit *name;
    QLineEdit *address;
    QLabel *message;
    QLabel *status;
    std::optional<ServerStatus> response;
    QPushButton *check;
    ServerStatusQuery *query = nullptr;
    QPushButton *add;
    QPushButton *remove;
    QPushButton *save;
    QPushButton *join;
    QString selected;
};
