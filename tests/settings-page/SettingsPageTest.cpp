#include "Gui/SettingsPage.hpp"
#include "Gui/MainWindow.hpp"
#include "Gui/TabManager.hpp"
#include "Gui/TopBar.hpp"
#include <QAccessible>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTest>

namespace {
using Mode = SettingsSection::SaveMode;
using Error = SettingsSection::Error;

// 两个独立的内存表单。测试程序只链接 Qt 和导航组件，不加载 AppContext。
class Draft final : public SettingsSection {
public:
  explicit Draft(QWidget *parent) : SettingsSection(Mode::Explicit, parent) {
    auto *layout = new QVBoxLayout(this);
    auto *label = new QLabel(tr("显示名称"), this);
    field = new QLineEdit(this);
    field->setAccessibleName(label->text());
    label->setBuddy(field);
    layout->addWidget(label);
    layout->addWidget(field);
    layout->addStretch();
    connect(this, &SettingsSection::stateChanged, this,
            [this] { field->setReadOnly(!canWrite()); });
    connect(this, &SettingsSection::refreshRequested, this, [this] {
      ++refreshes;
      field->setText(saved);
    });
    connect(field, &QLineEdit::textChanged, this, [this](const QString &s) {
      setState({.writable = true,
                .dirty = s != saved,
                .error = s.isEmpty() ? Error::Validation : Error::None});
    });
    connect(this, &SettingsSection::applyRequested, this, [this] {
      ++attempts;
      setState({.writable = true, .dirty = true, .busy = true});
    });
    connect(this, &SettingsSection::discardRequested, this, [this] {
      ++discards;
      const QSignalBlocker blocker(field);
      field->setText(saved);
      setState({.writable = state().writable});
    });
    setState({.writable = true});
  }

  void finish(bool success) {
    if (success)
      saved = field->text();
    setState({.writable = true,
              .dirty = !success,
              .error = success ? Error::None : Error::Save});
  }

  QString saved = "Local";
  QLineEdit *field;
  int refreshes = 0, attempts = 0, discards = 0;
};

class Toggle final : public SettingsSection {
public:
  explicit Toggle(QWidget *parent) : SettingsSection(Mode::Immediate, parent) {
    auto *layout = new QVBoxLayout(this);
    toggle = new QCheckBox(tr("显示通知"), this);
    layout->addWidget(toggle);
    layout->addStretch();
    connect(this, &SettingsSection::refreshRequested, this, [this] {
      ++refreshes;
      toggle->setChecked(saved);
    });
    connect(toggle, &QCheckBox::clicked, this, [this](bool checked) {
      if (!canWrite() || reject) {
        toggle->setChecked(saved);
        setState({.writable = state().writable, .error = Error::Save});
        return;
      }
      saved = checked;
      ++writes;
      setState({.writable = true});
    });
    setState({.writable = true});
  }

  QCheckBox *toggle;
  bool saved = false, reject = false;
  int writes = 0, refreshes = 0;
};

struct Pages {
  bool addTo(SettingsPage &page) {
    // 故意逆序注册。顺序、键和显示名称彼此独立。
    return page.registerPage(
               {"alerts", "通知与提醒",
                page.style()->standardIcon(QStyle::SP_MessageBoxInformation),
                20,
                [this](QWidget *parent) {
                  return toggle = new Toggle(parent);
                }}) &&
           page.registerPage(
               {"general", "常规",
                page.style()->standardIcon(QStyle::SP_DirHomeIcon), 10,
                [this](QWidget *parent) { return draft = new Draft(parent); }});
  }
  QPointer<Draft> draft;
  QPointer<Toggle> toggle;
};

struct SessionGuard final : QObject {
  int attempts = 0;
  bool eventFilter(QObject *, QEvent *event) override {
    if (event->type() != QEvent::Close)
      return false;
    ++attempts;
    event->ignore();
    return true;
  }
};

void preview(QWidget &window, const QString &name) {
  if (qEnvironmentVariableIsSet("ZML_SETTINGS_PREVIEW"))
    QVERIFY(window.grab().save(name + ".png"));
}
} // namespace

class SettingsPageTest final : public QObject {
  Q_OBJECT
private slots:
  void registrationAndLifetime();
  void selectionAndRefresh();
  void explicitSaveAndCancel();
  void managedStateAndFactoryFailure();
  void hostNavigationAndClose();
  void layoutAndPalette();
};

