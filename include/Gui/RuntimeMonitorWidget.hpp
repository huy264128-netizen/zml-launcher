#pragma once

#include <QWidget>
#include <array>

class OfflineLaunchController;
class QLabel;
class QLineEdit;
class QPushButton;
class QPlainTextEdit;
class QTreeWidget;
class QTimer;
class HeapHistory;

class RuntimeMonitorWidget final : public QWidget {
    Q_OBJECT
public:
    explicit RuntimeMonitorWidget(OfflineLaunchController &controller, QWidget *parent = nullptr);

private:
    void phaseChanged();
    void updateMetrics(const QJsonObject &data);
    void showSnapshot(const QJsonObject &data);
    void filterThreads();
    void updateCapture();

    OfflineLaunchController &controller;
    QLabel *status, *memory, *summary;
    std::array<QLabel *, 4> values{};
    HeapHistory *history;
    QTimer *freshness;
    QPushButton *capture;
    QLineEdit *search;
    QTreeWidget *threads;
    QPlainTextEdit *stack;
    bool pending = false;
    bool available = true;
    bool sampled = false;
};
