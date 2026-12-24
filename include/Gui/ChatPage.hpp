#pragma once
#include "Agent/AssistantSettings.hpp"
#include "Agent/InstanceTools.hpp"
#include <QWidget>

class QComboBox;

class QLabel;
class QPlainTextEdit;
class QPushButton;
class QTextEdit;
class QVBoxLayout;

class ChatPage final : public QWidget {
public:
  explicit ChatPage(zml::agent::AssistantSettings &settings, QWidget *parent = nullptr);

  void setInstanceSource(zml::agent::InstanceSource source);
  void reloadInstances();

protected:
  void showEvent(QShowEvent *event) override;
  bool eventFilter(QObject *watched, QEvent *event) override;

private:
  void selectTarget();
  zml::agent::InstanceSource source;
  QList<zml::agent::InstanceTarget> targets;
  QList<zml::agent::ToolSpec> tools;
  QComboBox *picker;
  QWidget *suggestions;
  QString suggestedTool;
  void configure();
  void updateModel();
  void send();
  void reset();
  void updateControls();
  void append(const QString &text, bool heading = false);
  void endReply(const QString &error);

  zml::agent::AssistantSettings &settings;
  zml::agent::History history;
  zml::agent::Agent *active = nullptr;
  QVBoxLayout *column;
  QLabel *welcome, *notice;
  QTextEdit *messages;
  QPlainTextEdit *input;
  QPushButton *choose, *submit, *clear;
  QString question, partial;
  int replyStart = 0;
  bool composing = false;
};
