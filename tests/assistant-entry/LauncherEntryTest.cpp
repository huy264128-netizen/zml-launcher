#include "AssistantUi.hpp"
#include "../VisualCheck.hpp"
#include "Gui/HomePage.hpp"
#include "Gui/SettingsPage.hpp"
#include <QCheckBox>
#include <QLayout>
#include <QLineEdit>
#include <QRegion>
#include <QScrollArea>
#include <QScrollBar>
#include <QTabBar>
#include <QToolButton>
#include <qt6keychain/keychain.h>

using namespace launcher_test;

class LauncherEntryTest final : public QObject {
  Q_OBJECT

  static bool inWindow(QWidget *window, QWidget *control) {
    if (!control || !control->isVisible() || control->size().isEmpty())
      return false;
    const QRect bounds(control->mapTo(window, QPoint{}), control->size());
    const QRegion inside(control->rect().adjusted(2, 2, -2, -2));
    return window->rect().contains(bounds) && !inside.isEmpty() &&
           inside.subtracted(control->visibleRegion()).isEmpty();
  }

  static void darkPalette() {
    auto dark = QApplication::palette();
    dark.setColor(QPalette::Window, QColor("#25272b"));
    dark.setColor(QPalette::Base, QColor("#191b1e"));
    dark.setColor(QPalette::Button, QColor("#25272b"));
    for (auto role : {QPalette::Text, QPalette::WindowText, QPalette::ButtonText})
      dark.setColor(role, QColor("#f1f3f7"));
    QApplication::setPalette(dark);
  }

