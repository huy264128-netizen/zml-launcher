#include "Gui/ServerDialog.hpp"
#include "LauncherSpacing_p.hpp"
#include "AppContext/ServerStatus.hpp"
#include <QApplication>
#include <QClipboard>
#include <QFormLayout>
#include <QHideEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QVBoxLayout>

ServerDialog::ServerDialog(const QDir &config, QWidget *parent)
    : QWidget(parent), bookmarks(config) {
    setObjectName("serverPage");
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(LauncherSpacing::card);
    hint = new QLabel(this);
    hint->setTextFormat(Qt::PlainText);
    hint->setWordWrap(true);
    layout->addWidget(hint);
    list = new QListWidget(this);
    list->setObjectName("serverList");
    list->setAccessibleName(tr("收藏的服务器"));
    layout->addWidget(list, 1);
    emptyBookmarks = new QLabel(tr("还没有收藏的服务器。\n输入名称和地址后点击「添加到收藏」。临时加入只需填写地址。"), this);
    emptyBookmarks->setObjectName("emptyServerBookmarks");
    emptyBookmarks->setTextFormat(Qt::PlainText);
    emptyBookmarks->setAlignment(Qt::AlignCenter);
    emptyBookmarks->setWordWrap(true);
    layout->addWidget(emptyBookmarks, 1);
    auto *favorites = new QHBoxLayout;
    layout->addLayout(favorites);
    auto button = [this](const QString &label, const QString &id) {
        auto *b = new QPushButton(label, this);
        b->setObjectName(id);
        b->setAutoDefault(false);
        return b;
    };
    add = button(tr("清空输入"), "newServer");
    add->setToolTip(tr("取消选中并清空名称和地址，以便填写新服务器。已保存的收藏会保留。"));
    remove = button(tr("移除收藏"), "removeServer");
    favorites->addWidget(add);
    favorites->addWidget(remove);
    favorites->addStretch();
    auto *form = new QFormLayout;
    name = new QLineEdit(this);
    name->setObjectName("serverName");
    name->setMaxLength(80);
    name->setPlaceholderText(tr("收藏时必填"));
    address = new QLineEdit(this);
    address->setObjectName("serverAddress");
    address->setPlaceholderText("play.example.com:25565");
    form->addRow(tr("名称"), name);
    auto *addressRow = new QHBoxLayout;
    addressRow->addWidget(address, 1);
    check = new QPushButton(tr("查询状态"), this);
    check->setObjectName("queryServerStatus");
    check->setAutoDefault(false);
    check->setToolTip(tr("查询时服务器会看到你的网络地址，不会收到账号信息。"));
    addressRow->addWidget(check);
    form->addRow(tr("地址"), addressRow);
    status = new QLabel(this);
    status->setObjectName("serverStatusResult");
    status->setTextFormat(Qt::PlainText);
    status->setWordWrap(true);
    status->setTextInteractionFlags(Qt::TextSelectableByMouse);
    status->setText(tr("尚未查询"));
    form->addRow(tr("状态"), status);
    connect(check, &QPushButton::clicked, this, &ServerDialog::queryStatus);
    connect(address, &QLineEdit::textChanged, this, [this] {
        stopQuery();
        status->setToolTip({});
        status->setText(tr("尚未查询"));
    });
    layout->addLayout(form);
    message = new QLabel(this);
    message->setObjectName("serverStatus");
    message->setTextFormat(Qt::PlainText);
    message->setWordWrap(true);
    layout->addWidget(message);
    auto *actions = new QHBoxLayout;
    layout->addLayout(actions);
    save = button(tr("添加到收藏"), "saveServer");
    actions->addWidget(save);
    actions->addStretch();
    auto *copy = button(tr("复制地址"), "copyServer");
    join = button(tr("启动并加入"), "joinServer");
    actions->addWidget(copy);
    actions->addWidget(join);
    join->setEnabled(false);
    connect(list, &QListWidget::currentRowChanged, this, &ServerDialog::select);
    connect(add, &QPushButton::clicked, this, [this] {
        list->setCurrentRow(-1);
        select(-1);
        name->setFocus();
    });
    connect(save, &QPushButton::clicked, this, [this] { commit(false); });
    connect(remove, &QPushButton::clicked, this, [this] {
        QMessageBox question(QMessageBox::Question, tr("移除服务器收藏"),
            tr("从启动器的收藏列表中移除此服务器？游戏内的服务器列表不会改变。"),
            QMessageBox::Yes | QMessageBox::No, this);
        question.button(QMessageBox::Yes)->setText(tr("移除收藏"));
        question.button(QMessageBox::No)->setText(tr("取消"));
        question.setDefaultButton(QMessageBox::No);
        if (question.exec() == QMessageBox::Yes)
            commit(true);
    });
    connect(copy, &QPushButton::clicked, this, [this] {
        const auto value = ServerBookmark::normalizeAddress(address->text());
        if (!value) { message->setText(value.error()); return; }
        QApplication::clipboard()->setText(*value);
        message->setText(tr("地址已复制。"));
    });
    connect(join, &QPushButton::clicked, this, [this] {
        const auto value = ServerBookmark::normalizeAddress(address->text());
        if (!value) { message->setText(value.error()); return; }
        selected = *value;
        emit joinRequested(*value);
    });
    setLaunchTarget({}, tr("请先双击左侧要用来加入服务器的实例。"));
    reloadBookmarks();
}

