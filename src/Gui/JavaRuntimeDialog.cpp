#include "Gui/JavaRuntimeDialog.hpp"
#include "AppContext/JvmScanner.hpp"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QProgressBar>
#include <QPushButton>
#include <QVBoxLayout>
#include <algorithm>

using zml::java::JavaRuntimeInstaller;

JavaRuntimeDialog::JavaRuntimeDialog(AppContext &context, DownloadManager &downloads, int minimum,
                                     Mode mode, QWidget *parent)
    : QDialog(parent), installer(context, downloads, this), mode(mode) {
    setObjectName("javaRuntimeDialog");
    setWindowTitle(mode == Mode::Missing ? tr("此实例缺少兼容的 Java") :
                   mode == Mode::Update ? tr("检查 Java 更新") : tr("安装或更新 Java"));
    resize(540, 320);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(22, 18, 22, 18);
    layout->setSpacing(12);
    const auto label = [this, layout](const QString &text) {
        auto *result = new QLabel(text, this);
        result->setWordWrap(true);
        result->setTextFormat(Qt::PlainText);
        result->setTextInteractionFlags(Qt::TextSelectableByMouse);
        layout->addWidget(result);
        return result;
    };
    const auto target = zml::java::targetFor(context, minimum);
    const auto title = mode == Mode::Missing
        ? tr("需要 Java %1 或更高版本。安装成功后将继续启动，也可以取消后在启动设置中手动选择 Java。").arg(minimum)
        : mode == Mode::Update ? tr("检查自动匹配的托管 Java。若更新失败，会校验旧安装，通过后继续启动。")
        : tr("安装最新补丁，或校验并复用当前版本。保留旧安装和手动选择，所有实例可共享。");
    label(title);
    auto *form = new QFormLayout;
    versions = new QComboBox(this);
    versions->setObjectName("runtimeMajor");
    if (target) {
        QList<int> choices{8, 11, 17, 21, 25};
        if (!choices.contains(target->major)) choices.append(target->major);
        for (int major : std::as_const(choices)) {
            if (mode != Mode::Manage && major != target->major) continue;
            const auto option = zml::java::targetFor(context, major);
            if (option && major == option->major)
                versions->addItem(tr("Java %1 · %2 / %3").arg(major).arg(option->os, option->arch), major);
        }
        versions->setCurrentIndex(versions->findData(target->major));
    }
    versions->setEnabled(mode == Mode::Manage && target.has_value());
    form->addRow(tr("Eclipse Temurin JRE"), versions);
    layout->addLayout(form);
    label(tr("从 Adoptium 获取清单，通过 GitHub 下载，核对大小和 SHA-256。安装会立即保存到 Java 列表，不包含 GraalVM 工具链。"));
    const auto root = QDir::toNativeSeparators(zml::java::runtimeRoot(context).absolutePath());
    auto *location = label(tr("安装位置  %1").arg(fontMetrics().elidedText(root, Qt::ElideMiddle, 405)));
    location->setToolTip(root);
    layout->addStretch();
    status = label({});
    status->setObjectName("runtimeInstallStatus");
    progress = new QProgressBar(this);
    progress->setObjectName("runtimeProgress");
    progress->hide();
    layout->addWidget(progress);
    auto *buttons = new QDialogButtonBox(this);
    install = buttons->addButton(mode == Mode::Missing ? tr("下载并继续启动") : tr("安装或更新"),
                                 QDialogButtonBox::AcceptRole);
    install->setObjectName("startRuntimeInstall");
    install->setEnabled(target.has_value());
    closeButton = buttons->addButton(tr("取消"), QDialogButtonBox::RejectRole);
    closeButton->setObjectName("cancelRuntimeInstall");
    layout->addWidget(buttons);
    if (!target) status->setText(target.error());
    connect(buttons, &QDialogButtonBox::accepted, this, &JavaRuntimeDialog::start);
    connect(buttons, &QDialogButtonBox::rejected, this, &JavaRuntimeDialog::reject);
    connect(versions, &QComboBox::currentIndexChanged, status, &QLabel::clear);
    connect(&installer, &JavaRuntimeInstaller::taskAdded, this, &JavaRuntimeDialog::taskAdded);
    connect(&installer, &JavaRuntimeInstaller::progress, this,
            [this](const QString &message, qint64 completed, qint64 total) {
        status->setText(message);
        progress->setRange(0, total > 0 ? 100 : 0);
        if (total > 0) progress->setValue(int(std::clamp(completed * 100 / total, 0LL, 100LL)));
    });
    connect(&installer, &JavaRuntimeInstaller::installed, this, [this](const QString &home, bool reused) {
        emit runtimeAdded(home);
        if (this->mode != Mode::Manage) { accept(); return; }
        progress->hide();
        versions->setEnabled(true);
        install->setText(tr("安装或更新"));
        install->setEnabled(true);
        closeButton->setText(tr("完成"));
        const auto runtime = JvmScanner::inspect(QDir(home));
        status->setText((reused ? tr("已是最新版本，文件校验通过。") : tr("安装成功，已加入 Java 列表。")) +
                        (runtime ? '\n' + runtime->name : QString{}));
        status->setToolTip(QDir::toNativeSeparators(home));
    });
    connect(&installer, &JavaRuntimeInstaller::failed, this, [this](const QString &message) {
        if (this->mode == Mode::Update) {
            error = message;
            accept();
            return;
        }
        progress->hide();
        status->setText(message);
        versions->setEnabled(this->mode == Mode::Manage);
        install->setText(tr("重试"));
        install->setEnabled(true);
    });
}

void JavaRuntimeDialog::start() {
    if (!install->isEnabled() || installer.busy() || versions->currentIndex() < 0) return;
    versions->setEnabled(false);
    install->setEnabled(false);
    closeButton->setText(tr("取消"));
    status->setToolTip({});
    status->setText(tr("正在准备 Java 下载…"));
    progress->setRange(0, 0);
    progress->show();
    installer.install(versions->currentData().toInt());
}

void JavaRuntimeDialog::reject() {
    installer.cancel();
    QDialog::reject();
}