void SettingsPageTest::registrationAndLifetime() {
  Pages pages;
  {
    SettingsPage page;
    QVERIFY(page.currentPageKey().isEmpty());
    QVERIFY(!page.selectPage("missing"));
    QVERIFY(!page.registerPage({"empty", "空", {}, 0, {}}));
    const auto create = [](QWidget *parent) {
      return new SettingsSection(Mode::Managed, parent);
    };
    QVERIFY(!page.registerPage({"", "缺少键", {}, 0, create}));
    QVERIFY(!page.registerPage({" x ", "键不规范", {}, 0, create}));
    QVERIFY(!page.registerPage({"key", "  ", {}, 0, create}));
    QVERIFY(pages.addTo(page));
    QVERIFY(!page.registerPage({"alerts", "重复", {}, 5, create}));
    QVERIFY(page.registerPage({"third", "常规", {}, 20, create}));
    QCOMPARE(page.pageKeys(), QStringList({"general", "alerts", "third"}));
    QCOMPARE(page.currentPageKey(), "general");
    QVERIFY(!pages.draft && !pages.toggle);
    QVERIFY(page.selectPage("alerts"));
    QVERIFY(page.registerPage({"another", "更早", {}, 1, create}));
    QCOMPARE(page.currentPageKey(), "alerts");
    QVERIFY(!pages.draft && !pages.toggle);
    page.show();
    QTRY_VERIFY(pages.toggle);
    QCOMPARE(pages.toggle->refreshes, 1);
    QVERIFY(!pages.draft);
    const auto original = pages.toggle;
    QVERIFY(page.selectPage("general"));
    QVERIFY(pages.draft && pages.draft->isVisible());
    QVERIFY(page.selectPage("alerts"));
    QCOMPARE(pages.toggle, original);
    QVERIFY(!page.selectPage("unknown"));
    QCOMPARE(page.currentPageKey(), "alerts");
    QVERIFY(page.registerPage({"first", "新增", {}, 0, create}));
    QCOMPARE(page.pageKeys().first(), "first");
    QCOMPARE(page.currentPageKey(), "alerts");
    QCOMPARE(pages.toggle->refreshes, 2);
  }
  QVERIFY(!pages.draft && !pages.toggle);
}

void SettingsPageTest::selectionAndRefresh() {
  Pages pages;
  SettingsPage page;
  QVERIFY(pages.addTo(page));
  page.resize(960, 580);
  page.show();
  auto *nav = page.findChild<QListWidget *>("settingsNavigation");
  QVERIFY(nav);
  QTRY_VERIFY(pages.draft && pages.draft->isVisible());
  QVERIFY(!pages.toggle);
  auto *accessible = QAccessible::queryAccessibleInterface(nav);
  QVERIFY(accessible);
  QCOMPARE(accessible->text(QAccessible::Name), "设置分类");
  QVERIFY(!nav->item(0)->icon().isNull());
  QCOMPARE(nav->item(0)->data(Qt::AccessibleTextRole).toString(), "常规");
  QCOMPARE(pages.draft->accessibleName(), "常规");
  QSignalSpy changed(&page, &SettingsPage::currentPageChanged);
  nav->setFocus();
  QTRY_VERIFY(nav->hasFocus());
  for (int i = 0; i < 6 && !pages.draft->field->hasFocus(); ++i)
    QTest::keyClick(QApplication::focusWidget(), Qt::Key_Tab);
  QVERIFY(pages.draft->field->hasFocus());
  nav->setFocus();
  QTest::keyClick(nav, Qt::Key_Down);
  QCOMPARE(page.currentPageKey(), "alerts");
  QCOMPARE(changed.count(), 1);
  QCOMPARE(changed.first().first().toString(), "alerts");
  QVERIFY(pages.toggle && pages.toggle->isVisible());
  QVERIFY(!pages.draft->isVisible());
  QVERIFY(page.findChild<QPushButton *>("settingsApply")->isHidden());
  auto *box = pages.toggle->toggle;
  box->click();
  QVERIFY(pages.toggle->saved);
  QCOMPARE(pages.toggle->writes, 1);
  pages.toggle->reject = true;
  box->click();
  QVERIFY(box->isChecked());
  QCOMPARE(pages.toggle->writes, 1);
  QVERIFY(nav->item(1)
              ->data(Qt::AccessibleDescriptionRole)
              .toString()
              .contains("保存失败"));
  QVERIFY(page.pendingPageKeys().isEmpty());
  QTest::mouseClick(nav->viewport(), Qt::LeftButton, Qt::NoModifier,
                    nav->visualItemRect(nav->item(0)).center());
  QCOMPARE(page.currentPageKey(), "general");
  QCOMPARE(pages.draft->refreshes, 2);
  pages.draft->saved = "External";
  page.refreshCurrentPage();
  QCOMPARE(pages.draft->field->text(), "External");
  QTest::keyClick(nav, Qt::Key_End);
  QCOMPARE(page.currentPageKey(), "alerts");
  QCOMPARE(pages.toggle->writes, 1);
  QTest::keyClick(nav, Qt::Key_Home);
  QCOMPARE(page.currentPageKey(), "general");
  QTest::mouseClick(nav->viewport(), Qt::LeftButton, Qt::ControlModifier,
                    nav->visualItemRect(nav->currentItem()).center());
  QVERIFY(nav->currentItem()->isSelected());
  QTest::mouseClick(nav->viewport(), Qt::LeftButton, Qt::NoModifier,
                    nav->viewport()->rect().bottomLeft() + QPoint(8, -8));
  QCOMPARE(page.currentPageKey(), "general");
  QVERIFY(nav->currentItem()->isSelected());
  QCOMPARE(changed.count(), 4);
  QTest::keyClick(nav, Qt::Key_Down, Qt::ControlModifier);
  QCOMPARE(page.currentPageKey(), "alerts");
  QVERIFY(nav->currentItem()->isSelected());
  QCOMPARE(nav->selectedItems().size(), 1);
}

