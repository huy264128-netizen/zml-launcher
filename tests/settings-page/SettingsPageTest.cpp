#include "../FieldFill.hpp"
#include "Gui/SettingsPage.hpp"
#include "../VisualCheck.hpp"
#include "Gui/LauncherStyle.hpp"
#include "Gui/MainWindow.hpp"
#include "Gui/TabManager.hpp"
#include "Gui/TopBar.hpp"
#include "../../src/Gui/LauncherIcon_p.hpp"
#include <QAccessible>
#include <QComboBox>
#include <QDialogButtonBox>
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
    ZML_VISUAL(window.grab().save(name + ".png"));
}

QDialog *closePrompt(QWidget &window) {
  for (auto *prompt : window.findChildren<QDialog *>("settingsClosePrompt"))
    if (prompt->isVisible())
      return prompt;
  return nullptr;
}

QString promptText(QDialog *prompt) {
  QStringList lines;
  for (auto *label : prompt->findChildren<QLabel *>())
    lines << label->text();
  return lines.join('\n');
}
} // namespace

class SettingsPageTest final : public QObject {
  Q_OBJECT
private slots:
  void registrationAndLifetime();
  void selectionAndRefresh();
  void explicitSaveAndCancel();
  void saveOnExit();
  void multiplePendingPages();
  void managedStateAndFactoryFailure();
  void hostNavigationAndClose();
  void comboPopupRows();
  void layoutAndPalette();
  void launcherIcons();
};

void SettingsPageTest::launcherIcons() {
  const auto palette = QApplication::palette();
  const auto platform = QIcon::themeName();
  const auto restore = qScopeGuard([&] {
    QIcon::setThemeName(platform);
    QApplication::setPalette(palette);
  });
  const auto icon = LauncherIcon::make(LauncherIcon::Accounts);
  const auto clear =
      QApplication::style()->standardIcon(QStyle::SP_LineEditClearButton);
  const auto original = icon.pixmap(32).toImage();
  const auto button = clear.pixmap(32).toImage();
  for (const auto &name : {"breeze", "Adwaita", "zml-missing-theme"}) {
    QIcon::setThemeName(name);
    QCOMPARE(LauncherIcon::make(LauncherIcon::Accounts).pixmap(32).toImage(),
             original);
    QCOMPARE(QApplication::style()
                 ->standardIcon(QStyle::SP_LineEditClearButton)
                 .pixmap(32)
                 .toImage(),
             button);
  }

  // 已创建的图标随系统换色。预览持有独立快照，不能随主窗一起变色。
  const auto preview = LauncherIcon::preview(LauncherIcon::Accounts, nullptr);
  auto dark = palette;
  dark.setColor(QPalette::Base, QColor("#101020"));
  dark.setColor(QPalette::WindowText, QColor("#fefefe"));
  dark.setColor(QPalette::Highlight, QColor("#78dcea"));
  QApplication::setPalette(dark);
  QVERIFY(icon.pixmap(32).toImage() != original);
  QVERIFY(clear.pixmap(32).toImage() != button);
  QVERIFY(icon.pixmap(32, QIcon::Disabled).toImage() !=
          icon.pixmap(32).toImage());
  QCOMPARE(preview.pixmap(32).toImage(), original);
  ThemeColors theme;
  theme.icon = Qt::black;
  const auto rounded = LauncherIcon::preview(LauncherIcon::Accounts, &theme);
  theme.iconStyle = ThemeColors::IconStyle::Angular;
  const auto angular = LauncherIcon::preview(LauncherIcon::Accounts, &theme);
  QVERIFY(rounded.pixmap(32).toImage() != angular.pixmap(32).toImage());
}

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
  QTest::keyClick(nav, Qt::Key_Right);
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
  QTest::keyClick(nav, Qt::Key_Right, Qt::ControlModifier);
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
  auto *busy = closePrompt(page);
  QVERIFY(busy && promptText(busy).contains("通知与提醒"));
  preview(*busy, "close-busy");
  QVERIFY(promptText(busy).contains("等待"));
  QVERIFY(promptText(busy).contains("常规"));
  pages.toggle->setState({.writable = true});
  QVERIFY(!closePrompt(page));
  QVERIFY(!page.close());
  QCOMPARE(page.currentPageKey(), "general");
  QVERIFY(closePrompt(page));
  QTest::keyClick(closePrompt(page), Qt::Key_Escape);
  QVERIFY(!closePrompt(page));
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
  QVERIFY(closePrompt(page));
  closePrompt(page)->reject();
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