  void guide(QWidget *window, const QString &root, bool english) {
    const auto theme = qEnvironmentVariable("ZML_TEST_THEME");
    const auto output = qEnvironmentVariable("ZML_INTEGRATION_SCREENSHOTS");
    if (theme == "dark")
      darkPalette();
    window->resize(720, 480);
    window->activateWindow();
    auto *settings = window->findChild<SettingsPage *>("settingsPage");
    auto *home = window->findChild<HomePage *>();
    QVERIFY(home && settings);
    QTRY_VERIFY(settings->isVisible());
    QCOMPARE(settings->currentPageKey(), "general");
    auto *directory = settings->findChild<QComboBox *>("defaultGameDirectory");
    auto *finish = settings->findChild<QPushButton *>("saveLauncherSettings");
    auto *next = window->findChild<QPushButton *>("guideAction");
    auto *hide = window->findChild<QToolButton *>("hideGettingStarted");
    auto *open = window->findChild<QToolButton *>("showGettingStarted");
    QVERIFY(directory && finish && next && open && hide);
    const auto visible = [window](QWidget *control) {
      return inWindow(window, control) && control->isEnabled();
    };
    const auto focus = [&](QWidget *target, const QString &step) {
      QCoreApplication::processEvents();
      const auto before = target->grab().toImage();
      const bool focused = target->hasFocus();
      for (int i = 0; i < 100 && !target->hasFocus(); ++i) {
        QWidget *current = QApplication::focusWidget();
        QTest::keyClick(current ? current : window, Qt::Key_Tab);
        QCoreApplication::processEvents();
      }
      if (!output.isEmpty())
        ZML_VISUAL(window->grab().save(QDir(output).filePath(
            QString("guide-%1-%2-%3.png").arg(english ? "en" : "zh", theme, step))));
      QCOMPARE(window->size(), QSize(720, 480));
      QVERIFY2(target->hasFocus(), qPrintable(target->objectName()));
      QTRY_VERIFY2(visible(target), qPrintable(target->objectName()));
      // Verify a visible focus change, including the QSS border in both palettes.
      if (!focused)
        ZML_VISUAL(before != target->grab().toImage());
    };
    QCOMPARE(finish->text(), english ? "Complete setup" : "完成设置");
    directory->setEditText(root + "/empty/.minecraft");
    directory->setFocus();
    QTRY_VERIFY(finish->isEnabled());
    focus(finish, "finish");
    if (QTest::currentTestFailed()) return;
    QTest::keyClick(finish, Qt::Key_Space);
    QTRY_VERIFY(home->isVisible() && visible(next) && visible(hide));
    QCOMPARE(next->text(), english ? "New instance" : "新建实例");
    focus(hide, "collapse");
    if (QTest::currentTestFailed()) return;
    QTest::keyClick(hide, Qt::Key_Space);
    window->findChild<QToolButton *>("sidebarToggle")->click();
    QTRY_VERIFY(open->isVisible() && !next->isVisible());
    home->reloadDirectory(root + "/game");
    focus(open, "reopen");
    if (QTest::currentTestFailed()) return;
    QTest::keyClick(open, Qt::Key_Space);
    QTRY_VERIFY(visible(next) && !open->isVisible());
    QCOMPARE(next->text(), english ? "Choose instance" : "选择实例");
    focus(next, "choose");
    if (QTest::currentTestFailed()) return;
    QTest::keyClick(next, Qt::Key_Space);
    auto *versions = window->findChild<QComboBox *>("versionSelector");
    QVERIFY(versions && versions->isVisible() && versions->hasFocus());
    QCOMPARE(versions->currentIndex(), -1);
    QCOMPARE(versions->count(), 1);
    QCOMPARE(QKeychain::fixture.reads, 0);
    QCOMPARE(QKeychain::fixture.writes, 0);
    QVERIFY(window->close());
  }

private slots:
  void assistant() {
    const bool english = qEnvironmentVariable("ZML_TEST_LANG") == "en";
    const QString root = qEnvironmentVariable("ZML_TEST_HOME");
    QWidget *window = nullptr;
    for (auto *widget : QApplication::topLevelWidgets())
      if (widget->isVisible() && widget->findChild<ChatPage *>())
        window = widget;
    QVERIFY(window);
    QCOMPARE(window->devicePixelRatioF(), 1.5);
    if (qEnvironmentVariable("ZML_TEST_PHASE") == "guide")
      return guide(window, root, english);
    window->resize(1280, 820);
    auto *tabs = window->findChild<QTabBar *>("launcherTabs");
    auto *page = window->findChild<ChatPage *>();
    auto *settings = window->findChild<SettingsPage *>("settingsPage");
    QVERIFY(tabs && page && settings);
    QVERIFY(!page->isVisible());
    int index = -1;
    for (int i = 0; i < tabs->count(); ++i)
      if (tabs->tabText(i) == (english ? "Assistant" : "助手"))
        index = i;
    QVERIFY(index >= 0);
    auto visit = [tabs, index] {
      QTest::mouseClick(tabs->window()->findChildren<QToolButton *>("dockButton").at(index), Qt::LeftButton);
    };
    visit();
    QTRY_VERIFY(page->isVisible());
    AssistantUi ui{page};
    QTRY_VERIFY(ui.ready() && ui.choose->isEnabled());
    QCOMPARE(ui.picker->currentData().toString(),
             root + "/game/instances/Solo");
    QCOMPARE(ui.sessions->text(), english ? "Conversations" : "会话");
    if (qEnvironmentVariable("ZML_TEST_PHASE") == "create") {
      QCOMPARE(ui.choose->text(), english ? "Select model  ▾" : "选择模型  ▾");
      ui.choose->click();
      QTRY_VERIFY(settings->isVisible() &&
                  settings->currentPageKey() == "assistant");
      auto *url = settings->findChild<QLineEdit *>("assistantBaseUrl");
      auto *stream = settings->findChild<QCheckBox *>("assistantStream");
      auto *models = settings->findChild<QComboBox *>("assistantModelCombo");
      auto *save = settings->findChild<QPushButton *>("saveAssistantSettings");
      QVERIFY(url && stream && models && save);
      const auto port = qEnvironmentVariable("ZML_TEST_PORT").toUShort();
      QVERIFY(port);
      url->setText(QString("http://127.0.0.1:%1/v1").arg(port));
      stream->setChecked(false);
      QTRY_COMPARE(models->count(), 2);
      models->setCurrentIndex(models->findText("test-model"));
      QVERIFY(save->isEnabled());
      window->resize(720, 480);
      auto *fields = settings->findChild<QScrollArea *>("assistantSettingsScroll");
      QVERIFY(fields && !fields->isAncestorOf(save));
      // 分类栏和当前页均会在窗口变窄后异步重排。先等待布局完成，再核对滚动前后的位置。
      QCoreApplication::processEvents();
      QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
      QTRY_VERIFY(fields->verticalScrollBar()->maximum() > 0);
      QTRY_COMPARE(fields->horizontalScrollBar()->maximum(), 0);
      const auto saveAt = save->mapTo(window, QPoint{});
      for (const int y : {fields->verticalScrollBar()->maximum(), 0}) {
        fields->verticalScrollBar()->setValue(y);
        QCoreApplication::processEvents();
        QCOMPARE(save->mapTo(window, QPoint{}), saveAt);
        QVERIFY(window->rect().contains(QRect(saveAt, save->size())));
      }
      window->resize(1280, 820);
      save->click();
      QVERIFY(confirmProfile(settings, true));
      QTRY_COMPARE(ui.choose->text(), "test-model  ▾");
      visit();
      QTRY_VERIFY(page->isVisible());
      auto dialog = ui.conversations();
      QVERIFY(dialog && dialog->isVisible());
      auto *days = dialog->findChild<QComboBox *>("chatSessionRetention");
      auto *drafts = dialog->findChild<QCheckBox *>("chatSessionDrafts");
      auto *apply = dialog->findChild<QPushButton *>("chatSessionApply");
      QVERIFY(days && drafts && apply);
      QCOMPARE(days->currentData().toInt(), 0);
      days->setCurrentIndex(days->findData(7));
      drafts->click();
      answerConversationDialog(true);
      apply->click();
      QVERIFY(!apply->isEnabled());
      dialog->reject();
      QTRY_VERIFY(!dialog);
      // Exercise the exact theme resources bundled with main() at high DPI.
      const auto capture = [&](const QString &step) {
        const auto output = qEnvironmentVariable("ZML_INTEGRATION_SCREENSHOTS");
        if (!output.isEmpty())
          ZML_VISUAL(window->grab().save(QDir(output).filePath(
              QString("entry-%1-%2.png").arg(english ? "en" : "zh", step))));
      };
      window->resize(720, 480);
      auto *outer = window->findChild<QScrollArea *>("workspace");
      auto *categories = page->findChild<QToolButton *>("approvalCategories");
      auto *scope = page->findChild<QLabel *>("assistantScope");
      auto *mode = page->findChild<QComboBox *>("approvalMode");
      QVERIFY(outer && categories && scope && mode);
      QTRY_COMPARE(categories->text(), english ? "Approvals" : "审批");
      QTRY_COMPARE(outer->horizontalScrollBar()->maximum(), 0);
      QCOMPARE(window->size(), QSize(720, 480));
      for (auto *control : QList<QWidget *>{scope, categories, mode, ui.fresh, ui.sessions,
                                            ui.picker, ui.choose, ui.send})
        QTRY_VERIFY2(inWindow(window, control), qPrintable(control->objectName()));
      capture("light");
      QVERIFY(!page->findChild<QToolButton *>("assistantScenarios"));
      for (const auto *name : {"instance_info", "search_mods", "log_summary",
                               "check_installation"})
        QVERIFY2(!page->findChild<QPushButton *>(name), name);
      ui.ask("first launch");
      QTRY_VERIFY(ui.view->toPlainText().endsWith("first answer"));
      QTRY_VERIFY(ui.sessions->isEnabled());
      QVERIFY(!ui.card());
      ui.ask("inspect failure");
      QTRY_VERIFY(ui.card());
      QCOMPARE(ui.badge("read"), english ? "Awaiting approval" : "等待批准");
      const auto style = window->styleSheet();
      darkPalette();
      QTRY_VERIFY(window->styleSheet() != style);
      QTRY_COMPARE(outer->horizontalScrollBar()->maximum(), 0);
      for (const auto *name : {"declineInstanceChange", "applyInstanceChange"}) {
        auto *control = ui.card()->findChild<QPushButton *>(name);
        QTRY_VERIFY2(inWindow(window, control) && control->isEnabled(), name);
      }
      capture("dark-approval");
      QVERIFY(ui.respond(true));
      QTRY_VERIFY(ui.sessions->isEnabled());
      QCOMPARE(ui.badge("read"), english ? "Succeeded" : "成功");
      auto *button = ui.row("read")->findChild<QToolButton *>("openToolDestination");
      QVERIFY(button && button->isVisible());
      QCOMPARE(button->text(), english ? "View instance" : "查看实例");
      QVERIFY(ui.view->toPlainText().endsWith("private reply"));
      capture("dark-result");
      ui.input->setPlainText("saved draft");
    } else if (qEnvironmentVariable("ZML_TEST_PHASE") == "reopen") {
      QCOMPARE(ui.choose->text(), "test-model  ▾");
      QCOMPARE(ui.input->toPlainText(), "saved draft");
      QVERIFY(ui.view->toPlainText().contains("first launch"));
      QVERIFY(ui.view->toPlainText().contains("first answer"));
      QVERIFY(ui.view->toPlainText().contains("inspect failure"));
      QVERIFY(ui.view->toPlainText().contains(
          english ? "[Omitted for privacy or length]"
                  : "〔因隐私或长度限制已省略〕"));
      QVERIFY(!ui.view->toPlainText().contains("private reply"));
      QVERIFY(!ui.card() && !ui.row("read"));
      ui.send->click();
      QTRY_VERIFY(ui.view->toPlainText().endsWith("second answer"));
      ui.ask("lost reply");
      QTRY_VERIFY(ui.sessions->isEnabled() && ui.input->toPlainText() == "lost reply");
      QVERIFY(ui.view->toPlainText().contains(english ? "next request" : "未加入上下文"));
      QVERIFY(!ui.card() && ui.send->isEnabled());
    } else {
      QCOMPARE(qEnvironmentVariable("ZML_TEST_PHASE"), "retry");
      QCOMPARE(ui.choose->text(), "test-model  ▾");
      QCOMPARE(ui.input->toPlainText(), "lost reply");
      QVERIFY(!ui.card() && ui.sessions->isEnabled() && ui.send->isEnabled());
      QVERIFY(ui.view->toPlainText().contains("second answer"));
      QVERIFY(!ui.view->toPlainText().contains("explicit retry"));
      ui.send->click();
      QTRY_VERIFY(ui.view->toPlainText().endsWith("explicit retry"));
    }
    QCOMPARE(QKeychain::fixture.reads, 0);
    QCOMPARE(QKeychain::fixture.writes, 0);
    QVERIFY(window->close());
  }
};

// This source is linked only by tests/assistant-entry. Fail before main() can
// construct an AppContext if the disposable test profile is missing.
static void driveLauncher() {
  const auto root = qEnvironmentVariable("ZML_TEST_HOME");
  if (root.isEmpty() || root != QDir::homePath() ||
      root + "/config" != qEnvironmentVariable("XDG_CONFIG_HOME") ||
      !QFileInfo::exists(root + "/.entry-test"))
    qFatal("Launch this test via CTest with a disposable profile");
  QTimer::singleShot(0, QCoreApplication::instance(), [] {
    QApplication::setQuitOnLastWindowClosed(false);
    LauncherEntryTest test;
    QCoreApplication::exit(QTest::qExec(&test, QStringList{"assistant-entry"}));
  });
}
Q_COREAPP_STARTUP_FUNCTION(driveLauncher)

#include "LauncherEntryTest.moc"
