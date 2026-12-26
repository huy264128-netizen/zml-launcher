#pragma once

#include "CloudStorage/InstanceSync.hpp"
#include <QCoreApplication>
#include <QDialog>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QProgressBar;
class QTimer;
class QTreeWidget;

// 使用实例值快照。关闭正在同步的对话框时先请求取消，发布期间等待文件操作结束。
class InstanceSyncDialog final : public QDialog {
  Q_DECLARE_TR_FUNCTIONS(InstanceSyncDialog)
public:
    InstanceSyncDialog(zml::storage::StorageManager &manager, zml::storage::SyncTarget target,
                       QWidget *parent = nullptr);
    ~InstanceSyncDialog() override;
    void reject() override;
    [[nodiscard]] std::optional<VersionSpec> requestedVersion() const { return requested; }

private:
    enum class Mode { Idle, Checking, Verifying, Preview, Applying };
    void reloadAccounts();
    void updateControls();
    void invalidate(bool clearRevisions = false);
    void saveBinding();
    void removeBinding();
    void check();
    void verifyS3();
    bool hasS3Access() const;
    bool needsS3Write() const;
    void preview();
    void showPlan();
    void confirm();
    void updateProgress();
    void finish(const QString &message);
    zml::storage::SyncBinding selection() const;
    zml::storage::StorageManager &manager;
    zml::storage::SyncTarget target;
    std::optional<zml::storage::SyncBinding> bound;
    zml::storage::SyncPlan plan;
    zml::storage::S3SyncAccess s3;
    QUuid s3Check;
    zml::storage::S3Verification s3Verification = zml::storage::S3Verification::ReadExisting;
    zml::storage::InstanceSync::Progress progress;
    std::optional<VersionSpec> incoming, requested;
    QString preserved;
    Mode mode = Mode::Idle;
    QWidget *controls;
    QComboBox *accounts, *direction, *revision;
    QLineEdit *channel;
    QCheckBox *worlds, *mods, *manifest, *trust;
    QPushButton *save, *unbind, *inspect, *apply, *closeButton, *fill, *openFolder;
    QTreeWidget *tree;
    QLabel *destination, *summary, *status;
    QProgressBar *bar;
    QTimer *timer;
};