void SettingsPageTest::explicitSaveAndCancel() {
  Pages pages;
  SettingsPage page;
  QVERIFY(pages.addTo(page));
  page.show();
  auto *apply = page.findChild<QPushButton *>("settingsApply");
  auto *discard = page.findChild<QPushButton *>("settingsDiscard");
  auto *status = page.findChild<QLabel *>("settingsStatus");
  QVERIFY(apply && discard && status && pages.draft);
  auto &draft = *pages.draft;
  QVERIFY(!apply->isEnabled() && !discard->isEnabled());
  draft.field->clear();
  QVERIFY(status->text().contains("请检查输入"));
  QVERIFY(!apply->isEnabled() && discard->isEnabled());
  QTest::keyClicks(draft.field, "First");
  QVERIFY(status->text().contains("未保存"));
  QVERIFY(apply->isEnabled() && discard->isEnabled());
  QCOMPARE(page.pendingPageKeys(), QStringList({"general"}));
  QVERIFY(page.selectPage("alerts"));
  pages.toggle->toggle->click();
  pages.toggle->setState({.writable = true, .busy = true});
  QCOMPARE(page.pendingPageKeys(), QStringList({"general", "alerts"}));
  QVERIFY(!page.close());
  QCOMPARE(page.currentPageKey(), "alerts");
  pages.toggle->setState({.writable = true});
  QVERIFY(!page.close());
  QCOMPARE(page.currentPageKey(), "general");
  QVERIFY(page.selectPage("general"));
  page.refreshCurrentPage();
  QCOMPARE(draft.field->text(), "First");
  QCOMPARE(draft.refreshes, 1);
  QCOMPARE(draft.attempts, 0);
  QCOMPARE(draft.discards, 0);
  draft.setState({.writable = false, .dirty = true});
  QVERIFY(status->text().contains("只读"));
  QVERIFY(draft.field->isReadOnly());
  QVERIFY(!apply->isEnabled() && discard->isEnabled());
  apply->click();
  QCOMPARE(draft.attempts, 0);
  QTest::mouseClick(discard, Qt::LeftButton);
  QCOMPARE(draft.discards, 1);
  QCOMPARE(draft.field->text(), "Local");
  QVERIFY(!draft.canWrite());
  QVERIFY(pages.toggle->saved);
  QVERIFY(page.pendingPageKeys().isEmpty());

  draft.setState({.writable = true, .error = Error::Load});
  QVERIFY(!draft.canWrite());
  QVERIFY(status->text().contains("读取失败"));
  draft.setState({.writable = true});
  draft.field->setText("Second");
  QTest::mouseClick(apply, Qt::LeftButton);
  QCOMPARE(draft.attempts, 1);
  QVERIFY(status->text().contains("处理中"));
  QVERIFY(!apply->isEnabled() && !discard->isEnabled());
  apply->click();
  discard->click();
  QCOMPARE(draft.attempts, 1);
  QCOMPARE(draft.discards, 1);
  QVERIFY(!page.close());
  QVERIFY(page.isVisible());
  QVERIFY(page.selectPage("alerts"));
  draft.finish(false);
  QVERIFY(!status->text().contains("保存失败"));
  QVERIFY(page.selectPage("general"));
  QVERIFY(status->text().contains("保存失败"));
  QCOMPARE(draft.field->text(), "Second");
  QCOMPARE(draft.saved, "Local");
  QVERIFY(apply->isEnabled() && discard->isEnabled());
  apply->setFocus();
  QTest::keyClick(apply, Qt::Key_Space);
  QCOMPARE(draft.attempts, 2);
  draft.finish(true);
  QCOMPARE(draft.saved, "Second");
  QVERIFY(page.pendingPageKeys().isEmpty());
  QVERIFY(!status->text().contains("未保存"));
  QVERIFY(!status->text().contains("关闭"));
  QVERIFY(page.close());
}

