#pragma once

#include <QWidget>

class AppContext;

class GraalVMPage final : public QWidget {
    Q_OBJECT
public:
    explicit GraalVMPage(AppContext &context, QWidget *parent = nullptr);

signals:
    void settingsChanged();
};
