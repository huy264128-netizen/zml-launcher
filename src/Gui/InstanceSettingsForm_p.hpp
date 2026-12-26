#pragma once

#include "InstalledCards_p.hpp"
#include "LauncherSpacing_p.hpp"
#include <QGridLayout>
#include <QLabel>
#include <QResizeEvent>
#include <QVBoxLayout>

// 保留原生编辑控件的焦点、键盘操作和可访问性，只绘制卡片背景与图标。
class InstanceSettingCard final : public QWidget {
public:
    InstanceSettingCard(QWidget *editor, QWidget *parent, const QString &iconId)
        : QWidget(parent), name(editor->accessibleName()) {
        if (!iconId.isEmpty())
            image.load(QStringLiteral(":/instance-icons/%1.png").arg(iconId));
        setObjectName(editor->objectName() + "Card");
        setAttribute(Qt::WA_Hover);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(LauncherSpacing::card);
        row = new QHBoxLayout;
        row->setSpacing(12);
        row->setContentsMargins(ResourceItemStyle::iconSize + 12, 0, 0, 0);
        auto *labels = new QVBoxLayout;
        labels->setSpacing(4);
        auto *title = new QLabel(name, this);
        auto font = title->font();
        font.setWeight(QFont::DemiBold);
        title->setFont(font);
        title->setBuddy(editor);
        summary = new QLabel(this);
        summary->setObjectName("instanceSettingSummary");
        labels->addWidget(title);
        labels->addWidget(summary);
        summary->hide();
        labels->setAlignment(Qt::AlignVCenter);
        row->addLayout(labels, 1);
        editor->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        editor->setMinimumWidth(100);
        row->addWidget(editor, 1);
        layout->addLayout(row);
        setMinimumHeight(ResourceItemStyle::iconSize + LauncherSpacing::card.top() +
                         LauncherSpacing::card.bottom());
    }

    void setSummary(const QString &text, bool selected = false) {
        summary->setText(text);
        summary->setVisible(!text.isEmpty());
        if (active == selected) return;
        active = selected;
        update();
    }

    QHBoxLayout *row;

protected:
    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);
        InstalledCards::drawPanel(painter, rect().adjusted(1, 1, -1, -1), palette(),
                                  active, isEnabled() && underMouse());
        constexpr int size = ResourceItemStyle::iconSize;
        const QRect icon(row->geometry().left(), row->geometry().center().y() - size / 2 + 1, size, size);
        if (image.isNull()) {
            ResourceItemStyle::drawInitial(painter, icon, name, name, palette(), font());
            return;
        }
        // OptiFine 官网提供 16 像素图标，放大时保留原始像素边缘。
        InstalledCards::drawIcon(painter, icon, image,
                                 image.width() < size ? Qt::FastTransformation : Qt::SmoothTransformation);
    }

private:
    QString name;
    QImage image;
    QLabel *summary;
    bool active = false;
};

class InstanceSettingsForm final : public QWidget {
public:
    InstanceSettingsForm() {
        // 切换成双列后仍允许滚动区域缩回单列宽度。
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Minimum);
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(8);
        fields = new QVBoxLayout;
        header = new QHBoxLayout;
        grid = new QGridLayout;
        grid->setSpacing(8);
        layout->addLayout(fields);
        layout->addLayout(header);
        layout->addLayout(grid);
        layout->addStretch();
    }

    InstanceSettingCard *addField(QWidget *editor, const QString &iconId = {}) {
        auto *card = new InstanceSettingCard(editor, this, iconId);
        fields->addWidget(card);
        return card;
    }

    void addLoader(QComboBox *editor, const QString &iconId) {
        auto *card = new InstanceSettingCard(editor, this, iconId);
        grid->addWidget(card, cards.size(), 0, Qt::AlignTop);
        cards.append(card);
    }

    QHBoxLayout *header;
    QList<InstanceSettingCard *> cards;

protected:
    void resizeEvent(QResizeEvent *event) override {
        QWidget::resizeEvent(event);
        const int columns = event->size().width() >= 680 ? 2 : 1;
        if (columns == currentColumns) return;
        currentColumns = columns;
        for (int i = 0; i < cards.size(); ++i) {
            grid->removeWidget(cards[i]);
            grid->addWidget(cards[i], i / columns, i % columns, Qt::AlignTop);
        }
        grid->setColumnStretch(0, 1);
        grid->setColumnStretch(1, columns == 2 ? 1 : 0);
        // 在滚动区域重新计算视口前为所有行保留空间。
        layout()->invalidate();
        layout()->activate();
    }

private:
    QGridLayout *grid;
    QVBoxLayout *fields;
    int currentColumns = 1;
};
