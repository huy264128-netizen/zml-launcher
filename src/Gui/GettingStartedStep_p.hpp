#pragma once

#include "LauncherSpacing_p.hpp"
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>
#include <functional>
#include <utility>

// 首页只显示当前一步。进度取自当前界面，不另存完成标记。
class GettingStartedStep final : public QFrame {
public:
    explicit GettingStartedStep(QWidget *parent) : QFrame(parent) {
        setObjectName("gettingStartedStep");
        auto *row = new QHBoxLayout(this);
        row->setContentsMargins(LauncherSpacing::card);
        row->setSpacing(14);
        progress = new QLabel(this);
        progress->setObjectName("guideProgress");
        row->addWidget(progress, 0, Qt::AlignVCenter);
        auto *text = new QVBoxLayout;
        text->setSpacing(3);
        title = new QLabel(this);
        title->setObjectName("guideTitle");
        description = new QLabel(this);
        description->setObjectName("guideDescription");
        for (auto *label : {title, description}) {
            label->setTextFormat(Qt::PlainText);
            label->setWordWrap(true);
            text->addWidget(label);
        }
        row->addLayout(text, 1);
        action = new QPushButton(this);
        action->setObjectName("guideAction");
        action->setProperty("primary", true);
        row->addWidget(action);
        connect(action, &QPushButton::clicked, this, [this] {
            // 导航可能同步切换到下一步。
            if (auto run = next) run();
        });
    }

    void setStep(int number, const QString &heading, const QString &hint,
                 const QString &button = {}, std::function<void()> navigate = {}) {
        progress->setText(QStringLiteral("%1 / 4").arg(number));
        title->setText(heading);
        description->setText(hint);
        next = std::move(navigate);
        action->setText(button);
        action->setAccessibleDescription(hint);
        action->setVisible(bool(next));
    }

private:
    QLabel *progress;
    QLabel *title;
    QLabel *description;
    QPushButton *action;
    std::function<void()> next;
};
