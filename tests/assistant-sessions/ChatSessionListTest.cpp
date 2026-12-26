#include "Gui/ChatSessionList.hpp"
#include "Fixture.hpp"
#include <QCheckBox>
#include <QComboBox>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QTextEdit>
#include <QtTest>
using namespace session_fixture;

namespace {
void answer(QMessageBox::StandardButton button) {
  QTimer::singleShot(0, qApp, [button] {
    auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
    QVERIFY(box && box->button(button));
    box->button(button)->click();
  });
}
} // namespace

class ChatSessionListTest final : public QObject {
  Q_OBJECT
private slots:
  void filterRenameAndOpen() {
    const auto active = model();
    ChatSessions store;
    QVERIFY(store.create(active, nullptr));
    const auto first = store.selectedId();
    QVERIFY(turn(store, "第一个会话", "<b>literal & plain"));
    QVERIFY(store.setDraft(first, "保存的草稿", active));
    QVERIFY(store.create(active, nullptr));
    const auto second = store.selectedId();
    QVERIFY(turn(store, "第二个会话", "another response"));
    ChatSessionList dialog(store, active);
    dialog.resize(700, 520);
    dialog.show();
    auto *list = dialog.findChild<QListWidget *>("chatSessionRows");
    auto *search = dialog.findChild<QLineEdit *>("chatSessionSearch");
    auto *title = dialog.findChild<QLineEdit *>("chatSessionTitle");
    auto *text = dialog.findChild<QTextEdit *>("chatSessionPreview");
    auto *open = dialog.findChild<QPushButton *>("chatSessionOpen");
    auto *rename = dialog.findChild<QPushButton *>("chatSessionRename");
    QVERIFY(list && search && title && text && open && rename);
    QTRY_VERIFY(dialog.isVisible());
    QVERIFY(text->isReadOnly());
    QCOMPARE(list->count(), 2);
    QVERIFY(list->visualItemRect(list->item(0)).height() >=
            3 * list->fontMetrics().lineSpacing() + 4);
    QVERIFY(!open->isEnabled());
    search->setText("literal");
    QCOMPARE(list->count(), 1);
    QVERIFY(text->toPlainText().contains("<b>literal & plain"));
    QVERIFY(text->toPlainText().contains("保存的草稿"));
    QCOMPARE(store.selectedId(), second);
    title->setText("渲染设置");
    rename->click();
    QCOMPARE(store.find(first)->title, "渲染设置");
    QCOMPARE(store.selectedId(), second);
    search->setText("no match");
    QVERIFY(!list->count() && !open->isEnabled() && !rename->isEnabled());
    search->setText("渲染");
    const auto screenshot = qEnvironmentVariable("ZML_SESSION_PREVIEW");
    if (!screenshot.isEmpty())
      QVERIFY(dialog.grab().save(screenshot));
    QSignalSpy chosen(&dialog, &QDialog::accepted);
    QTest::mouseClick(open, Qt::LeftButton);
    QCOMPARE(chosen.size(), 1);
    QCOMPARE(store.selectedId(), first);
  }

  void privacyAndRemoval() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto active = model();
    ChatSessions store;
    QVERIFY(store.open(QDir(dir.path())));
    QVERIFY(store.create(active, nullptr));
    QVERIFY(turn(store, "seed question", "seed answer"));
    QVERIFY(store.setDraft(store.selectedId(), "private draft", active));
    ChatSessionList dialog(store, active);
    dialog.show();
    auto *days = dialog.findChild<QComboBox *>("chatSessionRetention");
    auto *drafts = dialog.findChild<QCheckBox *>("chatSessionDrafts");
    auto *save = dialog.findChild<QPushButton *>("chatSessionApply");
    auto *remove = dialog.findChild<QPushButton *>("chatSessionDelete");
    QVERIFY(days && drafts && save && remove);
    QVERIFY(!drafts->isEnabled() && !save->isEnabled());
    days->setCurrentIndex(days->findData(7));
    QVERIFY(drafts->isEnabled() && !drafts->isChecked());
    answer(QMessageBox::No);
    save->click();
    QVERIFY(!QFile::exists(path(dir)));
    drafts->click();
    answer(QMessageBox::Yes);
    save->click();
    QVERIFY(read(dir).contains("private draft"));
    days->setCurrentIndex(days->findData(0));
    QVERIFY(!drafts->isChecked() && !drafts->isEnabled());
    answer(QMessageBox::Yes);
    save->click();
    QVERIFY(!read(dir).contains("private draft") &&
            !read(dir).contains("seed"));
    answer(QMessageBox::No);
    remove->click();
    QVERIFY(store.selected() && dialog.isVisible());
    answer(QMessageBox::Yes);
    remove->click();
    QVERIFY(!store.selected() && store.search().isEmpty());
    QCOMPARE(dialog.result(), int(QDialog::Accepted));
  }

  void noAutoExecution() {
    const auto active = model();
    ChatSessions store;
    QVERIFY(store.create(active, nullptr));
    const auto id = store.selectedId();
    QVERIFY(store.begin(id, {Role::User, "未完成的操作"}, active));
    store.interrupt();
    ChatSessionList dialog(store, active);
    dialog.show();
    auto *text = dialog.findChild<QTextEdit *>("chatSessionPreview");
    QVERIFY(text && text->toPlainText().contains("中断"));
    auto *create = dialog.findChild<QPushButton *>("chatSessionNew");
    QVERIFY(create);
    create->click();
    QVERIFY(!store.selected());
    QVERIFY(store.find(id)->turns.first().interrupted);
  }
};

QTEST_MAIN(ChatSessionListTest)
#include "ChatSessionListTest.moc"