void SettingsPageTest::managedStateAndFactoryFailure() {
  SettingsPage page;
  page.show();
  QVERIFY(page.pageKeys().isEmpty());
  QVERIFY(page.pendingPageKeys().isEmpty());
  int requests = 0;
  SettingsSection *managed = nullptr;
  QVERIFY(page.registerPage(
      {"service", "服务", {}, 0, [&](QWidget *parent) -> SettingsSection * {
         if (++requests == 1)
           return nullptr;
         return managed = new SettingsSection(Mode::Managed, parent);
       }}));
  QCOMPARE(requests, 1);
  auto *stack = page.findChild<QStackedWidget *>("settingsContent");
  QVERIFY(stack && qobject_cast<QLabel *>(stack->currentWidget()));
  QVERIFY(
      qobject_cast<QLabel *>(stack->currentWidget())->text().contains("无法"));
  auto *retry = page.findChild<QPushButton *>("settingsRetry");
  QVERIFY(retry && retry->isVisible());
  QTest::mouseClick(retry, Qt::LeftButton);
  QVERIFY(managed && managed->isVisible() && retry->isHidden());
  QCOMPARE(requests, 2);
  QVERIFY(!managed->canWrite());
  auto *status = page.findChild<QLabel *>("settingsStatus");
  QVERIFY(status && status->text().contains("只读"));
  QVERIFY(page.findChild<QPushButton *>("settingsApply")->isHidden());
  QVERIFY(page.findChild<QPushButton *>("settingsDiscard")->isHidden());
  managed->setState({.writable = true, .busy = true});
  QVERIFY(!managed->canWrite());
  QVERIFY(!page.close());
  QSignalSpy refresh(managed, &SettingsSection::refreshRequested);
  page.refreshCurrentPage();
  QCOMPARE(refresh.count(), 0);
  managed->setState(
      {.writable = true, .dirty = true, .error = Error::Operation});
  QVERIFY(status->text().contains("操作失败"));
  QVERIFY(!page.close());
  managed->setState({.writable = true});
  QVERIFY(managed->canWrite());
  QVERIFY(page.close());
}

