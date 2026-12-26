#pragma once
#include "Agent/ChatSessions.hpp"
#include <QDialog>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QTextEdit;

// 浏览和查找不会改变当前目标。仅在 accepted
// 后由聊天页重置上下文并显示所选会话。
class ChatSessionList final : public QDialog {
  Q_OBJECT
public:
  explicit ChatSessionList(zml::agent::ChatSessions &sessions,
                           zml::agent::ChatModelRef model,
                           QWidget *parent = nullptr);
  static QString transcript(const zml::agent::ChatSession &session);

  // 同时支持原聊天框和分条显示的 AssistantTranscript。历史内容一律视作纯文本。
  template <class View>
  static void render(View &view, const zml::agent::ChatSession &session) {
    if constexpr (requires { view.setPlainText(QString{}); }) {
      view.setPlainText(transcript(session));
    } else {
      using Speaker = typename View::Speaker;
      for (const auto &turn : session.turns) {
        view.appendMessage(Speaker::User, questionText(turn),
                           View::Format::Plain);
        view.appendMessage(turn.interrupted ? Speaker::Notice
                                            : Speaker::Assistant,
                           answerText(turn), View::Format::Plain);
      }
    }
  }

private:
  static QString questionText(const zml::agent::ChatTurn &turn);
  static QString answerText(const zml::agent::ChatTurn &turn);
  void refresh(QUuid preferred);
  void preview();
  void updatePolicy();
  void applyPolicy();
  void removeSelected();
  void activate(QUuid id);
  QUuid highlighted() const;
  bool check(const zml::agent::ChatSessions::Result &result);

  zml::agent::ChatSessions &sessions;
  zml::agent::ChatModelRef model;
  QLineEdit *filter, *title;
  QListWidget *list;
  QTextEdit *contents;
  QLabel *status;
  QComboBox *retention;
  QCheckBox *drafts;
  QPushButton *save, *rename, *remove, *choose;
};