void ServerDialog::setLaunchTarget(const QString &target, const QString &blockedReason) {
    hint->setText(blockedReason.isEmpty() ? tr("点击「启动并加入」会用「%1」进入此服务器，仅对本次启动生效。").arg(target)
                                          : blockedReason);
    join->setEnabled(blockedReason.isEmpty());
}

void ServerDialog::reloadBookmarks() {
    if (auto result = bookmarks.load(); !result) {
        emptyBookmarks->hide();
        message->setText(tr("无法读取服务器收藏文件 servers.json。为保留原文件，暂时无法编辑收藏。%1").arg(result.error()));
        add->setEnabled(false);
        remove->setEnabled(false);
        save->setEnabled(false);
    } else {
        add->setEnabled(true);
        save->setEnabled(true);
        refresh(qMax(0, list->currentRow()));
    }
}

void ServerDialog::hideEvent(QHideEvent *event) {
    stopQuery();
    QWidget::hideEvent(event);
}

void ServerDialog::stopQuery() {
    if (!query) return;
    query->disconnect(this);
    query->cancel();
    query->deleteLater();
    query = nullptr;
    check->setText(tr("查询状态"));
}

void ServerDialog::queryStatus() {
    if (query) {
        stopQuery();
        status->setText(tr("已取消查询。"));
        return;
    }
    query = new ServerStatusQuery(this);
    status->setToolTip({});
    check->setText(tr("取消查询"));
    status->setText(tr("正在查询…"));
    connect(query, &ServerStatusQuery::failed, this, [this](const QString &error) {
        stopQuery();
        status->setText(error);
    });
    connect(query, &ServerStatusQuery::succeeded, this, [this](const ServerStatus &result) {
        stopQuery();
        const auto players = result.online < 0 ? tr("人数未公开")
            : result.maximum < 0 ? tr("%1 人在线").arg(result.online)
            : tr("在线 %1 / %2").arg(result.online).arg(result.maximum);
        const auto version = result.version.isEmpty() ? tr("版本未知") : result.version;
        const auto motd = result.motd.isEmpty() ? tr("未提供") : result.motd;
        status->setToolTip("<qt>" + motd.toHtmlEscaped() + "</qt>");
        status->setText(tr("服务器已响应 · %1 · %2 · %3 ms\n服务器简介  %4")
            .arg(players, version, QString::number(result.responseMs), status->fontMetrics().elidedText(
                motd, Qt::ElideRight, qMax(520, status->width() * 2 - 65))));
    });
    query->start(address->text());
}

void ServerDialog::select(int row) {
    const auto item = bookmarks.entries().value(row);
    name->setText(item.name);
    address->setText(item.address);
    remove->setEnabled(row >= 0);
    save->setText(row >= 0 ? tr("保存更改") : tr("添加到收藏"));
    message->clear();
    save->setToolTip(tr("收藏仅保存在启动器中，不会改动游戏内的服务器列表。"));
}

void ServerDialog::refresh(int row) {
    const QSignalBlocker blocker(list);
    list->clear();
    for (const auto &item : bookmarks.entries())
        list->addItem(item.name + "    " + item.address);
    list->setVisible(list->count() > 0);
    emptyBookmarks->setVisible(list->count() == 0);
    list->setCurrentRow(qMin(row, list->count() - 1));
    select(list->currentRow());
}

void ServerDialog::commit(bool deleting) {
    auto candidate = bookmarks.entries();
    int row = list->currentRow();
    if (deleting) {
        if (row < 0) return;
        candidate.removeAt(row);
    } else {
        if (row < 0) {
            row = candidate.size();
            candidate.append(ServerBookmark{});
        }
        candidate[row] = {name->text(), address->text()};
    }
    if (auto result = bookmarks.save(std::move(candidate)); !result) {
        message->setText(result.error());
        return;
    }
    refresh(row);
    message->setText(deleting ? tr("已移除收藏。") : tr("已保存服务器收藏。"));
}
