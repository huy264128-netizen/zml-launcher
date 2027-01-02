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
    InstanceSettingCard(QWidget *editor, QWidget *parent, const QString &iconId,
                        LauncherIcon::Shape fallbackIcon)
        : QWidget(parent), fallback(fallbackIcon) {
        if (!iconId.isEmpty())
            image.load(QStringLiteral(":/instance-icons/%1.png").arg(iconId));
        setObjectName(editor->objectName() + "Card");
        setAttribute(Qt::WA_Hover);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        auto *layout = new QVBoxLayout(this);
        constexpr auto padding = LauncherSpacing::strip;
        layout->setContentsMargins(padding);
        row = new QHBoxLayout;
        row->setSpacing(12);
        row->setContentsMargins(ResourceItemStyle::iconSize + 12, 0, 0, 0);
        auto *labels = new QVBoxLayout;
        labels->setSpacing(4);
        auto *title = new QLabel(editor->accessibleName(), this);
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
        setMinimumHeight(ResourceItemStyle::iconSize + padding.top() + padding.bottom());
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
            LauncherIcon::make(fallback, this).paint(&painter, icon.adjusted(7, 7, -7, -7));
            return;
        }
        // OptiFine 官网提供 16 像素图标，放大时保留原始像素边缘。
        InstalledCards::drawIcon(painter, icon, image,
                                 image.width() < size ? Qt::FastTransformation : Qt::SmoothTransformation);
    }

private:
    LauncherIcon::Shape fallback;
    QImage image;
    QLabel *summary;
    bool active = false;
};

class InstanceSettingsForm final : public QWidget {
public:
    InstanceSettingsForm() {
        // 切换成多列后仍允许滚动区域缩回单列宽度。
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Minimum);
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(LauncherSpacing::gap);
        fields = new QVBoxLayout;
        versions = new QVBoxLayout;
        header = new QHBoxLayout;
        grid = new QGridLayout;
        grid->setSpacing(LauncherSpacing::gap);
        layout->addLayout(fields);
        layout->addLayout(versions);
        layout->addLayout(header);
        layout->addLayout(grid);
        layout->addStretch();
    }

    InstanceSettingCard *addField(QWidget *editor, const QString &iconId = {}) {
        auto *card = new InstanceSettingCard(editor, this, iconId, LauncherIcon::Instance);
        fields->addWidget(card);
        return card;
    }

    InstanceSettingCard *addVersion(QWidget *editor, const QString &iconId = {}) {
        auto *card = new InstanceSettingCard(editor, this, iconId, LauncherIcon::General);
        versions->addWidget(card, 1);
        return card;
    }

    void addLoader(QComboBox *editor, const QString &iconId) {
        auto *card = new InstanceSettingCard(editor, this, iconId, LauncherIcon::Section);
        grid->addWidget(card, cards.size(), 0, Qt::AlignTop);
        cards.append(card);
    }

    QHBoxLayout *header;
    QList<InstanceSettingCard *> cards;

protected:
    void resizeEvent(QResizeEvent *event) override {
        QWidget::resizeEvent(event);
        // 保留版本选择框的可用宽度，超宽窗口最多分成四列。
        const int gap = grid->horizontalSpacing();
        constexpr int cardWidth = 320;
        const int columns = qBound(1, (event->size().width() + gap) / (cardWidth + gap), 4);
        if (columns == currentColumns) return;
        versions->setDirection(columns == 1 ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
        for (int i = 0; i < qMax(columns, currentColumns); ++i)
            grid->setColumnStretch(i, i < columns ? 1 : 0);
        currentColumns = columns;
        for (int i = 0; i < cards.size(); ++i) {
            grid->removeWidget(cards[i]);
            grid->addWidget(cards[i], i / columns, i % columns, Qt::AlignTop);
        }
        // 在滚动区域重新计算视口前为所有行保留空间。
        layout()->invalidate();
        layout()->activate();
    }

private:
    QGridLayout *grid;
    QVBoxLayout *fields;
    QBoxLayout *versions;
    int currentColumns = 1;
};
