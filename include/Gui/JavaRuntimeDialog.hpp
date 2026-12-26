#pragma once

#include "JavaRuntime/JavaRuntimeInstaller.hpp"
#include <QDialog>

class QComboBox;
class QLabel;
class QProgressBar;
class QPushButton;

class JavaRuntimeDialog final : public QDialog {
    Q_OBJECT
public:
    enum class Mode { Manage, Missing, Update };
    JavaRuntimeDialog(AppContext &context, DownloadManager &downloads, int minimum, Mode mode, QWidget *parent);
    void start();
    void reject() override;
    [[nodiscard]] QString updateError() const { return error; }

signals:
    void taskAdded(DownloadTaskPtr task);
    void runtimeAdded(const QString &home);

private:
    zml::java::JavaRuntimeInstaller installer;
    Mode mode;
    QComboBox *versions;
    QLabel *status;
    QProgressBar *progress;
    QPushButton *install;
    QPushButton *closeButton;
    QString error;
};
