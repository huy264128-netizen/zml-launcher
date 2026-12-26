#pragma once

#include <QFrame>
#include <optional>

class QBoxLayout;
class QCheckBox;
class QLineEdit;

// 卡片只对应一次请求。关闭后即使旧按钮仍在等待 Qt 回收也不能再次提交。
class AssistantCard final : public QFrame {
  Q_OBJECT
public:
  struct Content {
    QString title, instance, directory, details, hint, confirm;
    std::optional<QStringList>
        choices; // 提问可没有预设选项。审批没有回答输入框。
    QString remember;
  };
  explicit AssistantCard(const Content &content, QWidget *parent);
  void dismiss();
  void decline();

signals:
  void answered(bool accepted, const QString &answer, bool remember);

protected:
  void resizeEvent(QResizeEvent *event) override;

private:
  void respond(bool accepted);
  QBoxLayout *footer;
  QLineEdit *answer = nullptr;
  QCheckBox *remember = nullptr;
  bool pending = true;
};
