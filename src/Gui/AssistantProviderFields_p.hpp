#pragma once

#include "Agent/ProviderOptions.hpp"
#include <QComboBox>
#include <QFormLayout>
#include <QLabel>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QToolButton>
#include <QVBoxLayout>
#include <limits>

// 只编辑草稿。超时、凭据、保存和确认沿用 AssistantSettingsSection。
class AssistantProviderFields final : public QWidget {
  Q_DECLARE_TR_FUNCTIONS(AssistantProviderFields)
public:
  AssistantProviderFields(QWidget *parent, const std::function<void()> &edited)
      : QWidget(parent) {
    auto *column = new QVBoxLayout(this);
    column->setContentsMargins(0, 0, 0, 0);
    auto *toggle = new QToolButton(this);
    toggle->setObjectName("assistantAdvanced");
    toggle->setText(tr("对话长度与工具调用"));
    toggle->setCheckable(true);
    toggle->setArrowType(Qt::RightArrow);
    toggle->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    column->addWidget(toggle, 0, Qt::AlignLeft);
    auto *panel = new QWidget(this);
    auto *form = new QFormLayout(panel);
    form->setContentsMargins(0, 0, 0, 0);
    form->setRowWrapPolicy(QFormLayout::WrapLongRows);
    const auto spin = [&](const QString &label, const QString &id, int min,
                          int max) {
      auto *field = new QSpinBox(panel);
      field->setObjectName(id);
      field->setAccessibleName(label);
      field->setRange(min, max);
      form->addRow(label, field);
      connect(field, &QSpinBox::valueChanged, this, edited);
      return field;
    };
    constexpr int capacity = std::numeric_limits<int>::max();
    window =
        spin(tr("上下文长度上限（token）"), "assistantContextWindow", 1, capacity);
    reserve = spin(tr("为回复预留（token）"), "assistantOutputReserve", 0,
                   capacity - 1);
    reserve->setSpecialValueText(tr("自动"));
    rounds = spin(tr("每条消息最多调用几轮工具"), "assistantMaxToolRounds", 0,
                  zml::agent::ProviderOptions::maxRounds);
    using zml::agent::ToolMode;
    mode = new QComboBox(panel);
    mode->setObjectName("assistantToolMode");
    mode->setAccessibleName(tr("工具调用方式"));
    mode->addItem(tr("自动选择或指定工具"), int(ToolMode::Named));
    mode->addItem(tr("仅由模型自动选择"), int(ToolMode::Automatic));
    mode->addItem(tr("仅文本聊天（不关联实例）"), int(ToolMode::Disabled));
    form->addRow(tr("工具调用方式"), mode);
    connect(mode, &QComboBox::currentIndexChanged, this, edited);
    auto *hint = new QLabel(
        tr("启动器在本机估算对话长度。超出上限时，从最早的一轮问答开始省略。"
           "选择「自动」会为回复预留上限的四分之一，最多 4096 token。"
           "工具调用方式不影响操作审批。"),
        panel);
    hint->setTextFormat(Qt::PlainText);
    hint->setWordWrap(true);
    hint->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    form->addRow(hint);
    panel->hide();
    column->addWidget(panel);
    connect(toggle, &QToolButton::toggled, panel, [panel, toggle](bool open) {
      toggle->setArrowType(open ? Qt::DownArrow : Qt::RightArrow);
      panel->setVisible(open);
    });
  }

  void populate(zml::agent::ProviderOptions limits,
                zml::agent::ToolMode toolMode) {
    const QSignalBlocker w(window), r(reserve), t(rounds), m(mode);
    window->setValue(limits.window);
    reserve->setValue(limits.reserve);
    rounds->setValue(limits.maxToolRounds);
    mode->setCurrentIndex(mode->findData(int(toolMode)));
  }

  [[nodiscard]] zml::agent::ProviderOptions limits() const {
    return {window->value(), reserve->value(), rounds->value()};
  }
  [[nodiscard]] zml::agent::ToolMode toolMode() const {
    return zml::agent::ToolMode(mode->currentData().toInt());
  }

private:
  QSpinBox *window, *reserve, *rounds;
  QComboBox *mode;
};
