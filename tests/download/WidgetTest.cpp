#include "Download/AriaManager.hpp"
#include "Fixtures.hpp"
#include "Gui/DownloadCenterWidget.hpp"
#include "Gui/DownloadListWidget.hpp"
#include "Gui/DownloadTaskWidget.hpp"
#include "Gui/MainWindow.hpp"
#include "Gui/TabManager.hpp"

#include <QMessageBox>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>
#include <memory>

using State = DownloadTask::State;
using Category = DownloadTask::Category;

namespace {
void answer(QWidget *parent, const char *name,
            QMessageBox::StandardButton choice) {
  auto *box = parent->findChild<QMessageBox *>(name);
  QVERIFY(box);
  QVERIFY(box->isVisible());
  QCOMPARE(box->defaultButton(), box->button(QMessageBox::No));
  QTest::mouseClick(box->button(choice), Qt::LeftButton);
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

void saveShot(QWidget &widget, const QString &name) {
  const auto location = qEnvironmentVariable("ZML_DOWNLOAD_TEST_SHOTS");
  if (!location.isEmpty()) {
    QCoreApplication::processEvents();
    QVERIFY(widget.grab().save(QDir(location).filePath(name + ".png")));
  }
}
} // namespace

class WidgetTest : public QObject {
  Q_OBJECT
private slots:
  void registryAndFilters() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    FakeDownloads manager;
    auto a = manager.downloadFor(
        Category::Java,
        {"https://user:pass@git.test/file?token=private",
         "https://mirror.test/file?token=private", "https://mirror.test/other"},
        dir.path(), "runtime.zip", "Temurin 21");
    manager.updateTask(a, State::Active, 300, 400, {}, 1024);
    DownloadCenterWidget center(manager);
    center.resize(850, 700);
    center.show();
    auto *list = center.list();
    QCOMPARE(list->taskCount(), 1);
    auto *card = list->widgetForTask(a);
    QVERIFY(card);
    QCOMPARE(card->findChild<QLabel *>("downloadTaskTitle")->text(),
             "Temurin 21");
    QCOMPARE(card->findChild<QProgressBar *>("downloadTaskProgress")->value(),
             750);
    QVERIFY(card->findChild<QLabel *>("downloadTaskSource")
                ->text()
                .contains("git.test"));
    QVERIFY(
        card->findChild<QLabel *>("downloadTaskSize")->text().contains("/s"));
    for (auto *label : card->findChildren<QLabel *>()) {
      QVERIFY(!label->text().contains("private"));
      QVERIFY(!label->text().contains("pass"));
      QVERIFY(!label->toolTip().contains("private"));
    }
    auto *progress =
        center.findChild<QProgressBar *>("downloadOverallProgress");
    QCOMPARE(progress->value(), 750);
    auto *summary = center.findChild<QLabel *>("downloadSummary");
    QVERIFY(summary);
    QCOMPARE(summary->text(), QStringLiteral("下载中 1"));
    auto b = manager.downloadFor(Category::Mod, {"https://cdn.test/a.jar"},
                                 dir.path(), "a.jar");
    manager.updateTask(b, State::Active, 70, 0, {}, 12);
    QCOMPARE(progress->maximum(), 0);
    QVERIFY(center.findChild<QLabel *>("downloadTotals")
                ->text()
                .contains("大小未知"));
    QCOMPARE(list->visibleTaskCount(), 2);
    auto *search = center.findChild<QLineEdit *>("downloadSearch");
    search->setText("GIT.TEST");
    QCOMPARE(list->visibleTaskCount(), 1);
    QVERIFY(card->isVisible());
    search->setText("MIRROR.TEST");
    QCOMPARE(list->visibleTaskCount(), 1);
    QCOMPARE(a->sourceHosts(), QStringList({"git.test", "mirror.test"}));
    QVERIFY(card->findChild<QLabel *>("downloadTaskSource")
                ->toolTip()
                .contains("mirror.test"));
    search->setText("missing");
    QCOMPARE(list->visibleTaskCount(), 0);
    QVERIFY(center.findChild<QLabel *>("downloadEmpty")->isVisible());
    search->clear();
    auto *category = center.findChild<QComboBox *>("downloadCategoryFilter");
    category->setCurrentIndex(category->findData(int(Category::Java)));
    QCOMPARE(list->visibleTaskCount(), 1);
    category->setCurrentIndex(0);
    auto *status = center.findChild<QComboBox *>("downloadStateFilter");
    status->setCurrentText("已暂停");
    QCOMPARE(list->visibleTaskCount(), 0);
    center.findChild<QPushButton *>("downloadPauseAll")->click();
    QCOMPARE(list->visibleTaskCount(), 2);
    QCOMPARE(a->state(), State::Paused);
    QCOMPARE(b->state(), State::Paused);
    center.findChild<QPushButton *>("downloadResumeAll")->click();
    QCOMPARE(list->visibleTaskCount(), 0);
    status->setCurrentIndex(0);
    manager.updateTask(b, State::Failed, 70, 0, "fixture");
    manager.updateTask(a, State::Complete, 400, 400);
    QCOMPARE(list->visibleTaskCount(), 2);
    QVERIFY(list->widgetForTask(b)
                ->findChild<QLabel *>("downloadTaskError")
                ->text()
                .contains("fixture"));
    QVERIFY(!list->widgetForTask(b)
                 ->findChild<QPushButton *>("downloadRetry")
                 ->isVisible());
    auto c = manager.download({}, dir.path(), "pending");
    center.findChild<QPushButton *>("downloadClearFinished")->click();
    QCOMPARE(list->taskCount(), 1);
    QCOMPARE(manager.tasks(), QList<DownloadTaskPtr>{c});
  }