void SettingsPageTest::hostNavigationAndClose() {
  Pages pages;
  SessionGuard other;
  TabManager tabs;
  tabs.createTab("首页", new QWidget);
  auto *settings = new SettingsPage;
  QVERIFY(pages.addTo(*settings));
  tabs.createTab("设置", settings);
  connect(settings, &SettingsPage::closeBlocked, settings,
          [&tabs, settings] { tabs.selectTab(settings); });
  MainWindow host(tabs);
  host.installEventFilter(&other);
  host.show();
  host.activateWindow();
  QTRY_VERIFY(host.isActiveWindow());
  const auto bars = host.findChildren<QTabBar *>();
  QCOMPARE(bars.size(), 1);
  auto *top = bars.first();
  QCOMPARE(top->objectName(), "launcherTabs");
  QCOMPARE(top->count(), 2);
  QVERIFY(!pages.draft && !pages.toggle);
  QTest::keyClick(&host, Qt::Key_2, Qt::ControlModifier);
  QTRY_VERIFY(settings->isVisible() && pages.draft);
  QCOMPARE(top->currentIndex(), 1);
  pages.draft->field->setText("Unsaved");
  QVERIFY(settings->selectPage("alerts"));
  QTest::mouseClick(top, Qt::LeftButton, Qt::NoModifier,
                    top->tabRect(0).center());
  QVERIFY(!settings->isVisible());
  QCOMPARE(pages.draft->attempts, 0);
  QSignalSpy blocked(settings, &SettingsPage::closeBlocked);
  auto *bar = host.findChild<TopBar *>();
  QVERIFY(bar);
  QToolButton *close = nullptr, *minimize = nullptr;
  for (auto *button : bar->findChildren<QToolButton *>()) {
    if (button->accessibleName() == "关闭")
      close = button;
    if (button->accessibleName() == "最小化")
      minimize = button;
  }
  QVERIFY(close && minimize);
  // offscreen 不提供系统拖动，走 TopBar 既有的手动回退路径。
  if (QApplication::platformName() == "offscreen") {
    const auto previous = host.pos();
    const auto start = bar->rect().center();
    QTest::mousePress(bar, Qt::LeftButton, Qt::NoModifier, start);
    QTest::mouseMove(bar, start + QPoint(24, 8));
    QTest::mouseRelease(bar, Qt::LeftButton, Qt::NoModifier, start);
    QVERIFY(host.pos() != previous);
  }
  QTest::mouseClick(close, Qt::LeftButton);
  QCOMPARE(blocked.count(), 1);
  QCOMPARE(blocked.first().first().toString(), "general");
  QCOMPARE(other.attempts, 0);
  QVERIFY(host.isVisible() && settings->isVisible());
  QCOMPARE(top->currentIndex(), 1);
  QCOMPARE(settings->currentPageKey(), "general");
  QCOMPARE(pages.draft->field->text(), "Unsaved");
  QCOMPARE(pages.draft->refreshes, 1);
  QCOMPARE(pages.draft->attempts, 0);
  QCOMPARE(pages.draft->discards, 0);
  QVERIFY(
      settings->findChild<QLabel *>("settingsStatus")->text().contains("关闭"));
  QTest::mouseClick(settings->findChild<QPushButton *>("settingsDiscard"),
                    Qt::LeftButton);
  QCOMPARE(pages.draft->discards, 1);
  QVERIFY(!host.close());
  QCOMPARE(other.attempts, 1);
  host.removeEventFilter(&other);
  QTest::mouseClick(minimize, Qt::LeftButton);
  QTRY_VERIFY(host.isMinimized());
  host.showNormal();
  QTRY_VERIFY(!host.isMinimized());
  QTest::mouseClick(close, Qt::LeftButton);
  QVERIFY(!host.isVisible());
}

