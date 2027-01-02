#pragma once
#include "Agent/AssistantSettings.hpp"
#include "Agent/ChatSessions.hpp"
#include "Agent/InstanceTools.hpp"
#include "Gui/AssistantCard.hpp"
#include "Gui/AssistantTranscript.hpp"
#include <QSet>
#include <QTimer>
#include <QWidget>

class QComboBox;
class QLabel;
class QPlainTextEdit;
class QPushButton;
class AssistantApprovalMenu;
class AssistantReasoningPicker;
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
  using Navigation = std::function<bool(AssistantTranscript::Destination,
                                        const zml::agent::InstanceTarget &)>;
  void setNavigationHandler(Navigation handler) {
    navigation = std::move(handler);
  }
  void reloadInstances();
  void followInstance(const QString &directory);
  void setSessionDirectory(const QDir &profile);

signals:
  void instanceModsChanged(const QString &gameDirectory);
  void instanceResourcesChanged(const QString &gameDirectory);

protected:
  void showEvent(QShowEvent *event) override;
  void keyPressEvent(QKeyEvent *event) override;
  bool eventFilter(QObject *watched, QEvent *event) override;

private:
  void updateToolbar();
  void selectTarget();
  void buildTools();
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
  void newConversation(bool keepOnFailure = false);
  void resetConversation();
  void restoreSession();
  void showSessions();
  bool saveDraft();
  bool checkSession(const zml::agent::ChatSessions::Result &result);
  const zml::agent::InstanceTarget *sessionTarget() const;
  zml::agent::ChatSessions sessions;
  QPushButton *sessionButton;
  QTimer draftSaver;
  std::optional<QDir> sessionDirectory;
  bool savedView = false, readOnlySession = false;
  bool portableDraft = false;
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
  AssistantReasoningPicker *reasoning;
  QString defaultEffort;
  AssistantApprovalMenu *approvalMenu;
  QPushButton *undoEdit;
  QLabel *scope, *receipt;
  QPointer<AssistantCard> card;
  std::optional<std::stop_source> undoing;
  QString undoPath, undoBatchRef;
  bool hasBatchRecord = false;
  QWidget *composer;
  Navigation navigation;
  void configure();
  void updateModel();
  void updateModelLabel();
  void resetReasoning();
  void send();
  void reset();
  void updateControls();
  void endReply(const QString &error, bool canceled = false);

  zml::agent::AssistantSettings &settings;
  std::function<bool()> settingsHandler;
  zml::agent::History history;
  zml::agent::Agent *active = nullptr;
  QVBoxLayout *column;
  QLabel *welcome, *notice;
  AssistantTranscript *messages;
  QPlainTextEdit *input;
  QPushButton *choose, *submit, *clear;
  QString question;
  bool composing = false;
};
