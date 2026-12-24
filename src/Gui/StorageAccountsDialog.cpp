#include "Gui/StorageAccountsDialog.hpp"
#include "CloudStorage/StorageManager.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <limits>
#include <QFileDialog>
#include <QFormLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>

using namespace zml::storage;
namespace {
using State = StorageManager::State;
const QList<QPair<QString, QString>> providers{
    {Provider::WebDav, "WebDAV"}, {Provider::GoogleDrive, "Google Drive"},
    {Provider::OneDrive, "OneDrive"}, {Provider::Dropbox, "Dropbox"},
    {Provider::S3, "S3 兼容存储"}, {Provider::Local, "本地文件夹"}};

QString providerName(const QString &id) {
    for (const auto &[key, name] : providers)
        if (key == id) return name;
    return id;
}

QLabel *textLabel(QWidget *parent) {
    auto *label = new QLabel(parent);
    label->setWordWrap(true);
    label->setTextFormat(Qt::PlainText);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    return label;
}

class AccountEditor final : public QDialog {
public:
    AccountEditor(StorageManager &manager, const StorageAccount &account, QWidget *parent)
        : QDialog(parent), manager(manager), id(account.uuid) {
        setAttribute(Qt::WA_DeleteOnClose);
        setObjectName("storageAccountEditor");
        setWindowTitle(id.isNull() ? tr("添加存储账号") : tr("编辑存储账号"));
        resize(490, 330);
        auto *layout = new QVBoxLayout(this);
        form = new QFormLayout;
        form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        layout->addLayout(form);
        provider = new QComboBox(this);
        provider->setObjectName("storageProvider");
        for (const auto &[key, label] : providers) provider->addItem(label, key);
        if (!id.isNull()) provider->setCurrentIndex(provider->findData(account.provider));
        provider->setEnabled(id.isNull());
        form->addRow(tr("服务"), provider);
        auto field = [&](const QString &label, const char *objectName, const QString &value, bool secret = false) {
            auto *line = new QLineEdit(value, this);
            line->setObjectName(objectName);
            if (secret) {
                line->setEchoMode(QLineEdit::Password);
                if (!id.isNull()) line->setPlaceholderText(tr("留空沿用原凭据"));
            }
            form->addRow(label, line);
            return line;
        };
        name = field(tr("名称"), "storageName", account.name);
        folder = new QHBoxLayout;
        path = new QLineEdit(QDir::toNativeSeparators(account.rootDirectory), this);
        path->setObjectName("storagePath");
        auto *browse = new QPushButton(tr("浏览…"), this);
        folder->addWidget(path);
        folder->addWidget(browse);
        form->addRow(tr("本地目录"), folder);
        connect(browse, &QPushButton::clicked, this, [this] {
            const auto dir = QFileDialog::getExistingDirectory(this, tr("选择存储目录"), path->text());
            if (!dir.isEmpty()) path->setText(QDir::toNativeSeparators(dir));
        });
        endpoint = field(tr("服务地址"), "storageEndpoint", account.endpoint);
        username = field(tr("用户名"), "storageUsername", account.username);
        password = field(tr("密码"), "storagePassword", {}, true);
        region = field(tr("区域"), "storageRegion", account.region);
        accessKey = field("Access Key ID", "storageAccessKeyId", {}, true);
        secretKey = field("Secret Access Key", "storageSecretKey", {}, true);
        client = field("Client ID", "storageClientId", account.clientId);
        clientSecret = field("Client Secret", "storageClientSecret", {}, true);
        preferred = new QCheckBox(tr("设为默认存储账号"), this);
        preferred->setChecked(account.isDefault || manager.accounts().isEmpty());
        preferred->setEnabled(!manager.accounts().isEmpty());
        form->addRow(QString{}, preferred);
        hint = textLabel(this);
        layout->addWidget(hint);
        layout->addStretch();
        message = textLabel(this);
        message->setObjectName("storageEditorMessage");
        layout->addWidget(message);
        auto *buttons = new QDialogButtonBox(this);
        login = buttons->addButton(tr("授权并保存"), QDialogButtonBox::ActionRole);
        login->setObjectName("authorizeStorage");
        save = buttons->addButton(tr("保存"), QDialogButtonBox::AcceptRole);
        save->setObjectName("saveStorage");
        auto *cancel = buttons->addButton(tr("取消"), QDialogButtonBox::RejectRole);
        layout->addWidget(buttons);
        connect(login, &QPushButton::clicked, this, [this] { submit(true); });
        connect(save, &QPushButton::clicked, this, [this] { submit(false); });
        connect(cancel, &QPushButton::clicked, this, &AccountEditor::reject);
        connect(provider, &QComboBox::currentIndexChanged, this, [this] {
            for (auto *line : {password, accessKey, secretKey, clientSecret, client, endpoint})
                line->clear();
            refresh();
        });
        connect(&manager, &StorageManager::stateChanged, this, [this, cancel] {
            const bool busy = this->manager.busy();
            for (int i = 0; i < form->count(); ++i)
                if (auto *widget = form->itemAt(i)->widget()) widget->setEnabled(!busy);
            provider->setEnabled(!busy && id.isNull());
            preferred->setEnabled(!busy && !this->manager.accounts().isEmpty());
            save->setEnabled(!busy);
            login->setEnabled(!busy);
            cancel->setEnabled(!busy || this->manager.state() == State::Authorizing);
            if (busy) message->setText(this->manager.state() == State::Authorizing
                ? tr("请在浏览器中完成存储账号授权…") : tr("正在保存存储账号…"));
        });
        connect(&manager, &StorageManager::finished, this, [this](QUuid, const QString &error) {
            if (error.isEmpty()) accept();
            else message->setText(error);
        });
        refresh();
    }