void SettingsPageTest::layoutAndPalette() {
  const auto initial = QApplication::palette();
  const auto restore = qScopeGuard([&] { QApplication::setPalette(initial); });
  QApplication::setPalette(QApplication::style()->standardPalette());
  Pages pages;
  TabManager tabs;
  auto *settings = new SettingsPage;
  QVERIFY(pages.addTo(*settings));
  // 额外注册仅有标题的惰性条目，检查完整分类列表和长标题在窄窗下的表现。
  int extras = 0;
  const auto mock = [&](QString title, QStyle::StandardPixmap icon) {
    const auto key = QStringLiteral("extra-%1").arg(++extras);
    return settings->registerPage(
        {key, title, settings->style()->standardIcon(icon), 30,
         [](QWidget *parent) {
           return new SettingsSection(Mode::Managed, parent);
         }});
  };
  QVERIFY(mock("Java 运行时", QStyle::SP_ComputerIcon));
  QVERIFY(mock("下载与网络", QStyle::SP_DialogSaveButton));
  QVERIFY(mock("AI 助手", QStyle::SP_FileDialogContentsView));
  QVERIFY(mock("云存储", QStyle::SP_DriveNetIcon));
  QVERIFY(mock("存储与备份", QStyle::SP_DriveHDIcon));
  QVERIFY(mock("启动器更新", QStyle::SP_BrowserReload));
  for (const auto *title : {"首页", "实例管理", "GraalVM", "下载中心",
                            "资源下载", "助手"})
    tabs.createTab(title, new QWidget);
  tabs.createTab("设置", settings);
  MainWindow host(tabs);
  host.resize(1200, 800);
  host.show();
  tabs.selectTab(settings);
  auto *nav = settings->findChild<QListWidget *>("settingsNavigation");
  auto *stack = settings->findChild<QStackedWidget *>("settingsContent");
  QVERIFY(nav && stack);
  QVERIFY(QTest::qWaitForWindowExposed(&host));
  QTRY_VERIFY(pages.draft && pages.draft->isVisible());
  QTRY_VERIFY(settings->width() > 900);
  QCOMPARE(settings->findChildren<SettingsSection *>().size(), 1);
  QVERIFY(host.styleSheet().contains("QListView"));
  const auto sheet = host.styleSheet();
  const int wide = nav->width();
  bool ok = false;
  const auto scale = qEnvironmentVariable("QT_SCALE_FACTOR").toDouble(&ok);
  if (ok)
    QCOMPARE(host.devicePixelRatioF(), scale);
  QTRY_VERIFY(nav->mapTo(settings, QPoint{}).x() + wide <
              stack->mapTo(settings, QPoint{}).x());
  QVERIFY(stack->currentWidget()->isAncestorOf(pages.draft));
  QCoreApplication::processEvents();
  preview(host, "wide");
  host.resize(720, 480);
  QTRY_VERIFY(nav->width() < wide);
  auto *top = host.findChild<QTabBar *>("launcherTabs");
  QVERIFY(top && top->count() == 7);
  QCOMPARE(top->currentIndex(), 6);
  QTRY_VERIFY(top->rect().contains(top->tabRect(6).center()));
  QTRY_VERIFY(nav->geometry().right() < stack->mapTo(settings, QPoint{}).x());
  auto *outer = qobject_cast<QScrollArea *>(host.layout()->itemAt(1)->widget());
  QVERIFY(outer);
  QTRY_COMPARE(outer->horizontalScrollBar()->maximum(), 0);
  QCOMPARE(outer->verticalScrollBar()->maximum(), 0);
  QVERIFY(nav->width() >= 100);
  QVERIFY(stack->width() > nav->width() * 2);
  QVERIFY(nav->item(1)->toolTip().contains("通知与提醒"));
  auto *button = settings->findChild<QPushButton *>("settingsApply");
  QVERIFY(button->isVisible() &&
          host.rect().contains(button->mapTo(&host, button->rect().center())));
  pages.draft->field->setText("Demo");
  QCoreApplication::processEvents();
  preview(host, "narrow");
  QPalette dark = initial;
  dark.setColor(QPalette::Window, QColor("#25272b"));
  dark.setColor(QPalette::Button, QColor("#25272b"));
  dark.setColor(QPalette::Base, QColor("#191b1e"));
  dark.setColor(QPalette::Text, QColor("#f1f3f7"));
  dark.setColor(QPalette::WindowText, QColor("#f1f3f7"));
  dark.setColor(QPalette::ButtonText, QColor("#f1f3f7"));
  QApplication::setPalette(dark);
  QTRY_VERIFY(host.styleSheet() != sheet);
  QTRY_COMPARE(nav->palette().base().color(), dark.base().color());
  QCOMPARE(pages.draft->field->text(), "Demo");
  QCoreApplication::processEvents();
  preview(host, "dark");
  pages.draft->setMinimumSize(1250, 900);
  auto *area = qobject_cast<QScrollArea *>(stack->currentWidget());
  QVERIFY(area);
  QTRY_VERIFY(area->verticalScrollBar()->maximum() > 0);
  QVERIFY(area->horizontalScrollBar()->maximum() > 0);
  area->verticalScrollBar()->setValue(100);
  QVERIFY(settings->selectPage("alerts"));
  QTRY_COMPARE(outer->horizontalScrollBar()->maximum(), 0);
  QVERIFY(settings->selectPage("general"));
  QCOMPARE(area->verticalScrollBar()->value(), 100);
  QCOMPARE(pages.draft->field->text(), "Demo");
  QVERIFY(mock(QString(150, 'W'), QStyle::SP_DirIcon));
  QTest::keyClick(nav, Qt::Key_End);
  QTRY_COMPARE(settings->currentPageKey(), QStringLiteral("extra-7"));
  QTRY_COMPARE(outer->horizontalScrollBar()->maximum(), 0);
  QVERIFY(
      nav->viewport()->rect().intersects(nav->visualItemRect(nav->item(8))));
  host.resize(1200, 800);
  QTRY_COMPARE(nav->width(), wide);
}

int main(int argc, char **argv) {
  QTemporaryDir home;
  if (!home.isValid())
    return 1;
  for (const auto *var :
       {"HOME", "XDG_CONFIG_HOME", "XDG_CACHE_HOME", "XDG_DATA_HOME"})
    qputenv(var, home.path().toUtf8());
  QStandardPaths::setTestModeEnabled(true);
  QApplication app(argc, argv);
  app.setQuitOnLastWindowClosed(false);
  SettingsPageTest test;
  return QTest::qExec(&test, argc, argv);
}

#include "SettingsPageTest.moc"
