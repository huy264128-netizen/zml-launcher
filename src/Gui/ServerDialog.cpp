#include "Gui/ServerDialog.hpp"
#include "LauncherSpacing_p.hpp"
#include <QApplication>
#include <QClipboard>
#include <QFormLayout>
#include <QHideEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QTextDocument>
#include <QVBoxLayout>

ServerDialog::ServerDialog(const QDir &config, QWidget *parent)
    : QWidget(parent), bookmarks(config) {
    setObjectName("serverPage");
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(LauncherSpacing::card);
    hint = new QLabel(this);
    hint->setTextFormat(Qt::PlainText);
    hint->setWordWrap(true);
    hint->installEventFilter(this);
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
    status->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    status->installEventFilter(this);
    status->setText(tr("尚未查询"));
    form->addRow(tr("状态"), status);
    connect(check, &QPushButton::clicked, this, &ServerDialog::queryStatus);
    connect(address, &QLineEdit::textChanged, this, [this] {
        stopQuery();
        clearResponse();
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
    targetName = target;
    launchMessage = blockedReason.isEmpty() ? tr("点击「启动并加入」会用「%1」进入此服务器，仅对本次启动生效。").arg(target)
                                            : blockedReason;
    updateLaunchHint();
    join->setEnabled(blockedReason.isEmpty());
}

void ServerDialog::updateLaunchHint() {
    auto text = launchMessage;
    if (!targetName.isEmpty()) {
        const auto metrics = hint->fontMetrics();
        // 为实例名两侧的引号留出空间，保留操作说明和实例名称的首尾。
        const auto width = qMax(0, hint->contentsRect().width() - 2 * metrics.height());
        text.replace(targetName, metrics.elidedText(targetName, Qt::ElideMiddle, width));
    }
    hint->setText(text);
    hint->setAccessibleName(launchMessage);
    hint->setToolTip(text == launchMessage ? QString{} : Qt::convertFromPlainText(launchMessage));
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
    if (query) {
        stopQuery();
        // 返回同一条收藏时地址不变，不会触发 textChanged 清掉查询中的提示。
        status->setText(tr("已取消查询。"));
    }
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
    clearResponse();
    check->setText(tr("取消查询"));
    status->setText(tr("正在查询…"));
    connect(query, &ServerStatusQuery::failed, this, [this](const QString &error) {
        stopQuery();
        status->setText(error);
    });
    connect(query, &ServerStatusQuery::succeeded, this, [this](const ServerStatus &result) {
        stopQuery();
        response = result;
        updateResponse();
    });
    query->start(address->text());
}

void ServerDialog::clearResponse() {
    response.reset();
    status->setToolTip({});
    status->setAccessibleDescription({});
}

bool ServerDialog::eventFilter(QObject *watched, QEvent *event) {
    if (event->type() == QEvent::Resize || event->type() == QEvent::FontChange) {
        if (watched == hint) updateLaunchHint();
        else if (watched == status) updateResponse();
    }
    return QWidget::eventFilter(watched, event);
}

void ServerDialog::updateResponse() {
    if (!response) return;
    const auto &result = *response;
    const auto players = result.online < 0 ? tr("人数未公开")
        : result.maximum < 0 ? tr("%1 人在线").arg(locale().toString(result.online))
        : tr("在线 %1 / %2").arg(locale().toString(result.online), locale().toString(result.maximum));
    const auto version = result.version.isEmpty() ? tr("版本未知") : result.version;
    const auto motd = result.motd.isEmpty() ? tr("未提供") : result.motd;
    const auto latency = locale().toString(result.responseMs);
    const auto format = tr("服务器已响应 · %1 · %2 · %3 ms\n服务器简介  %4");
    // 普通简介保留约两行。遇到不能断行的长串时按单行宽度省略，缩放后从原文重算。
    const auto fit = [this](const QString &text) {
        const auto metrics = status->fontMetrics();
        const int width = status->contentsRect().width();
        const auto bounds = metrics.boundingRect(QRect(0, 0, width, 0), Qt::TextWordWrap, text);
        return metrics.elidedText(text, Qt::ElideRight, bounds.width() > width ? width : width * 2);
    };
    const auto full = format.arg(players, version, latency, motd);
    status->setText(format.arg(players, fit(version), latency, fit(motd)));
    status->setToolTip(Qt::convertFromPlainText(full));
    status->setAccessibleDescription(full);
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
    for (const auto &item : bookmarks.entries()) {
        auto *rowItem = new QListWidgetItem(item.name + "    " + item.address, list);
        rowItem->setToolTip(Qt::convertFromPlainText(rowItem->text()));
    }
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
