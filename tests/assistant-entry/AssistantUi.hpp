#pragma once

#include "Gui/AssistantTranscript.hpp"
#include "Gui/ChatPage.hpp"
#include "Gui/ChatSessionList.hpp"
#include <QApplication>
#include <QComboBox>
#include <QLabel>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTest>

namespace launcher_test {
namespace {
struct AssistantUi {
  ChatPage *page;
  QPlainTextEdit *input = page->findChild<QPlainTextEdit *>();
  QPushButton *send = page->findChild<QPushButton *>("send");
  QPushButton *choose = page->findChild<QPushButton *>("chooseModel");
  QPushButton *sessions = page->findChild<QPushButton *>("chatSessions");
  QPushButton *fresh = page->findChild<QPushButton *>("newConversation");
  QComboBox *picker = page->findChild<QComboBox *>("chatInstance");
  AssistantTranscript *view = page->findChild<AssistantTranscript *>();

  bool ready() const {
    return input && send && choose && sessions && fresh && picker && view;
  }

  void ask(const QString &text) {
    input->setPlainText(text);
    QTest::keyClick(input, Qt::Key_Return);
  }

  AssistantCard *card() const {
    for (auto *row : page->findChildren<AssistantCard *>("approvalCard"))
      if (row->isVisible())
        return row;
    return nullptr;
  }

  bool respond(bool approve) const {
    if (!card())
      return false;
    auto *button = card()->findChild<QPushButton *>(
        approve ? "applyInstanceChange" : "declineInstanceChange");
    if (!button || !button->isEnabled())
      return false;
    button->click();
    return true;
  }

  QWidget *row(const QString &id) const {
    for (auto *item : view->findChildren<QWidget *>("toolCall"))
      if (item->property("toolCallId").toString() == id)
        return item;
    return nullptr;
  }

  QString badge(const QString &id) const {
    auto *item = row(id);
    auto *label = item ? item->findChild<QLabel *>("toolCallState") : nullptr;
    return label ? label->text() : QString{};
  }

  QPointer<ChatSessionList> conversations() const {
    sessions->click();
    return page->findChild<ChatSessionList *>();
  }
};

bool confirmProfile(QWidget *settings, bool accept) {
  for (auto *box : settings->findChildren<QMessageBox *>()) {
    if (!box->isVisible())
      continue;
    auto *cancel = box->button(QMessageBox::Cancel);
    if (!cancel || box->defaultButton() != cancel)
      return false;
    if (!accept) {
      cancel->click();
      return true;
    }
    for (auto *button : box->buttons()) {
      if (box->buttonRole(button) == QMessageBox::AcceptRole) {
        button->click();
        return true;
      }
    }
  }
  return false;
}

void answerConversationDialog(bool accept) {
  QTimer::singleShot(0, qApp, [accept] {
    auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
    QVERIFY(box);
    const auto safe = box->defaultButton() == box->button(QMessageBox::No);
    box->button(accept ? QMessageBox::Yes : QMessageBox::No)->click();
    QVERIFY(safe);
  });
}
} // namespace

} // namespace launcher_test