  void confirmationAndLateSignals() {
    FakeDownloads manager;
    DownloadCenterWidget center(manager);
    center.show();
    auto a = manager.download({}, ".", "a");
    auto *card = center.list()->widgetForTask(a);
    auto *toggle = card->findChild<QPushButton *>("downloadToggle");
    QTest::mouseClick(toggle, Qt::LeftButton);
    QCOMPARE(a->state(), State::Paused);
    QTest::mouseClick(toggle, Qt::LeftButton);
    QCOMPARE(a->state(), State::Active);
    manager.reject = true;
    toggle->click();
    QCOMPARE(a->state(), State::Active);
    QVERIFY(card->findChild<QLabel *>("downloadTaskError")->isVisible());
    manager.reject = false;
    auto *cancel = card->findChild<QPushButton *>("downloadCancel");
    cancel->click();
    answer(card, "downloadCancelConfirmation", QMessageBox::No);
    QCOMPARE(a->state(), State::Active);
    cancel->click();
    answer(card, "downloadCancelConfirmation", QMessageBox::Yes);
    QCOMPARE(a->state(), State::Removed);
    manager.updateTask(a, State::Complete, 100, 100);
    QCOMPARE(a->state(), State::Removed);
    card->findChild<QPushButton *>("downloadRetry")->click();
    QCOMPARE(manager.tasks().size(), 2);
    auto second = manager.tasks().last();
    QCOMPARE(second->attempt(), 2);
    center.findChild<QPushButton *>("downloadCancelAll")->click();
    auto late = manager.download({}, ".", "late");
    answer(&center, "downloadCancelAllConfirmation", QMessageBox::Yes);
    QCOMPARE(second->state(), State::Removed);
    QCOMPARE(late->state(), State::Waiting);
  }

  void homeAndServiceLifetime() {
    auto manager = std::make_unique<FakeDownloads>();
    DownloadListWidget home(manager.get());
    auto a = manager->download({}, ".", "file");
    QCOMPARE(home.taskCount(), 0);
    home.addTask(a);
    home.addTask(a);
    QCOMPARE(home.taskCount(), 1);
    home.removeTask(a);
    manager->updateTask(a, State::Active, 10, 30);
    QCOMPARE(home.taskCount(), 0);
    home.addTask(a);
    auto b = manager->download({}, ".", "failed");
    home.addTask(b);
    manager->updateTask(b, State::Failed, 0, 0, "error");
    manager->updateTask(a, State::Complete, 30, 30);
    QCOMPARE(home.taskCount(), 1);
    QVERIFY(home.widgetForTask(b));
    auto c = manager->download({}, ".", "pending");
    DownloadCenterWidget center(*manager);
    center.show();
    home.clear();
    QCOMPARE(c->state(), State::Waiting);
    manager.reset();
    QCOMPARE(c->state(), State::Removed);
    QVERIFY(center.findChild<QLabel *>("downloadNotice")->isVisible());
    QVERIFY(!center.findChild<QPushButton *>("downloadPauseAll")->isEnabled());
    QVERIFY(!center.list()
                 ->widgetForTask(c)
                 ->findChild<QPushButton *>("downloadCancel")
                 ->isVisible());
  }