    void reject() override {
        if (manager.state() == State::Authorizing) manager.cancel();
        if (!manager.busy()) QDialog::reject();
    }

private:
    void refresh() {
        const auto service = provider->currentData().toString();
        const bool dav = service == Provider::WebDav;
        const bool s3 = service == Provider::S3;
        const bool local = service == Provider::Local;
        const bool google = service == Provider::GoogleDrive;
        const bool oauth = !dav && !s3 && !local;
        name->setPlaceholderText(tr("用于区分同一服务的不同账号"));
        form->setRowVisible(folder, local);
        form->setRowVisible(endpoint, dav || s3);
        form->setRowVisible(username, dav);
        form->setRowVisible(password, dav);
        form->setRowVisible(region, s3);
        form->setRowVisible(accessKey, s3);
        form->setRowVisible(secretKey, s3);
        form->setRowVisible(client, oauth);
        form->setRowVisible(clientSecret, google);
        login->setVisible(oauth);
        save->setVisible(!oauth || !id.isNull());
        endpoint->setPlaceholderText(s3 ? "https://bucket.s3.us-east-1.amazonaws.com/" : "https://example.org/dav/ZML/");
        message->clear();
        if (local) hint->setText(tr("可选择本地目录或已挂载的网盘目录。检测时不会创建文件。"));
        else if (dav) hint->setText(tr("填写最终的 HTTPS 目录地址。更改地址或用户名后需要重新输入密码。"));
        else if (s3) hint->setText(tr("地址必须包含桶名，可使用虚拟主机或路径形式。更改地址或区域后请重新输入密钥。"));
        else if (google) hint->setText(tr("使用已启用 Drive API 的桌面应用。授权仅请求访问此应用创建或由用户选定的文件。"));
        else if (service == Provider::Dropbox) hint->setText(tr("使用 App Folder 应用的 App key，登记回调地址 http://localhost:53683/。"));
        else hint->setText(tr("使用已登记 http://localhost/ 的桌面应用。首次检测时 OneDrive 可能创建应用文件夹。"));
    }

    void submit(bool authorize) {
        StorageAccount account;
        account.uuid = id;
        account.provider = provider->currentData().toString();
        account.name = name->text().trimmed();
        account.isDefault = preferred->isChecked();
        if (account.provider == Provider::Local) {
            account.rootDirectory = QDir::fromNativeSeparators(path->text().trimmed());
        } else if (account.usesOAuth()) {
            account.clientId = client->text().trimmed();
            if (account.provider == Provider::GoogleDrive) account.clientSecret = clientSecret->text();
        } else {
            account.endpoint = endpoint->text().trimmed();
            if (account.provider == Provider::WebDav) {
                account.username = username->text().trimmed();
                account.password = password->text();
            } else {
                account.region = region->text().trimmed();
                account.accessKeyId = accessKey->text().trimmed();
                account.secretAccessKey = secretKey->text();
            }
        }
        if (!manager.save(std::move(account), authorize)) message->setText(tr("账号列表不可写，请重新加载。"));
    }

    StorageManager &manager;
    QUuid id;
    QFormLayout *form;
    QHBoxLayout *folder;
    QComboBox *provider;
    QCheckBox *preferred;
    QLineEdit *name, *path, *endpoint, *username, *password, *region, *accessKey, *secretKey, *client, *clientSecret;
    QPushButton *login, *save;
    QLabel *hint, *message;
};
} // namespace

