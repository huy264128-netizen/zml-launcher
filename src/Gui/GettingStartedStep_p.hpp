#pragma once

#include "LauncherSpacing_p.hpp"
#include <QCoreApplication>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QToolButton>
#include <QVBoxLayout>
#include <functional>
#include <utility>

class GettingStartedStep final : public QFrame {
    Q_DECLARE_TR_FUNCTIONS(GettingStartedStep)
public:
    GettingStartedStep(QWidget *parent, const std::function<void()> &refresh) : QFrame(parent) {
        setObjectName("gettingStartedStep");
        auto *row = new QHBoxLayout(this);
        row->setContentsMargins(LauncherSpacing::card);
        row->setSpacing(14);
        auto *steps = new QHBoxLayout;
        steps->setSpacing(4);
        const auto addArrow = [&](const QString &name, const QString &label, Qt::ArrowType arrow, int delta) {
            auto *button = new QToolButton(this);
            button->setObjectName(name);
            button->setArrowType(arrow);
            button->setToolTip(label);
            button->setAccessibleName(label);
            button->setCursor(Qt::PointingHandCursor);
            button->setFocusPolicy(Qt::StrongFocus);
            steps->addWidget(button);
            connect(button, &QToolButton::clicked, this, [this, delta, refresh] {
                currentStep += delta;
                refresh();
            });
            return button;
        };
        previous = addArrow("guidePrevious", tr("上一步"), Qt::LeftArrow, -1);
        progress = new QLabel(this);
        progress->setObjectName("guideProgress");
        steps->addWidget(progress, 0, Qt::AlignVCenter);
        next = addArrow("guideNext", tr("下一步"), Qt::RightArrow, 1);
        row->addLayout(steps);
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
            if (auto run = navigate) run();
        });
    }

    void resetSelection() { suggestedStep = 0; }

    int selectStep(int suggested) {
        // 普通界面刷新保留手动翻页，推荐步骤变化或重新展开时恢复自动引导。
        if (suggestedStep != suggested) {
            suggestedStep = suggested;
            currentStep = suggested;
        }
        progress->setText(QStringLiteral("%1 / %2").arg(currentStep).arg(stepCount));
        previous->setEnabled(currentStep > 1);
        next->setEnabled(currentStep < stepCount);
        return currentStep;
    }

    void setContent(const QString &heading, const QString &hint,
                    const QString &button = {}, std::function<void()> onClick = {}) {
        title->setText(heading);
        description->setText(hint);
        navigate = std::move(onClick);
        action->setText(button);
        action->setAccessibleDescription(hint);
        action->setVisible(bool(navigate));
    }

private:
    static constexpr int stepCount = 4;
    int suggestedStep = 0;
    int currentStep = 1;
    QToolButton *previous;
    QToolButton *next;
    QLabel *progress;
    QLabel *title;
    QLabel *description;
    QPushButton *action;
    std::function<void()> navigate;
};
