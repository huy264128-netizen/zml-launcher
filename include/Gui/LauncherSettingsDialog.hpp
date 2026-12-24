#pragma once

#include "AppContext/AppContext.hpp"
#include <QDialog>

class QCheckBox;
class QComboBox;
class QLabel;
class QPushButton;

// 首次引导和后续全局设置共用一份表单。登录交给首页已有的会话。
class LauncherSettingsDialog final : public QDialog {
    Q_OBJECT
public:
    explicit LauncherSettingsDialog(AppContext &context, QWidget *parent = nullptr);
    void updateAccounts(const QString &selected = {});
    void setLoginState(bool loading, bool busy, const QString &message, bool cancellable = false);

signals:
    void loginRequested();

private:
    void refreshJava(const QString &preferred);
    void save();
    AppContext &context;
    QList<jvmInfo> candidates;
    QComboBox *directory;
    QComboBox *account;
    QComboBox *preferredJava;
    QComboBox *mode;
    QCheckBox *scanOnStartup;
    QLabel *message;
    QLabel *javaDetails;
    QLabel *loginStatus;
    QPushButton *signIn;
    QPushButton *apply;
    QPushButton *removeJava;
    bool accountsReady = false;
};