void SettingsPageTest::saveOnExit() {
  Pages pages;
  SettingsPage page;
  QVERIFY(pages.addTo(page));
  page.show();
  auto &draft = *pages.draft;
  draft.field->clear();
  QVERIFY(!page.close());
  auto *prompt = closePrompt(page);
  QVERIFY(prompt && promptText(prompt).contains("检查输入"));
  auto *buttons = prompt->findChild<QDialogButtonBox *>();
  QVERIFY(buttons && !buttons->button(QDialogButtonBox::Save)->isEnabled());
  QVERIFY(buttons->button(QDialogButtonBox::Discard)->isEnabled());
  QVERIFY(buttons->button(QDialogButtonBox::Cancel)->isDefault());
  QTest::keyClick(prompt, Qt::Key_Return);
  QVERIFY(!closePrompt(page));
  QCOMPARE(draft.discards, 0);
  QCOMPARE(draft.attempts, 0);

  draft.field->setText("private-draft");
  QVERIFY(!page.close());
  prompt = closePrompt(page);
  QVERIFY(prompt && !promptText(prompt).contains(draft.field->text()));
  buttons = prompt->findChild<QDialogButtonBox *>();
  auto *save = buttons->button(QDialogButtonBox::Save);
  QCOMPARE(save->text(), "保存并退出");
  save->click();
  QCOMPARE(draft.attempts, 1);
  QVERIFY(promptText(prompt).contains("正在保存"));
  preview(*prompt, "close-saving");
  QVERIFY(!save->isVisible() &&
          !buttons->button(QDialogButtonBox::Discard)->isVisible());
  QVERIFY(!page.close());
  QCOMPARE(closePrompt(page), prompt);
  QTest::keyClick(prompt, Qt::Key_Escape);
  draft.finish(true);
  QCoreApplication::processEvents();
  QVERIFY(page.isVisible() && !closePrompt(page));

  draft.field->setText("retry");
  QVERIFY(!page.close());
  prompt = closePrompt(page);
  QVERIFY(prompt);
  save =
      prompt->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Save);
  save->click();
  draft.finish(false);
  QVERIFY(page.isVisible() && promptText(prompt).contains("保存失败"));
  preview(*prompt, "close-failed");
  QCOMPARE(draft.field->text(), "retry");
  QVERIFY(save->isVisible() && save->isEnabled());
  save->click();
  QCOMPARE(draft.attempts, 3);
  draft.finish(true);
  QTRY_VERIFY(!page.isVisible());
  QCOMPARE(draft.saved, "retry");
}

void SettingsPageTest::multiplePendingPages() {
  Pages pages;
  SettingsPage page;
  QVERIFY(pages.addTo(page));
  SettingsSection *managed = nullptr;
  QVERIFY(page.registerPage({"service", "服务", {}, 30, [&](QWidget *parent) {
                               return managed = new SettingsSection(
                                          Mode::Managed, parent);
                             }}));
  page.show();
  pages.draft->field->setText("changed");
  QVERIFY(page.selectPage("service"));
  managed->setState({.writable = true, .dirty = true});
  QSignalSpy apply(managed, &SettingsSection::applyRequested);
  QSignalSpy discard(managed, &SettingsSection::discardRequested);
  QVERIFY(page.selectPage("general"));
  QVERIFY(!page.close());
  auto *prompt = closePrompt(page);
  QVERIFY(prompt && promptText(prompt).contains("服务"));
  auto *buttons = prompt->findChild<QDialogButtonBox *>();
  QCOMPARE(buttons->button(QDialogButtonBox::Discard)->text(), "放弃本页更改");
  buttons->button(QDialogButtonBox::Discard)->click();
  QCOMPARE(pages.draft->discards, 1);
  QTRY_COMPARE(page.currentPageKey(), "service");
  prompt = closePrompt(page);
  QVERIFY(prompt && promptText(prompt).contains("服务"));
  preview(*prompt, "close-managed");
  buttons = prompt->findChild<QDialogButtonBox *>();
  QVERIFY(!buttons->button(QDialogButtonBox::Save)->isVisible());
  QVERIFY(!buttons->button(QDialogButtonBox::Discard)->isVisible());
  buttons->button(QDialogButtonBox::Cancel)->click();
  QVERIFY(page.isVisible() && managed->state().dirty);
  QCOMPARE(apply.count(), 0);
  QCOMPARE(discard.count(), 0);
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
  QTest::mouseClick(host.findChild<QToolButton *>("dockButton"), Qt::LeftButton);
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
  auto *prompt = closePrompt(host);
  QVERIFY(prompt && prompt->isModal());
  QVERIFY(promptText(prompt).contains("常规") &&
          promptText(prompt).contains("未保存"));
  QVERIFY(!host.close());
  QCOMPARE(blocked.count(), 1);
  QCOMPARE(closePrompt(host), prompt);
  preview(*prompt, "close-prompt");
  auto *buttons = prompt->findChild<QDialogButtonBox *>();
  QTest::mouseClick(buttons->button(QDialogButtonBox::Discard), Qt::LeftButton);
  QCOMPARE(pages.draft->discards, 1);
  QTRY_COMPARE(other.attempts, 1);
  QVERIFY(host.isVisible() && !closePrompt(host));
  host.removeEventFilter(&other);
  QTest::mouseClick(minimize, Qt::LeftButton);
  QTRY_VERIFY(host.isMinimized());
  host.showNormal();
  QTRY_VERIFY(!host.isMinimized());
  QTest::mouseClick(close, Qt::LeftButton);
  QVERIFY(!host.isVisible());
}

