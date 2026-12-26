#pragma once
#include "Agent/AssistantSettings.hpp"
#include "Agent/InstanceTools.hpp"
#include "Gui/AssistantCard.hpp"
#include <QSet>
#include <QWidget>

class QComboBox;
class QLabel;
class QPlainTextEdit;
class QPushButton;
class QTextEdit;
class QVBoxLayout;

class ChatPage final : public QWidget {
  Q_OBJECT
public:
  explicit ChatPage(zml::agent::AssistantSettings &settings,
                    QWidget *parent = nullptr);
  ~ChatPage() override;

  void setInstanceSource(zml::agent::InstanceSource source);
  void setPreferredInstance(std::function<QString()> preferred);
  void setSettingsHandler(std::function<bool()> handler) {
    settingsHandler = std::move(handler);
  }
  void reloadInstances();

signals:
  void instanceModsChanged(const QString &gameDirectory);

protected:
  void showEvent(QShowEvent *event) override;
  void keyPressEvent(QKeyEvent *event) override;
  bool eventFilter(QObject *watched, QEvent *event) override;

private:
  void selectTarget();
  void buildTools();
  void suggest(const QString &name, const QString &text);
  using Approval = zml::agent::InstanceApproval;
  enum class ApprovalMode { AskEachTime, AutoApproveAll };
  void updateApprovals();
  void approveQuery(const QString &name, const QJsonObject &args,
                    zml::agent::ApprovalReply respond);
  void confirm(const QString &title, const QString &details,
               const QString &button, const QString &name,
               const QJsonObject &args);
  void showReview(const QString &title, const QString &details,
                  const QString &button, zml::agent::ApprovalReply respond,
                  std::optional<Approval> approval = {});
  void showQuestion(const QJsonObject &args, zml::agent::ToolCompletion done);
  void showCard(AssistantCard::Content content,
                std::function<void(bool, const QString &)> respond,
                std::optional<Approval> approval = {});
  void dismissCard();
  void showResult(const QJsonObject &outcome);
  void undoLastEdit();
  void discardReply();
  void newConversation();
  bool selectionValid() const;
  ApprovalMode approvalMode = ApprovalMode::AskEachTime;
  QSet<Approval> automatic;
  std::shared_ptr<zml::agent::FileEdits> edits;
  zml::agent::InstanceSource source;
  std::function<QString()> preferredInstance;
  bool manualPlainChat = false;
  QList<zml::agent::InstanceTarget> targets;
  QList<zml::agent::ToolSpec> tools;
  QComboBox *picker, *approvalPicker;
  QPushButton *undoEdit;
  QLabel *scope, *receipt;
  QPointer<AssistantCard> card;
  std::optional<std::stop_source> undoing;
  QString undoPath;
  QWidget *suggestions, *composer;
  QString suggestedTool;
  bool exampleDraft = false;
  void configure();
  void updateModel();
  void send();
  void reset();
  void updateControls();
  void append(const QString &text, bool heading = false);
  void endReply(const QString &error);

  zml::agent::AssistantSettings &settings;
  std::function<bool()> settingsHandler;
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