StorageAccountsDialog::StorageAccountsDialog(StorageManager &manager, QWidget *parent)
    : QDialog(parent), manager(manager) {
    setWindowTitle(tr("云存储账号"));
    setObjectName("storageAccountsDialog");
    resize(740, manager.accounts().isEmpty() ? 330 : 550);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(18, 16, 18, 16);
    auto *intro = textLabel(this);
    intro->setText(tr("存储账号与游戏账号分开管理，修改会独立保存。检测只查询服务能力，不同步游戏文件。"));
    layout->addWidget(intro);
    auto *columns = new QHBoxLayout;
    columns->setSpacing(16);
    layout->addLayout(columns, 1);
    auto *left = new QVBoxLayout;
    columns->addLayout(left, 2);
    list = new QListWidget(this);
    list->setObjectName("storageAccountList");
    list->setTextElideMode(Qt::ElideRight);
    left->addWidget(list, 1);
    auto *actions = new QHBoxLayout;
    left->addLayout(actions);
    add = new QPushButton(tr("添加…"), this);
    add->setObjectName("addStorage");
    edit = new QPushButton(tr("编辑…"), this);
    edit->setObjectName("editStorage");
    remove = new QPushButton(tr("移除"), this);
    remove->setObjectName("removeStorage");
    for (auto *button : {add, edit, remove}) actions->addWidget(button);

    auto *right = new QVBoxLayout;
    right->setAlignment(Qt::AlignTop);
    columns->addLayout(right, 3);
    title = textLabel(this);
    auto font = title->font();
    font.setBold(true);
    title->setFont(font);
    right->addWidget(title);
    summary = textLabel(this);
    summary->setObjectName("storageSummary");
    right->addWidget(summary);
    features = new QTreeWidget(this);
    features->setRootIsDecorated(false);
    features->setObjectName("storageFeatures");
    features->setHeaderLabels({tr("能力"), tr("检测结果")});
    features->header()->setSectionResizeMode(QHeaderView::Stretch);
    features->setAlternatingRowColors(true);
    features->setSelectionMode(QAbstractItemView::NoSelection);
    right->addWidget(features, 1);
    note = textLabel(this);
    note->setText(tr("“服务声明”表示接口或权限允许尝试，实际操作仍可能受目录和文件权限限制。"));
    right->addWidget(note);

    auto *bottom = new QHBoxLayout;
    layout->addLayout(bottom);
    status = textLabel(this);
    status->setObjectName("storageStatus");
    bottom->addWidget(status, 1);
    check = new QPushButton(this);
    check->setObjectName("checkStorage");
    bottom->addWidget(check);
    auto *close = new QPushButton(tr("关闭"), this);
    bottom->addWidget(close);
    connect(close, &QPushButton::clicked, this, &QDialog::reject);
    connect(add, &QPushButton::clicked, this, [this] {
        (new AccountEditor(this->manager, {}, this))->open();
    });
    connect(edit, &QPushButton::clicked, this, [this] {
        for (const auto &account : this->manager.accounts())
            if (account.uuid == selection()) (new AccountEditor(this->manager, account, this))->open();
    });
    connect(remove, &QPushButton::clicked, this, [this] {
        const auto id = selection();
        if (QMessageBox::question(this, tr("移除存储账号"),
                tr("移除此账号和本机保存的凭据？云端文件将保留。"),
                QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes)
            this->manager.remove(id);
    });
    connect(check, &QPushButton::clicked, this, [this] {
        if (this->manager.state() == State::LoadError) this->manager.reload();
        else if (this->manager.state() == State::Checking || this->manager.state() == State::Authorizing)
            this->manager.cancel();
        else this->manager.check(selection());
    });
    connect(list, &QListWidget::currentRowChanged, this, [this] { showAccount(); });
    expiryTimer = new QTimer(this);
    expiryTimer->setSingleShot(true);
    expiryTimer->setTimerType(Qt::PreciseTimer);
    connect(expiryTimer, &QTimer::timeout, this, &StorageAccountsDialog::showAccount);
    connect(&manager, &StorageManager::capabilitiesChanged, this, [this](const QUuid &id) {
        if (id == selection()) showAccount();
    });
    connect(&manager, &StorageManager::stateChanged, this, [this] { showAccount(); });
    connect(&manager, &StorageManager::finished, this, [this](const QUuid &id, const QString &error) {
        reloadList(id.isNull() ? selection() : id);
        if (!error.isEmpty()) status->setText(error);
    });
    reloadList(manager.defaultAccountId());
}

QUuid StorageAccountsDialog::selection() const {
    return list->currentItem() ? list->currentItem()->data(Qt::UserRole).toUuid() : QUuid{};
}

void StorageAccountsDialog::reloadList(const QUuid &preferred) {
    const QSignalBlocker guard(list);
    list->clear();
    int row = 0;
    for (const auto &account : manager.accounts()) {
        auto *item = new QListWidgetItem(account.name + "\n" + providerName(account.provider) +
                                         (account.isDefault ? tr(" · 默认") : QString{}), list);
        item->setData(Qt::UserRole, account.uuid);
        if (account.uuid == preferred) row = list->count() - 1;
    }
    list->setCurrentRow(row);
    showAccount();
}

void StorageAccountsDialog::showAccount() {
    expiryTimer->stop();
    const auto id = selection();
    const auto state = manager.state();
    const bool canCheck = !id.isNull() && state == State::Ready;
    const bool checking = state == State::Checking || state == State::Authorizing;
    add->setEnabled(state == State::Ready);
    edit->setEnabled(canCheck);
    remove->setEnabled(canCheck);
    list->setEnabled(!manager.busy());
    check->setEnabled(canCheck || checking || state == State::LoadError);
    check->setText(checking ? tr("取消检测") : state == State::LoadError ? tr("重新加载") : tr("检测服务能力"));
    status->clear();
    if (checking) status->setText(tr("正在连接存储服务…"));
    else if (state == State::Loading) status->setText(tr("正在读取存储账号…"));
    else if (state == State::Saving) status->setText(tr("正在保存存储账号…"));
    else if (state == State::LoadError) status->setText(manager.loadError());
    title->setText(tr("尚未添加存储账号"));
    title->setToolTip({});
    summary->setText(tr("点击“添加”连接网盘、WebDAV、S3 或本地目录。"));
    features->clear();
    features->setVisible(false);
    note->hide();
    for (const auto &account : manager.accounts()) {
        if (id != account.uuid) continue;
        title->setText(providerName(account.provider));
        const auto target = account.provider == Provider::Local
            ? QDir::toNativeSeparators(account.rootDirectory) : account.endpoint;
        title->setToolTip(target);
        const auto destination = target.isEmpty() ? QString{} :
            QFontMetrics(summary->font()).elidedText(target, Qt::ElideMiddle, 380) + "\n";
        summary->setText(destination + (account.provider == Provider::OneDrive
            ? tr("首次检测时 OneDrive 可能会创建应用文件夹。")
            : tr("点击“检测服务能力”查看此账号可用的操作。")));
        const auto report = manager.capabilities(id);
        if (!report) return;
        expiryTimer->start(int(report->expiry.remainingTime()) + 1);
        using enum Capability;
        const auto plan = report->negotiate({{List, Download, Upload, Remove, MakeDirectory}, {ConditionalWrite}});
        QString info = tr("检测于 %1").arg(report->checkedAt.toLocalTime().toString("HH:mm:ss"));
        if (report->availableBytes)
            info += tr(" · 可用 %1").arg(QLocale().formattedDataSize(qMin<quint64>(*report->availableBytes,
                                                                         std::numeric_limits<qint64>::max())));
        if (!plan.ready()) info += tr("\n尚未确认完整的逐文件读写能力。");
        if (!plan.allows(ConditionalWrite)) info += tr("\n未验证条件写入，请避免多设备同时提交。");
        summary->setText(destination + info);
        const QList<QPair<Capability, QString>> labels{
            {List, tr("列目录")}, {Download, tr("下载")}, {Upload, tr("上传")}, {Remove, tr("删除")},
            {MakeDirectory, tr("创建目录")}, {RangeDownload, tr("分段下载")}, {ResumableUpload, tr("断点上传")},
            {ServerSideCopy, tr("服务端复制")}, {AtomicRename, tr("原子重命名")},
            {ConditionalWrite, tr("条件写入")}, {RemoteChecksum, tr("远程校验和")},
            {QuotaQuery, tr("空间查询")}, {CaseSensitive, tr("区分大小写")}};
        for (const auto &[key, label] : labels) {
            const auto support = report->support(key);
            const auto description = support == Support::Verified ? tr("已确认") :
                support == Support::Advertised ? tr("服务声明") :
                support == Support::Unsupported ? tr("不支持") : tr("未知");
            new QTreeWidgetItem(features, {label, description});
        }
        features->setVisible(true);
        note->show();
        if (height() < 550) resize(width(), 550);
        return;
    }
}
