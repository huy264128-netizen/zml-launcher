#include "Gui/ServerDialog.hpp"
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
    layout->setContentsMargins(12, 10, 12, 10);
    hint = new QLabel(this);
    hint->setTextFormat(Qt::PlainText);
    hint->setWordWrap(true);
    layout->addWidget(hint);
    list = new QListWidget(this);
    list->setObjectName("serverList");
    layout->addWidget(list, 1);
    auto *form = new QFormLayout;
    name = new QLineEdit(this);
    name->setObjectName("serverName");
    name->setMaxLength(80);
    name->setPlaceholderText(tr("收藏时填写"));
    address = new QLineEdit(this);
    address->setObjectName("serverAddress");
    address->setPlaceholderText("play.example.com:25565");
    form->addRow(tr("名称"), name);
    auto *addressRow = new QHBoxLayout;
    addressRow->addWidget(address, 1);
    check = new QPushButton(tr("查询状态"), this);
    check->setObjectName("queryServerStatus");
    check->setAutoDefault(false);
    check->setToolTip(tr("仅连接当前地址查询 Java 版状态。服务器会看到你的网络地址。"));
    addressRow->addWidget(check);
    form->addRow(tr("地址"), addressRow);
    status = new QLabel(this);
    status->setObjectName("serverStatusResult");
    status->setTextFormat(Qt::PlainText);
    status->setWordWrap(true);
    status->setTextInteractionFlags(Qt::TextSelectableByMouse);
    status->setText(tr("点击查询后才会连接该地址，不发送账号信息。"));
    form->addRow(tr("状态"), status);
    connect(check, &QPushButton::clicked, this, &ServerDialog::queryStatus);
    connect(address, &QLineEdit::textChanged, this, [this] {
        stopQuery();
        status->setToolTip({});
        status->setText(tr("点击查询后才会连接该地址，不发送账号信息。"));
    });
    layout->addLayout(form);
    message = new QLabel(this);
    message->setObjectName("serverStatus");
    message->setTextFormat(Qt::PlainText);
    message->setWordWrap(true);
    layout->addWidget(message);
    auto *actions = new QHBoxLayout;
    layout->addLayout(actions);
    auto button = [&](const QString &label, const QString &id) {
        auto *b = new QPushButton(label, this);
        b->setObjectName(id);
        b->setAutoDefault(false);
        actions->addWidget(b);
        return b;
    };
    add = button(tr("新建"), "newServer");
    save = button(tr("收藏"), "saveServer");
    remove = button(tr("删除"), "removeServer");
    actions->addStretch();
    auto *copy = button(tr("复制地址"), "copyServer");
    join = button(tr("启动并加入"), "joinServer");
    join->setEnabled(false);
    connect(list, &QListWidget::currentRowChanged, this, &ServerDialog::select);
    connect(add, &QPushButton::clicked, this, [this] {
        list->setCurrentRow(-1);
        select(-1);
        name->setFocus();
    });
    connect(save, &QPushButton::clicked, this, [this] { commit(false); });
    connect(remove, &QPushButton::clicked, this, [this] {
        if (QMessageBox::question(this, tr("移除服务器"), tr("从启动器收藏中删除选中的服务器？"),
                                  QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes)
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
    setLaunchTarget({}, tr("请先在首页选择实例。"));
    reloadBookmarks();
}

void ServerDialog::setLaunchTarget(const QString &target, const QString &blockedReason) {
    hint->setText(blockedReason.isEmpty() ? tr("将使用实例「%1」加入。普通启动不会自动连接。").arg(target)
                                          : blockedReason);
    join->setEnabled(blockedReason.isEmpty());
}

void ServerDialog::reloadBookmarks() {
    if (auto result = bookmarks.load(); !result) {
        message->setText(tr("无法读取 servers.json，已暂停保存以保护原文件。%1").arg(result.error()));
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
        status->setText(tr("可连接 · %1 · %2 · 响应 %3 ms\nMOTD  %4")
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
    save->setText(row >= 0 ? tr("保存") : tr("收藏"));
    message->setText(tr("收藏仅保存在启动器中，不会改动游戏内的服务器列表。"));
}

void ServerDialog::refresh(int row) {
    const QSignalBlocker blocker(list);
    list->clear();
    for (const auto &item : bookmarks.entries())
        list->addItem(item.name + "    " + item.address);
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
    message->setText(deleting ? tr("已移除收藏。") : tr("已保存服务器。"));
}