void SettingsPageTest::comboPopupRows() {
  TabManager tabs;
  auto *page = new QWidget;
  auto *layout = new QVBoxLayout(page);
  auto *combo = new QComboBox(page);
  combo->addItems({"跟随系统", "简体中文", "English"});
  layout->addWidget(combo);
  layout->addStretch();
  tabs.createTab("设置", page);
  MainWindow host(tabs);
  host.show();
  QVERIFY(QTest::qWaitForWindowExposed(&host));
  for (bool editable : {false, true}) {
    combo->setEditable(editable);
    // 把第二个下拉框放在窗口底部，覆盖弹窗向上展开的情况。
    layout->setDirection(editable ? QBoxLayout::BottomToTop : QBoxLayout::TopToBottom);
    layout->activate();
    combo->showPopup();
    auto *view = combo->view();
    QTRY_VERIFY(view->isVisible());
    const QRect field(combo->mapToGlobal(QPoint()), combo->size());
    const auto popup = view->window()->geometry();
    const int gap = popup.top() > field.bottom() ? popup.top() - field.bottom() - 1
                                                : field.top() - popup.bottom() - 1;
    ZML_VISUAL(gap == 6);
    for (int i = 0; i < combo->count(); ++i) {
      const auto rect = view->visualRect(combo->model()->index(i, 0));
      QVERIFY(rect.height() >= view->fontMetrics().height());
      QVERIFY(rect.top() >= 0 && rect.bottom() < view->viewport()->height());
    }
    // 在文字右侧取样，确认选中背景上下都有留白。
    const auto row = view->visualRect(view->currentIndex());
    const auto image = view->viewport()->grab().toImage();
    const auto colorAt = [&](int y) {
      return image.pixelColor(QPoint(row.right() - 16, y) * image.devicePixelRatio());
    };
    ZML_VISUAL(colorAt(row.top() + 1) == colorAt(row.bottom() - 1));
    ZML_VISUAL(colorAt(row.top() + 1) != colorAt(row.center().y()));
    combo->hidePopup();
  }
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
  QTRY_VERIFY(nav->geometry().bottom() < stack->mapTo(settings, QPoint{}).y());
  QVERIFY(stack->currentWidget()->isAncestorOf(pages.draft));
  QCoreApplication::processEvents();
  preview(host, "wide");
  host.resize(720, 480);
  QTRY_VERIFY(nav->width() < wide);
  auto *top = host.findChild<QTabBar *>("launcherTabs");
  QVERIFY(top && top->count() == 7);
  QCOMPARE(top->currentIndex(), 6);
  const auto dock = host.findChildren<QToolButton *>("dockButton");
  QCOMPARE(dock.size(), 7);
  QVERIFY(dock.last()->isChecked() && dock.last()->isVisible());
  QTRY_VERIFY(nav->geometry().bottom() < stack->mapTo(settings, QPoint{}).y());
  auto *outer = host.findChild<QScrollArea *>("workspace");
  QVERIFY(outer);
  QTRY_COMPARE(outer->horizontalScrollBar()->maximum(), 0);
  QCOMPARE(outer->verticalScrollBar()->maximum(), 0);
  QVERIFY(nav->width() >= 100);
  QTRY_VERIFY(stack->width() > nav->width() * 0.8);
  QCOMPARE(nav->flow(), QListView::LeftToRight);
  QVERIFY(dock.first()->y() < dock.last()->y());
  QVERIFY(dock.first()->mapTo(&host, dock.first()->rect().topRight()).x() <
          outer->mapTo(&host, QPoint{}).x());
  QVERIFY(nav->item(1)->toolTip().contains("通知与提醒"));
  auto *button = settings->findChild<QPushButton *>("settingsApply");
  QVERIFY(button->isVisible() &&
          host.rect().contains(button->mapTo(&host, button->rect().center())));
  // 等窄窗布局生效后再比较，显示未保存状态不应挤动表单。
  QCoreApplication::processEvents();
  const auto formTop = stack->mapTo(settings, QPoint{}).y();
  pages.draft->field->setText("Demo");
  QCoreApplication::processEvents();
  QVERIFY(settings->findChild<QLabel *>("settingsStatus")->isVisible());
  QCOMPARE(stack->mapTo(settings, QPoint{}).y(), formTop);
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
  QTRY_VERIFY(zml::test::hasFieldFill(nav, dark));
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
  QApplication::setStyle(new LauncherStyle);
  app.setQuitOnLastWindowClosed(false);
  SettingsPageTest test;
  return QTest::qExec(&test, argc, argv);
}

#include "SettingsPageTest.moc"