  void topTab() {
    FakeDownloads manager;
    TabManager tabs;
    auto *home = new QWidget;
    tabs.createTab("首页", home);
    auto *center = new DownloadCenterWidget(manager);
    tabs.createTab("下载中心", center);
    MainWindow window(tabs);
    window.resize(1000, 740);
    window.show();
    auto *bar = window.findChild<QTabBar *>("launcherTabs");
    QVERIFY(bar);
    QVERIFY(home->isVisible());
    QTest::mouseClick(bar, Qt::LeftButton, Qt::NoModifier,
                      bar->tabRect(1).center());
    QTRY_VERIFY(center->isVisible());
    QCOMPARE(center->list()->taskCount(), 0);
    saveShot(window, "empty");
    auto a = manager.downloadFor(Category::Resource,
                                 {"https://cdn.example.org/archive.zip"}, ".",
                                 "高清资源包.zip");
    manager.updateTask(a, State::Paused, 12000, 30000);
    auto b = manager.downloadFor(
        Category::Java, {"https://api.example.org/runtime"}, ".", "Temurin 21");
    manager.updateTask(b, State::Active, 36 * 1024 * 1024, 80 * 1024 * 1024, {},
                       2097152);
    saveShot(window, "active");
    window.resize(720, 480);
    QTRY_VERIFY(center->list()->widgetForTask(b)->isVisible());
    saveShot(window, "small");
    QTest::mouseClick(bar, Qt::LeftButton, Qt::NoModifier,
                      bar->tabRect(0).center());
    QVERIFY(!center->isVisible());
    manager.updateTask(b, State::Failed, 2, 12, "连接超时");
    tabs.selectTab(center);
    QVERIFY(center->isVisible());
    QVERIFY(center->list()
                ->widgetForTask(b)
                ->findChild<QLabel *>("downloadTaskError")
                ->isVisible());
    auto *top = window.findChild<TopBar *>();
    QVERIFY(top);
    QTest::mousePress(top, Qt::LeftButton, Qt::NoModifier, QPoint(10, 5));
    QTest::mouseMove(top, QPoint(24, 16));
    QTest::mouseRelease(top, Qt::LeftButton, Qt::NoModifier, QPoint(24, 16));
    for (auto *button : top->findChildren<QToolButton *>()) {
      if (button->toolTip() == "最小化") {
        button->click();
        QTRY_VERIFY(window.isMinimized());
        window.showNormal();
      }
      if (button->toolTip() == "关闭")
        button->click();
    }
    QTRY_VERIFY(!window.isVisible());
    QCOMPARE(a->state(), State::Paused);
  }

  void sharedAriaControls() {
    if (AriaInstaller::executablePath().isEmpty())
      QSKIP("requires preinstalled aria2c");
    QTemporaryDir dir;
    HttpFixture server;
    QVERIFY(dir.isValid());
    QVERIFY(server.listen(QHostAddress::LocalHost));
    AriaManager manager;
    DownloadCenterWidget view(manager);
    view.resize(900, 700);
    view.show();
    auto *center = &view;
    QCOMPARE(center->list()->taskCount(), 0);
    QVERIFY(!manager.isReady());
    center->findChild<QSpinBox *>("downloadConcurrency")->setValue(1);
    QCOMPARE(manager.concurrency(), 1);
    auto task = manager.downloadFor(Category::Java, {server.url("slow")},
                                    dir.path(), "runtime.zip");
    auto *card = center->list()->widgetForTask(task);
    QVERIFY(card);
    QTRY_COMPARE_WITH_TIMEOUT(task->state(), State::Active, 8000);
    auto *toggle = card->findChild<QPushButton *>("downloadToggle");
    QTest::mouseClick(toggle, Qt::LeftButton);
    QTRY_COMPARE_WITH_TIMEOUT(task->state(), State::Paused, 4000);
    QVERIFY(!QFileInfo::exists(dir.filePath("runtime.zip")));
    QTest::mouseClick(toggle, Qt::LeftButton);
    QTRY_COMPARE_WITH_TIMEOUT(task->state(), State::Active, 4000);
    QTest::mouseClick(card->findChild<QPushButton *>("downloadCancel"),
                      Qt::LeftButton);
    answer(card, "downloadCancelConfirmation", QMessageBox::Yes);
    QTRY_COMPARE_WITH_TIMEOUT(task->state(), State::Removed, 4000);
    QVERIFY(!QFileInfo::exists(dir.filePath("runtime.zip")));
    auto retry = manager.downloadFor(Category::Game, {server.url("recover")},
                                     dir.path(), "client.jar");
    QTRY_COMPARE_WITH_TIMEOUT(retry->state(), State::Retryable, 5000);
    auto *retryCard = center->list()->widgetForTask(retry);
    saveShot(view, "retry");
    server.recovered = true;
    QTest::mouseClick(retryCard->findChild<QPushButton *>("downloadRetry"),
                      Qt::LeftButton);
    QTRY_COMPARE_WITH_TIMEOUT(retry->state(), State::Complete, 5000);
    QCOMPARE(center->list()->taskCount(), 2);
    QCOMPARE(retry->attempt(), 2);
    QCOMPARE(QFileInfo(dir.filePath("client.jar")).size(), server.quick.size());
  }
};

QTEST_MAIN(WidgetTest)
#include "WidgetTest.moc"
