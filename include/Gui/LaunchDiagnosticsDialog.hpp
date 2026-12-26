#pragma once

#include "GameInstance/instance.hpp"
#include <QWidget>
#include <atomic>

class QPlainTextEdit;
class QPushButton;

// 报告仅包含本机检查结果与匹配到的建议，不回显日志原文、启动命令或凭据。
class LaunchDiagnosticsDialog final : public QWidget {
    Q_OBJECT
public:
    struct Input {
        QString javaHome, mode, modeLabel, accountState;
        QString recentLog;
        std::optional<int> exitCode;
        bool busy = false;
        bool useGraalVM = false;
    };
    explicit LaunchDiagnosticsDialog(const AppContext &context, QWidget *parent = nullptr);
    ~LaunchDiagnosticsDialog() override;
    void setReport(const Instance *instance, const Input &input);

signals:
    void refreshRequested();
    void repairRequested(std::shared_ptr<const Version> snapshot);

private:
    void inspect();
    const AppContext &context;
    QString summary;
    QPlainTextEdit *report;
    QPushButton *check;
    QPushButton *repair;
    QDir root;
    std::shared_ptr<const Version> version;
    std::shared_ptr<std::atomic_bool> cancelled = std::make_shared<std::atomic_bool>(false);
    quint64 generation = 0;
};
