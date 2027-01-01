#pragma once

#include "Agent/Model.hpp"
#include <QComboBox>
#include <QCoreApplication>
#include <QSignalBlocker>

// 聊天页在选项内显示标题，设置页由表单提供标题。两处共用协议值和译文。
class AssistantReasoningPicker final : public QComboBox {
  Q_DECLARE_TR_FUNCTIONS(AssistantReasoningPicker)
public:
  explicit AssistantReasoningPicker(QWidget *parent, bool inChat = false)
      : QComboBox(parent), inChat(inChat) {
    setObjectName(inChat ? "chatReasoningEffort" : "assistantReasoningEffort");
    setAccessibleName(tr("思考强度"));
    setSizeAdjustPolicy(AdjustToContents);
  }

  void populate(const zml::agent::Model &model, const QString &selected,
                bool withTools = false) {
    const QSignalBlocker blocker(this);
    const auto levels = model.reasoningEfforts(withTools);
    clear();
    const auto add = [this](const QString &label, const QString &id) {
      addItem(inChat ? tr("思考强度 · %1").arg(label) : label, id);
    };
    if (levels.isEmpty()) {
      add(tr("默认"), {});
      setToolTip(tr("此模型不支持按档位设置思考强度。"));
      return;
    }
    if (levels.size() == 1 && levels.first() == "none") {
      add(tr("关闭"), "none");
      setToolTip(
          tr("DeepSeek 调用实例工具时会关闭思考。切换到普通聊天即可调整。"));
      return;
    }
    add(tr("默认"), {});
    for (const auto &level : levels) {
      if (level == "none")
        add(tr("关闭"), level);
      else if (level == "minimal")
        add(tr("极低"), level);
      else if (level == "low")
        add(tr("低"), level);
      else if (level == "medium")
        add(tr("中"), level);
      else if (level == "high")
        add(tr("高"), level);
      else if (level == "xhigh")
        add(tr("极高"), level);
      else if (level == "max")
        add(tr("最高"), level);
    }
    const int index = findData(selected);
    setCurrentIndex(index < 0 ? 0 : index);
    setToolTip(inChat ? tr("从下一条消息起生效，仅用于当前对话。新对话使用模型"
                           "配置中的思考强度。")
                      : tr("默认由模型决定。较高的强度可能增加等待时间和费用。"
                           "若模型不支持所选档位，请改用默认值。"));
  }

private:
  const bool inChat;
};
